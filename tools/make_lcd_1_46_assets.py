"""Make assets/lcd-1.46 from assets/round-1.32 for the 412x412 Waveshare 1.46.

The round pack centres 456x280 GIFs on a 466x466 panel. This scales every GIF
by 412/466 so Taby keeps the same size relative to the circle, copies the
icons unchanged, and rewrites the catalog and manifest hashes. Needs Pillow:
    .venv/Scripts/python.exe -m pip install Pillow
"""
import hashlib
import json
import shutil
import sys
from pathlib import Path

from PIL import Image, ImageSequence

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "assets/round-1.32"
TARGET = ROOT / "assets/lcd-1.46"
SCALE = 412 / 466
VERSION = "0.1.0-lcd-1.46"
DISPLAY = {"shape": "round", "width": 412, "height": 412, "driver": "SPD2010", "touch": "SPD2010"}


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def scale_gif(source, target):
    with Image.open(source) as image:
        loop = image.info.get("loop", 0)
        size = (round(image.width * SCALE), round(image.height * SCALE))
        # Back onto the clip's own few colours after smoothing: new in-between
        # shades would multiply the file size and the decoder's work.
        palette = Image.new("P", (1, 1))
        palette.putpalette(image.getpalette() or [])
        frames, durations = [], []
        for frame in ImageSequence.Iterator(image):
            durations.append(frame.info.get("duration", image.info.get("duration", 40)))
            rgb = frame.convert("RGB").resize(size, Image.LANCZOS)
            frames.append(rgb.quantize(palette=palette, dither=Image.Dither.NONE))
    frames[0].save(target, save_all=True, append_images=frames[1:], duration=durations,
                   loop=loop, optimize=False, disposal=1)
    return size, sum(durations)


def main():
    if TARGET.exists():
        if "--force" not in sys.argv:
            raise SystemExit(f"{TARGET} exists; pass --force to rebuild it")
        shutil.rmtree(TARGET)
    shutil.copytree(SOURCE / "icons", TARGET / "icons")
    (TARGET / "a").mkdir(parents=True)

    catalog = json.loads((SOURCE / "catalog.json").read_text())
    for item in catalog["animations"]:
        source = SOURCE / item["relative_path"]
        target = TARGET / item["relative_path"]
        (width, height), total_ms = scale_gif(source, target)
        item.update(width=width, height=height, byte_length=target.stat().st_size, sha256=sha256(target),
                    lcd_1_46_transform=f"scale_{SCALE:.4f}_from_round_1_32")
        print(f"{item['id']}: {width}x{height} {item['byte_length']} bytes, {total_ms} ms")
    catalog.update(version=VERSION, target_id="taby-lcd-1.46", product_name="Taby Round 1.46 (community port)",
                   display=DISPLAY, max_content_bytes=0xbc0000)
    files = [p for p in TARGET.rglob("*") if p.is_file()]
    catalog["content_byte_length"] = sum(p.stat().st_size for p in files)
    catalog_path = TARGET / "catalog.json"
    catalog_path.write_text(json.dumps(catalog, separators=(",", ":")))

    manifest = json.loads((SOURCE / "manifest.json").read_text())
    manifest.update(version=VERSION, target_id="taby-lcd-1.46", display=DISPLAY,
                    catalog={"relative_path": "catalog.json", "byte_length": catalog_path.stat().st_size,
                             "sha256": sha256(catalog_path)})
    (TARGET / "manifest.json").write_text(json.dumps(manifest, separators=(",", ":")))
    print(f"{TARGET}: {len(catalog['animations'])} animations, {catalog['content_byte_length']} bytes")


if __name__ == "__main__":
    main()
