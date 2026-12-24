#include <android_native_app_glue.h>
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <algorithm>
#include <ctime>
#include <random>
#include <string>
#include <vector>
#include "world.h"

constexpr int CS = 16, NX = WX / CS, NZ = WZ / CS, VIEW = 3; // VIEW: дальность в чанках
struct Vertex { GLshort x, y, z, pad; GLubyte r, g, b, a; GLshort u, v; };
static GLuint tex;
struct Chunk { GLuint vbo = 0; int count = 0; bool dirty = true; };

static World world;
static Player player;
static Chunk chunks[NX][NZ];
static EGLDisplay dpy = EGL_NO_DISPLAY;
static EGLSurface surf = EGL_NO_SURFACE;
static EGLContext ctx = EGL_NO_CONTEXT;
static GLuint prog; static GLint uMvp;
static int W = 1, H = 1;
static std::string savePath;
static unsigned char atlas[256 * 256 * 4]; // клетка 0 белая

// управление: левая половина - ходьба, правая - обзор/действие
static int moveId = -1, lookId = -1, jumpId = -1;
static float mx0, my0, mx, my, lx, ly, ltravel;
static double ltime;
static int slot = 0;
static uint8_t HOTBAR[6] = {DIRT, STONE, COBBLE, PLANKS, SAND, GRAVEL};
static bool picking = false;
static bool placed;

static double now() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }

static void build(int cx, int cz) {
    static const int dir[6][3] = {{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
    static const int quad[6][4][3] = {
        {{1,0,0},{1,1,0},{1,1,1},{1,0,1}}, {{0,0,1},{0,1,1},{0,1,0},{0,0,0}},
        {{0,1,0},{0,1,1},{1,1,1},{1,1,0}}, {{0,0,1},{0,0,0},{1,0,0},{1,0,1}},
        {{1,0,1},{1,1,1},{0,1,1},{0,0,1}}, {{0,0,0},{0,1,0},{1,1,0},{1,0,0}}};
    static const float light[6] = {.8f,.8f,1.f,.5f,.65f,.65f};
    std::vector<Vertex> v;
    for (int x = cx * CS; x < (cx + 1) * CS; x++)
    for (int z = cz * CS; z < (cz + 1) * CS; z++)
    for (int y = 0; y < WY; y++) {
        uint8_t id = world.get(x, y, z);
        if (!id) continue;
        const BlockInfo& b = INFO[id];
        float shade = .92f + World::hash(x, y, z, 5) * .08f;
        auto put = [&](int px, int py, int pz, int tile, int tu, int tv, float k, int rows) {
            GLubyte l = GLubyte(255 * k);
            v.push_back({GLshort(px), GLshort(py), GLshort(pz), 0, l, l, l, 255,
                         GLshort(tile % 16 * 128 + (tu ? 127 : 1)), GLshort(tile / 16 * 128 + (tv ? rows * 128 - 1 : 1))});
        };
        static const int order[6] = {0,1,2,0,2,3}, back[6] = {0,2,1,0,3,2};
        if (b.cross) { // растение: два накрест стоящих квадрата, видны с обеих сторон
            static const int c[2][4][3] = {{{0,0,0},{0,1,0},{1,1,1},{1,0,1}}, {{1,0,0},{1,1,0},{0,1,1},{0,0,1}}};
            for (int f = 0; f < 2; f++)
                for (const int* o : {order, back})
                    for (int j = 0; j < 6; j++) {
                        int i = o[j];
                        put(x + c[f][i][0], y + c[f][i][1] * b.height, z + c[f][i][2], b.side, i >= 2, 1 - c[f][i][1], shade, b.height);
                    }
            continue;
        }
        for (int f = 0; f < 6; f++) {
            int ax = x + dir[f][0], ay = y + dir[f][1], az = z + dir[f][2];
            if (ax < 0 || az < 0 || ax >= WX || az >= WZ || ay < 0) continue;
            uint8_t n = world.get(ax, ay, az);
            if (id == WATER ? (n != AIR && !INFO[n].cross) : (INFO[n].opaque || (n == id && id != 0 && !b.opaque))) continue;
            int tile = f == 2 ? b.top : f == 3 ? b.bottom : b.side;
            for (int i : order) {
                const int* q = quad[f][i];
                put(x + q[0], y + q[1], z + q[2], tile, f < 2 ? q[2] : q[0], (f == 2 || f == 3) ? q[2] : 1 - q[1], light[f] * shade, 1);
            }
        }
    }
    Chunk& c = chunks[cx][cz];
    if (!c.vbo) glGenBuffers(1, &c.vbo);
    glBindBuffer(GL_ARRAY_BUFFER, c.vbo);
    glBufferData(GL_ARRAY_BUFFER, v.size() * sizeof(Vertex), v.data(), GL_STATIC_DRAW);
    c.count = int(v.size()); c.dirty = false;
}

static void dirtyAt(int x, int z) {
    for (int dx = -1; dx <= 1; dx++) for (int dz = -1; dz <= 1; dz++) {
        int ax = x + dx, az = z + dz;
        if (ax >= 0 && az >= 0 && ax < WX && az < WZ) chunks[ax / CS][az / CS].dirty = true;
    }
}

static GLuint shader(GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    return s;
}

static bool initGL(ANativeWindow* win) {
    dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    eglInitialize(dpy, nullptr, nullptr);
    const EGLint attr[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_DEPTH_SIZE, 16, EGL_NONE};
    EGLConfig cfg; EGLint n = 0, format;
    if (!eglChooseConfig(dpy, attr, &cfg, 1, &n) || n < 1) return false;
    eglGetConfigAttrib(dpy, cfg, EGL_NATIVE_VISUAL_ID, &format);
    ANativeWindow_setBuffersGeometry(win, 0, 0, format);
    surf = eglCreateWindowSurface(dpy, cfg, win, nullptr);
    const EGLint ca[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ca);
    if (!eglMakeCurrent(dpy, surf, surf, ctx)) return false;
    prog = glCreateProgram();
    glAttachShader(prog, shader(GL_VERTEX_SHADER,
        "uniform mat4 m; attribute vec3 p; attribute vec4 c; attribute vec2 t; varying vec2 uv; varying vec4 v; varying float d;"
        "void main(){gl_Position=m*vec4(p,1.0); v=c; uv=t/vec2(2048.0,2048.0); d=gl_Position.w;}"));
    glAttachShader(prog, shader(GL_FRAGMENT_SHADER,
        "precision mediump float; uniform sampler2D s; varying vec2 uv; varying vec4 v; varying float d;"
        "void main(){vec4 x=texture2D(s,uv); if(x.a<0.5) discard; vec3 k=v.rgb*x.rgb; float f=clamp((d-30.0)/18.0,0.0,1.0); gl_FragColor=vec4(mix(k,vec3(0.62,0.80,0.95),f),v.a);}"));
    glBindAttribLocation(prog, 0, "p");
    glBindAttribLocation(prog, 1, "c");
    glBindAttribLocation(prog, 2, "t");
    glLinkProgram(prog);
    uMvp = glGetUniformLocation(prog, "m");
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 256, 256, 0, GL_RGBA, GL_UNSIGNED_BYTE, atlas);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    for (auto& row : chunks) for (auto& c : row) c = Chunk();
    return true;
}

static void termGL() {
    if (dpy == EGL_NO_DISPLAY) return;
    eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    if (ctx != EGL_NO_CONTEXT) eglDestroyContext(dpy, ctx);
    if (surf != EGL_NO_SURFACE) eglDestroySurface(dpy, surf);
    eglTerminate(dpy);
    dpy = EGL_NO_DISPLAY; surf = EGL_NO_SURFACE; ctx = EGL_NO_CONTEXT;
}

// кнопка прыжка и прицел, координаты в пикселях
static void rect(float x, float y, float w, float h, int alpha, const float* rgb = nullptr) {
    float x0 = x / W * 2 - 1, x1 = (x + w) / W * 2 - 1, y0 = 1 - y / H * 2, y1 = 1 - (y + h) / H * 2;
    const float p[] = {x0,y0,0, x1,y0,0, x0,y1,0, x1,y1,0};
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 0, p);
    glVertexAttrib4f(1, rgb ? rgb[0] / 255 : 1.f, rgb ? rgb[1] / 255 : 1.f, rgb ? rgb[2] / 255 : 1.f, alpha / 255.f);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

static void icon(int id, float x, float y, float size) {
    const BlockInfo& b = INFO[id];
    float u0 = b.side % 16 * 128 + 1, v0 = b.side / 16 * 128 + 1, u1 = u0 + 126, v1 = v0 + b.height * 128 - 2;
    const float uv[] = {u0, v0, u1, v0, u0, v1, u1, v1};
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 0, uv);
    rect(x + size * (b.height > 1 ? .25f : 0), y, b.height > 1 ? size * .5f : size, size, 255);
    glDisableVertexAttribArray(2);
}

// список всех блоков: 16 в ряд
constexpr int COLS = 16, ROWS = (BLOCKS - 1 + COLS - 1) / COLS;
static float cell() { return std::fmin(W * .96f / COLS, H * .8f / ROWS); }

static void draw() {
    eglQuerySurface(dpy, surf, EGL_WIDTH, &W);
    eglQuerySurface(dpy, surf, EGL_HEIGHT, &H);
    glViewport(0, 0, W, H);
    glClearColor(.62f, .80f, .95f, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_CULL_FACE);
    glUseProgram(prog);

    // матрица = проекция * поворот * сдвиг (по столбцам)
    float cy = std::cos(player.yaw), sy = std::sin(player.yaw), cp = std::cos(player.pitch), sp = std::sin(player.pitch);
    float r[3] = {cy, 0, sy}, u[3] = {-sy * sp, cp, cy * sp}, f[3] = {sy * cp, sp, -cy * cp};
    float e[3] = {player.x, player.y + 1.6f, player.z};
    auto dot = [&](const float* a) { return a[0] * e[0] + a[1] * e[1] + a[2] * e[2]; };
    float fy = 1.4f, fx = fy * H / W, n = .1f, far = 100.f;
    float A = -(far + n) / (far - n), B = -2 * far * n / (far - n);
    float m[16];
    for (int i = 0; i < 3; i++) {
        m[i * 4] = fx * r[i]; m[i * 4 + 1] = fy * u[i]; m[i * 4 + 2] = -A * f[i]; m[i * 4 + 3] = f[i];
    }
    m[12] = -fx * dot(r); m[13] = -fy * dot(u); m[14] = A * dot(f) + B; m[15] = -dot(f);
    glUniformMatrix4fv(uMvp, 1, GL_FALSE, m);

    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glEnableVertexAttribArray(2);
    glBindTexture(GL_TEXTURE_2D, tex);
    int pcx = int(player.x) / CS, pcz = int(player.z) / CS, budget = 2;
    for (int cx = 0; cx < NX; cx++) for (int cz = 0; cz < NZ; cz++) {
        if (std::abs(cx - pcx) > VIEW || std::abs(cz - pcz) > VIEW) continue;
        Chunk& c = chunks[cx][cz];
        // соседние перестраиваем сразу, дальние по чуть-чуть, чтобы не лагало
        bool near = std::abs(cx - pcx) <= 1 && std::abs(cz - pcz) <= 1;
        if (c.dirty && (near || budget-- > 0)) build(cx, cz);
        if (!c.count) continue;
        glBindBuffer(GL_ARRAY_BUFFER, c.vbo);
        glVertexAttribPointer(0, 3, GL_SHORT, GL_FALSE, sizeof(Vertex), (void*)0);
        glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(Vertex), (void*)8);
        glVertexAttribPointer(2, 2, GL_SHORT, GL_FALSE, sizeof(Vertex), (void*)12);
        glDrawArrays(GL_TRIANGLES, 0, c.count);
    }

    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    const float id[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    glUniformMatrix4fv(uMvp, 1, GL_FALSE, id);
    glDisableVertexAttribArray(1);
    glDisableVertexAttribArray(2);
    glVertexAttrib2f(2, 64.f, 64.f); // белая клетка для прицела и кнопок
    float s = H * .2f;
    rect(W / 2.f - 12, H / 2.f - 2, 24, 4, 200);
    rect(W / 2.f - 2, H / 2.f - 12, 4, 24, 200);
    rect(W - s * 1.3f, H - s * 1.3f, s, s, 80);
    float c = H * .11f, hx = W / 2.f - c * 3;
    for (int i = 0; i < 6; i++) {
        if (i == slot) rect(hx + i * c, H - c * 1.2f, c, c, 230);
        icon(HOTBAR[i], hx + i * c + c * .1f, H - c * 1.1f, c * .8f);
    }
    // кнопка списка блоков: четыре квадратика справа вверху
    for (int i = 0; i < 4; i++) rect(W - c * 1.3f + (i % 2) * c * .55f, c * .3f + (i / 2) * c * .55f, c * .45f, c * .45f, 200);
    if (picking) {
        float k = cell(), gx = (W - k * COLS) / 2, gy = H * .16f;
        const float dark[3] = {0, 0, 0};
        rect(0, 0, float(W), float(H), 180, dark);
        for (int id = 1; id < BLOCKS; id++)
            icon(id, gx + (id - 1) % COLS * k + k * .08f, gy + (id - 1) / COLS * k + k * .08f, k * .84f);
    }
    glDisable(GL_BLEND);
    eglSwapBuffers(dpy, surf);
}

static void act(uint8_t place) {
    int x, y, z;
    if (player.edit(world, place, x, y, z)) dirtyAt(x, z);
}

static int32_t onInput(android_app*, AInputEvent* ev) {
    if (AInputEvent_getType(ev) != AINPUT_EVENT_TYPE_MOTION) return 0;
    int action = AMotionEvent_getAction(ev), kind = action & AMOTION_EVENT_ACTION_MASK;
    size_t idx = (action & AMOTION_EVENT_ACTION_POINTER_INDEX_MASK) >> AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT;
    if (kind == AMOTION_EVENT_ACTION_DOWN || kind == AMOTION_EVENT_ACTION_POINTER_DOWN) {
        int id = AMotionEvent_getPointerId(ev, idx);
        float x = AMotionEvent_getX(ev, idx), y = AMotionEvent_getY(ev, idx), s = H * .2f;
        float c = H * .11f, hx = W / 2.f - c * 3;
        if (picking) { // выбрать блок в текущую ячейку; касание мимо закрывает список
            float k = cell(), gx = (W - k * COLS) / 2, gy = H * .16f;
            if (x >= gx && x < gx + k * COLS && y >= gy) {
                int n = int((y - gy) / k) * COLS + int((x - gx) / k) + 1;
                if (n < BLOCKS) HOTBAR[slot] = uint8_t(n);
            }
            picking = false;
        }
        else if (x > W - c * 1.4f && y < c * 1.4f) { picking = true; moveId = lookId = jumpId = -1; }
        else if (y > H - c * 1.3f && x >= hx && x < hx + c * 6) slot = int((x - hx) / c);
        else if (x > W - s * 1.3f && y > H - s * 1.3f) jumpId = id;
        else if (x < W / 2.f) { if (moveId < 0) { moveId = id; mx0 = mx = x; my0 = my = y; } }
        else if (lookId < 0) { lookId = id; lx = x; ly = y; ltravel = 0; ltime = now(); placed = false; }
    } else if (kind == AMOTION_EVENT_ACTION_MOVE) {
        for (size_t i = 0; i < AMotionEvent_getPointerCount(ev); i++) {
            int id = AMotionEvent_getPointerId(ev, i);
            float x = AMotionEvent_getX(ev, i), y = AMotionEvent_getY(ev, i);
            if (id == moveId) { mx = x; my = y; }
            if (id == lookId) {
                player.yaw += (x - lx) * 3.5f / W;
                player.pitch -= (y - ly) * 2.5f / H;
                player.pitch = std::fmax(-1.55f, std::fmin(1.55f, player.pitch));
                ltravel += std::fabs(x - lx) + std::fabs(y - ly);
                lx = x; ly = y;
            }
        }
    } else if (kind == AMOTION_EVENT_ACTION_UP || kind == AMOTION_EVENT_ACTION_POINTER_UP) {
        int id = AMotionEvent_getPointerId(ev, idx);
        if (id == moveId) moveId = -1;
        if (id == jumpId) jumpId = -1;
        if (id == lookId) {
            if (!placed && ltravel < H * .04f && now() - ltime < .35) act(AIR); // тап - сломать
            lookId = -1;
        }
    } else if (kind == AMOTION_EVENT_ACTION_CANCEL) moveId = lookId = jumpId = -1;
    return 1;
}

static void onCmd(android_app* app, int32_t cmd) {
    if (cmd == APP_CMD_INIT_WINDOW && app->window) { if (!initGL(app->window)) termGL(); }
    else if (cmd == APP_CMD_TERM_WINDOW) termGL();
    else if (cmd == APP_CMD_PAUSE || cmd == APP_CMD_SAVE_STATE) world.save(savePath.c_str());
    else if (cmd == APP_CMD_LOST_FOCUS) moveId = lookId = jumpId = -1;
}

void android_main(android_app* app) {
    app->onAppCmd = onCmd;
    app->onInputEvent = onInput;
    savePath = std::string(app->activity->internalDataPath) + "/world.bin";
    if (!world.load(savePath.c_str())) {
        std::random_device rd;
        uint64_t seed = (uint64_t(rd()) << 32) | rd();
        world.generate(seed);
    }
    std::fill(atlas, atlas + sizeof atlas, 0);
    if (AAsset* f = AAssetManager_open(app->activity->assetManager, "atlas.rgba", AASSET_MODE_BUFFER)) {
        AAsset_read(f, atlas, sizeof atlas);
        AAsset_close(f);
    }
    player = Player();
    player.y = float(world.height(WX / 2, WZ / 2) + 1);
    double last = now();
    while (true) {
        int events; android_poll_source* source;
        while (ALooper_pollOnce(surf != EGL_NO_SURFACE ? 0 : -1, nullptr, &events, (void**)&source) >= 0) {
            if (source) source->process(app, source);
            if (app->destroyRequested) { termGL(); return; }
        }
        double t = now();
        float dt = float(std::fmin(t - last, .05));
        last = t;
        if (surf == EGL_NO_SURFACE) continue;
        float fwd = 0, side = 0;
        if (moveId >= 0) {
            fwd = std::fmax(-1.f, std::fmin(1.f, (my0 - my) / (H * .15f)));
            side = std::fmax(-1.f, std::fmin(1.f, (mx - mx0) / (H * .15f)));
        }
        player.update(world, fwd, side, jumpId >= 0, dt);
        if (lookId >= 0 && !placed && ltravel < H * .04f && t - ltime >= .35) { act(HOTBAR[slot]); placed = true; } // долгое касание - поставить
        draw();
    }
}
