# Делает app/src/main/assets/atlas.rgba и app/src/main/cpp/blocks.h из textures/blocks
from pathlib import Path
from PIL import Image

root = Path("textures/blocks")
img = {p.stem: Image.open(p).convert("RGBA") for p in sorted(root.rglob("*.png"))}
plants = [p.stem for p in sorted((root / "plants").rglob("*.png"))]

def ore(rgb):
    o = img["stone_generic_ore_nuggets"].copy()
    for y in range(16):
        for x in range(16):
            r, g, b, a = o.getpixel((x, y))
            if r > b + 40:  # оранжевые самородки
                k = (r + g + b) / 400
                o.putpixel((x, y), tuple(min(255, int(c * k)) for c in rgb) + (a,))
    return o

img["coal"], img["iron"] = ore((50, 50, 55)), ore((215, 170, 140))
img["water"] = Image.new("RGBA", (16, 16), (60, 120, 210, 255))

atlas = Image.new("RGBA", (256, 256), (0, 0, 0, 0))
used = {0}
atlas.paste((255, 255, 255, 255), (0, 0, 16, 16))
tiles = {}

def tile(name):
    if name not in tiles:
        rows = img[name].height // 16
        t = next(i for i in range(256) if all(i + 16 * r < 256 and i + 16 * r not in used for r in range(rows)))
        used.update(t + 16 * r for r in range(rows))
        atlas.paste(img[name], (t % 16 * 16, t // 16 * 16))
        tiles[name] = t
    return tiles[name]

# первые номера совпадают с именами в world.h
base = [("grass", "grass_top", "grass_side", "dirt"), ("dirt",), ("stone_generic",), ("sand_ugly",),
        ("wood", "oak_log_top", "oak_log_side", "oak_log_top"), ("oak_leaves",), ("water",), ("cobblestone",),
        ("gravel",), ("oak_planks",), ("coal",), ("iron",), ("stone_generic_ore_nuggets",),
        ("stone_generic_ore_crystalline",)]
blocks = [(b[0],) * 4 if len(b) == 1 else b for b in base]
done = {n for b in blocks for n in b[1:]}
for n in img:
    if n in done or n in plants:
        continue
    if n.endswith("_log_side"):
        top = n[:-4] + "top"
        blocks.append((n, top, n, top))
    elif n.endswith("_log_top"):
        continue
    elif n == "grass_snowy_side":
        blocks.append((n, "snow", n, "dirt"))
    elif n == "hay_side":
        blocks.append((n, "hay_top", n, "hay_top"))
    elif n != "hay_top":
        blocks.append((n,) * 4)
cubes = len(blocks)
blocks += [(n,) * 4 for n in plants]
assert len(blocks) < 255

rows = ["{0,0,0,0,0,0}"]
for i, (name, top, side, bottom) in enumerate(blocks):
    cross = i >= cubes
    opaque = not cross and name != "water" and all(img[n].getextrema()[3][0] == 255 for n in (top, side, bottom))
    rows.append("{%d,%d,%d,%d,%d,%d}" % (tile(top), tile(side), tile(bottom), cross, opaque, img[side].height // 16))
ids = {b[0]: i + 1 for i, b in enumerate(blocks)}

h = ["// создан tools/atlas.py", "#pragma once", "#include <cstdint>",
     "struct BlockInfo { uint8_t top, side, bottom, cross, opaque, height; };",
     "constexpr int BLOCKS = %d;" % (len(blocks) + 1),
     "static const BlockInfo INFO[BLOCKS] = {" + ",".join(rows) + "};"]
for n in ["basalt", "granite", "diorite", "limestone", "slate", "cactus_pricklypear", "grass1", "grass3", "dandelion",
          "oxeye_daisy", "mushroom_red", "sagebrush"]:
    i = next(k + 1 for k in range(cubes, len(blocks)) if blocks[k][0] == n) if n in plants else ids[n]
    h.append("constexpr uint8_t B_%s = %d;" % (n.upper(), i))
Path("app/src/main/cpp/blocks.h").write_text("\n".join(h) + "\n")
Path("app/src/main/assets/atlas.rgba").write_bytes(atlas.tobytes())
print("blocks", len(blocks), "cubes", cubes, "plants", len(plants), "tiles", len(used))
