// Мир и физика: чистый C++, без Android
#pragma once
#include <cstdint>
#include <cstdio>
#include <cmath>
#include "blocks.h"

enum Block : uint8_t { AIR, GRASS, DIRT, STONE, SAND, WOOD, LEAVES, WATER, COBBLE, GRAVEL, PLANKS, COAL, IRON, GOLD, CRYSTAL };
constexpr int WX = 128, WY = 48, WZ = 128;

struct World {
    uint8_t b[WX * WY * WZ] = {};

    static bool inside(int x, int y, int z) { return x >= 0 && y >= 0 && z >= 0 && x < WX && y < WY && z < WZ; }
    uint8_t get(int x, int y, int z) const { return inside(x, y, z) ? b[(y * WZ + z) * WX + x] : uint8_t(AIR); }
    void set(int x, int y, int z, uint8_t v) { if (inside(x, y, z)) b[(y * WZ + z) * WX + x] = v; }
    // стены по краям и дно, чтобы не выпасть из мира
    bool solid(int x, int y, int z) const { return x < 0 || z < 0 || x >= WX || z >= WZ || y < 0 || cube(get(x, y, z)); }
    static bool cube(uint8_t id) { return id != AIR && id != WATER && !INFO[id].cross; }

    // splitmix64: результат зависит только от сида и координат, а не от порядка
    static uint64_t mix(uint64_t v) {
        v += 0x9e3779b97f4a7c15ULL;
        v = (v ^ (v >> 30)) * 0xbf58476d1ce4e5b9ULL;
        v = (v ^ (v >> 27)) * 0x94d049bb133111ebULL;
        return v ^ (v >> 31);
    }
    static float hash(int x, int y, int z, uint64_t s) {
        return float(mix(mix(mix(s + uint32_t(x)) + uint32_t(y)) + uint32_t(z)) >> 40) / 16777216.f;
    }
    static float lerp(float a, float b, float t) { return a + (b - a) * t; }
    static float noise(float x, float y, float z, uint64_t s) {
        int ix = int(std::floor(x)), iy = int(std::floor(y)), iz = int(std::floor(z));
        float fx = x - ix, fy = y - iy, fz = z - iz;
        fx = fx * fx * (3 - 2 * fx); fy = fy * fy * (3 - 2 * fy); fz = fz * fz * (3 - 2 * fz);
        float v[2];
        for (int k = 0; k < 2; k++)
            v[k] = lerp(lerp(hash(ix, iy + k, iz, s), hash(ix + 1, iy + k, iz, s), fx),
                        lerp(hash(ix, iy + k, iz + 1, s), hash(ix + 1, iy + k, iz + 1, s), fx), fz);
        return lerp(v[0], v[1], fy);
    }
    int height(int x, int z) const {
        for (int y = WY - 1; y >= 0; y--) if (get(x, y, z) != AIR) return y;
        return -1;
    }
    static constexpr int SEA = 16;
    void generate(uint64_t seed) {
        for (int x = 0; x < WX; x++) for (int z = 0; z < WZ; z++) {
            int h = 10 + int(noise(x / 32.f, 0, z / 32.f, seed) * 16 + noise(x / 9.f, 0, z / 9.f, seed + 1) * 4);
            for (int y = 0; y < WY; y++) {
                uint8_t id = y > h ? (y <= SEA ? WATER : AIR) : y < h - 3 ? STONE : h <= SEA ? SAND : y == h ? GRASS : DIRT;
                if (id == STONE) {
                    // руды жилами 2x2x2
                    float r = hash(x / 2, y / 2, z / 2, seed + 2);
                    if (r < .004f && y < 10) id = CRYSTAL;
                    else if (r < .010f && y < 14) id = GOLD;
                    else if (r < .025f) id = IRON;
                    else if (r < .050f) id = COAL;
                    else if (r > .985f) id = GRAVEL;
                }
                if (id == STONE) {
                    float n = noise(x / 11.f, y / 7.f, z / 11.f, seed + 4);
                    if (n > .74f) id = B_GRANITE; else if (n < .22f) id = B_LIMESTONE;
                    else if (y < 7) id = B_SLATE;
                }
                // пещеры не трогают дно и слой под водой
                if (y > 1 && y <= h && (h > SEA || y < h - 3) && noise(x / 9.f, y / 6.f, z / 9.f, seed + 3) > .72f) id = AIR;
                set(x, y, z, id);
            }
        }
        for (int x = 3; x < WX - 3; x++) for (int z = 3; z < WZ - 3; z++) {
            if (hash(x, 0, z, seed + 7) > 0.008f) continue;
            int h = height(x, z);
            if (get(x, h, z) != GRASS) continue;
            for (int dx = -2; dx <= 2; dx++) for (int dz = -2; dz <= 2; dz++) for (int dy = 3; dy <= 6; dy++)
                if (std::abs(dx) + std::abs(dz) + std::abs(dy - 4) < 4) set(x + dx, h + dy, z + dz, LEAVES);
            for (int dy = 1; dy <= 4; dy++) set(x, h + dy, z, WOOD);
        }
        static const uint8_t deco[5] = {B_GRASS1, B_GRASS3, B_DANDELION, B_OXEYE_DAISY, B_MUSHROOM_RED};
        for (int x = 0; x < WX; x++) for (int z = 0; z < WZ; z++) {
            float r = hash(x, 1, z, seed + 9);
            int h = height(x, z);
            if (h + 2 >= WY || get(x, h + 1, z) != AIR) continue;
            if (get(x, h, z) == GRASS && r < .08f) set(x, h + 1, z, deco[int(r * 1000) % 5]);
            if (get(x, h, z) == SAND && r < .01f) set(x, h + 1, z, r < .005f ? B_SAGEBRUSH : B_CACTUS_PRICKLYPEAR);
        }
    }
    bool save(const char* path) const {
        FILE* f = std::fopen(path, "wb");
        if (!f) return false;
        bool ok = std::fwrite(b, 1, sizeof b, f) == sizeof b;
        return std::fclose(f) == 0 && ok;
    }
    bool load(const char* path) {
        FILE* f = std::fopen(path, "rb");
        if (!f) return false;
        bool ok = std::fread(b, 1, sizeof b, f) == sizeof b;
        std::fclose(f);
        return ok;
    }
};

struct Player {
    float x = WX / 2 + .5f, y = WY, z = WZ / 2 + .5f, vy = 0, yaw = 0, pitch = -.3f;
    bool ground = false;

    static bool box(const World& w, float px, float py, float pz) {
        for (int ix = int(std::floor(px - .3f)); ix <= int(std::floor(px + .3f)); ix++)
            for (int iy = int(std::floor(py)); iy <= int(std::floor(py + 1.7f)); iy++)
                for (int iz = int(std::floor(pz - .3f)); iz <= int(std::floor(pz + .3f)); iz++)
                    if (w.solid(ix, iy, iz)) return true;
        return false;
    }
    void update(const World& w, float forward, float side, bool jump, float dt) {
        float s = std::sin(yaw), c = std::cos(yaw), speed = 4.5f * dt;
        bool water = w.get(int(std::floor(x)), int(std::floor(y + .5f)), int(std::floor(z))) == WATER;
        if (water) speed *= .6f;
        float dx = (s * forward + c * side) * speed, dz = (-c * forward + s * side) * speed;
        if (!box(w, x + dx, y, z)) x += dx;
        if (!box(w, x, y, z + dz)) z += dz;
        if (jump && ground) vy = 8.f;
        vy -= (water ? 6.f : 24.f) * dt;
        if (water) { if (jump) vy = 3.5f; vy = std::fmax(vy, -2.5f); }
        ground = false;
        if (!box(w, x, y + vy * dt, z)) y += vy * dt;
        else { ground = vy < 0; vy = 0; }
    }
    // break: place=0, иначе ставим этот блок перед тем, в который смотрим
    bool edit(World& w, uint8_t place, int& ex, int& ey, int& ez) const {
        float dx = std::sin(yaw) * std::cos(pitch), dy = std::sin(pitch), dz = -std::cos(yaw) * std::cos(pitch);
        int lx = -1, ly = -1, lz = -1;
        for (float t = 0; t < 6.f; t += .02f) {
            int ix = int(std::floor(x + dx * t)), iy = int(std::floor(y + 1.6f + dy * t)), iz = int(std::floor(z + dz * t));
            if (w.get(ix, iy, iz) != AIR && w.get(ix, iy, iz) != WATER) {
                if (!place) { ex = ix; ey = iy; ez = iz; w.set(ix, iy, iz, AIR); if (INFO[w.get(ix, iy + 1, iz)].cross) w.set(ix, iy + 1, iz, AIR); return true; }
                if (!World::inside(lx, ly, lz)) return false;
                w.set(lx, ly, lz, place);
                if (box(w, x, y, z)) { w.set(lx, ly, lz, AIR); return false; }
                ex = lx; ey = ly; ez = lz; return true;
            }
            lx = ix; ly = iy; lz = iz;
        }
        return false;
    }
};
