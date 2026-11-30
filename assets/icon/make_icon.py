#!/usr/bin/env python3
"""Makes every app icon from one source picture (assets/icon/icon.json).

The source is the Hermes Agent mascot as the SDK ships it: white line art on
transparency, 1024 px. It is cropped to the face (`crop`), laid on a dark
rounded tile (`tile`, `edge`, `radius`, `padding`) so the white art reads on
the launcher's black home screen and on a light store page, and scaled with a
Lanczos filter, the line art thickened a little first for the small sizes.

Writes:
  store-submission/hermes-gadget-cz_icon.png   store icon (square, 128-512 px)
  assets/icon/hermes-gadget-cz_100.png        launcher icon (APPLaunch draws 100x100)
  build/icon-preview.png                      the icon at 256, 100, 64, 48 and 32 px

To change the icon, change icon.json (or the picture it names) and run:
  .venv/bin/python -I assets/icon/make_icon.py
"""
import json
from pathlib import Path

from PIL import Image, ImageDraw, ImageFilter

ROOT = Path(__file__).resolve().parents[2]
MASTER = 1024


def hex_rgb(s: str) -> tuple[int, int, int]:
    s = s.lstrip("#")
    return tuple(int(s[i:i + 2], 16) for i in (0, 2, 4))


def master(cfg: dict) -> Image.Image:
    src = Image.open(ROOT / cfg["source"]).convert("RGBA")
    if cfg.get("crop"):
        src = src.crop(tuple(cfg["crop"]))
    inner = int(MASTER * (1 - 2 * cfg.get("padding", 0.06)))
    art = src.resize((inner, inner), Image.LANCZOS)
    tile = Image.new("RGBA", (MASTER, MASTER), (0, 0, 0, 0))
    mask = Image.new("L", (MASTER, MASTER), 0)
    r = int(MASTER * cfg.get("radius", 0.2))
    ImageDraw.Draw(mask).rounded_rectangle([0, 0, MASTER - 1, MASTER - 1], r, fill=255)
    body = Image.new("RGBA", (MASTER, MASTER), hex_rgb(cfg.get("tile", "#121a26")) + (255,))
    tile.paste(body, (0, 0), mask)
    off = (MASTER - inner) // 2
    clip = Image.new("L", (MASTER, MASTER), 0)
    clip.paste(mask.crop((off, off, off + inner, off + inner)), (off, off))
    layer = Image.new("RGBA", (MASTER, MASTER), (0, 0, 0, 0))
    layer.paste(art, (off, off), art)
    tile = Image.alpha_composite(tile, Image.composite(layer, Image.new("RGBA", layer.size), mask))
    edge = hex_rgb(cfg.get("edge", "#2a3a52"))
    ImageDraw.Draw(tile).rounded_rectangle([4, 4, MASTER - 5, MASTER - 5], r, outline=edge + (255,), width=10)
    return tile


def sized(img: Image.Image, px: int) -> Image.Image:
    # Thin white lines vanish below ~80 px: thicken them before scaling down.
    if px < 160:
        a = img.getchannel("A")
        rgb = img.convert("RGB")
        lum = rgb.convert("L").point(lambda v: 255 if v > 140 else 0)
        fat = lum.filter(ImageFilter.MaxFilter(9 if px < 80 else 5))
        white = Image.new("RGBA", img.size, (255, 255, 255, 255))
        img = Image.composite(white, img, Image.composite(fat, Image.new("L", img.size, 0), a))
    return img.resize((px, px), Image.LANCZOS)


def main() -> int:
    cfg = json.loads((ROOT / "assets/icon/icon.json").read_text())
    m = master(cfg)
    outs = {256: ROOT / "store-submission/hermes-gadget-cz_icon.png", 100: ROOT / "assets/icon/hermes-gadget-cz_100.png"}
    for px, path in outs.items():
        sized(m, px).save(path, format="PNG", optimize=True)
        print(path.relative_to(ROOT))
    sizes = [256, 100, 64, 48, 32]
    sheet = Image.new("RGB", (sum(sizes) + 20 * (len(sizes) + 1), 296), (0, 0, 0))
    x = 20
    for px in sizes:
        sheet.paste(sized(m, px), (x, 20), sized(m, px))
        x += px + 20
    (ROOT / "build").mkdir(exist_ok=True)
    sheet.save(ROOT / "build/icon-preview.png")
    print("build/icon-preview.png")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
