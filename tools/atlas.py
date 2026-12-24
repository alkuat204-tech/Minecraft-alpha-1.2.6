# Собирает textures/*.png в один файл для игры
from pathlib import Path
from PIL import Image

NAMES = "grass dirt stone sand wood leaves water cobble gravel planks coal iron gold crystal".split()
atlas = Image.new("RGBA", (256, 16), (0, 0, 0, 0))
for i, name in enumerate(NAMES, 1):
    p = Path("textures") / f"{name}.png"
    if p.exists():
        tile = Image.open(p).convert("RGBA").resize((16, 16), Image.NEAREST)
        tile.putalpha(255)
        atlas.paste(tile, (i * 16, 0))
        print("added", name)
out = Path("app/src/main/assets")
out.mkdir(parents=True, exist_ok=True)
(out / "atlas.rgba").write_bytes(atlas.tobytes())
