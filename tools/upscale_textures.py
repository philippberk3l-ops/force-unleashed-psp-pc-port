#!/usr/bin/env python3
"""Make a local 2x/3x/4x texture override pack from this port's own texture dumps."""
import argparse
from pathlib import Path
import sys


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("source", nargs="?", type=Path, default=Path("textures_dump"),
                    help="folder made by NATIVE_DUMP_TEX=all (default: ./textures_dump)")
    ap.add_argument("--output", type=Path, default=Path("textures"), help="runtime override folder (default: ./textures)")
    ap.add_argument("--scale", type=int, choices=(2, 3, 4), default=2, help="upscale factor (default: 2)")
    args = ap.parse_args()
    try:
        from PIL import Image, ImageEnhance, ImageFilter
    except ImportError:
        print("This tool needs Pillow. Install it with: python -m pip install Pillow", file=sys.stderr)
        return 2

    files = sorted(args.source.glob("tex_*.bmp"))
    if not files:
        print(f"No dumped textures found in {args.source.resolve()}", file=sys.stderr)
        return 1
    args.output.mkdir(parents=True, exist_ok=True)
    done = 0
    for path in files:
        with Image.open(path) as source:
            source.load()
            w, h = source.size
            if w < 1 or h < 1 or w * args.scale > 4096 or h * args.scale > 4096:
                print(f"skip {path.name}: {w}x{h} would exceed the runtime's 4096-pixel limit")
                continue
            size = (w * args.scale, h * args.scale)
            rgba = source.convert("RGBA")
            alpha = rgba.getchannel("A").resize(size, Image.Resampling.LANCZOS)
            rgb = rgba.convert("RGB").resize(size, Image.Resampling.LANCZOS)
            rgb = rgb.filter(ImageFilter.UnsharpMask(radius=1.0, percent=35, threshold=3))
            out = rgb.convert("RGBA")
            out.putalpha(alpha)
            out.save(args.output / path.name, format="BMP")
        done += 1
    print(f"Wrote {done} upscaled textures to {args.output.resolve()}")
    print("The source artwork comes from your own ISO; this tool only writes local texture files.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
