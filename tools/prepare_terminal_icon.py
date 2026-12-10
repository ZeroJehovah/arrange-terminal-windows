from __future__ import annotations

import argparse
import io
import struct
from pathlib import Path

from PIL import Image


ICON_SIZES = (16, 20, 24, 32, 40, 48, 64, 96, 128, 256)


def make_centered_square(source: Path, padding_ratio: float) -> tuple[Image.Image, tuple[int, int, int, int]]:
    image = Image.open(source).convert("RGBA")
    alpha = image.getchannel("A")

    # Ignore fully transparent pixels and single-alpha export noise, while
    # retaining antialiased and shadow pixels that are actually visible.
    visible = alpha.point(lambda value: 255 if value > 1 else 0)
    bbox = visible.getbbox()
    if bbox is None:
        raise ValueError("The source PNG has no visible pixels.")

    content = image.crop(bbox)
    side = max(content.width, content.height)
    pad = round(side * padding_ratio)
    canvas_side = side + 2 * pad
    canvas = Image.new("RGBA", (canvas_side, canvas_side), (0, 0, 0, 0))
    x = (canvas_side - content.width) // 2
    y = (canvas_side - content.height) // 2
    canvas.alpha_composite(content, (x, y))
    return canvas, bbox


def write_ico(image: Image.Image, destination: Path) -> None:
    entries = []
    payloads = []
    for size in ICON_SIZES:
        raster = image.resize((size, size), Image.Resampling.LANCZOS)
        buffer = io.BytesIO()
        raster.save(buffer, format="PNG", optimize=True)
        payloads.append(buffer.getvalue())

    offset = 6 + 16 * len(ICON_SIZES)
    for size, payload in zip(ICON_SIZES, payloads):
        dimension = 0 if size == 256 else size
        entries.append(struct.pack("<BBBBHHII", dimension, dimension, 0, 0, 1, 32, len(payload), offset))
        offset += len(payload)

    destination.write_bytes(struct.pack("<HHH", 0, 1, len(ICON_SIZES)) + b"".join(entries) + b"".join(payloads))


def main() -> None:
    parser = argparse.ArgumentParser(description="Trim, center, and package the terminal window PNG icon.")
    parser.add_argument("source", type=Path)
    parser.add_argument("png_output", type=Path)
    parser.add_argument("ico_output", type=Path)
    parser.add_argument("--padding", type=float, default=0.05)
    args = parser.parse_args()

    if args.padding < 0 or args.padding > 0.25:
        raise ValueError("Padding must be between 0 and 0.25.")

    centered, bbox = make_centered_square(args.source, args.padding)
    args.png_output.parent.mkdir(parents=True, exist_ok=True)
    args.ico_output.parent.mkdir(parents=True, exist_ok=True)
    centered.save(args.png_output, format="PNG", optimize=True)
    write_ico(centered, args.ico_output)
    print(f"source_size={Image.open(args.source).size}")
    print(f"visible_bbox={bbox}")
    print(f"centered_canvas={centered.width}x{centered.height}")
    print(f"png={args.png_output} ({args.png_output.stat().st_size} bytes)")
    print(f"ico={args.ico_output} ({args.ico_output.stat().st_size} bytes; sizes={ICON_SIZES})")


if __name__ == "__main__":
    main()
