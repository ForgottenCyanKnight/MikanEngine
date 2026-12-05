#!/usr/bin/env python3
"""Encode an approved startup image as WebP in a disposable build directory."""
import argparse
import hashlib
import io
import json
import os
from pathlib import Path
import sys
import tempfile


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--source", type=Path, required=True)
    p.add_argument("--output", type=Path, required=True)
    p.add_argument("--quality", type=int, default=90)
    p.add_argument("--max-edge", type=int, help="Downscale to fit this many pixels on the longest edge")
    p.add_argument("--report", type=Path)
    args = p.parse_args()
    try:
        if not 1 <= args.quality <= 100:
            raise ValueError("Startup WebP quality must be 1..100")
        if args.max_edge is not None and args.max_edge < 1:
            raise ValueError("Startup image maximum edge must be positive")
        if args.source.resolve() == args.output.resolve():
            raise ValueError("Startup cooking must not overwrite the authoring image")
        if args.report and args.report.resolve() in (args.source.resolve(), args.output.resolve()):
            raise ValueError("Startup report must not overwrite an image")
        from PIL import Image, features
        if not features.check("webp"):
            raise ValueError("Startup cooking requires Pillow with WebP support")
        original = args.source.read_bytes()
        with Image.open(io.BytesIO(original)) as source:
            if getattr(source, "n_frames", 1) != 1:
                raise ValueError("Startup image must be static")
            has_alpha = "A" in source.getbands() or "transparency" in source.info
            image = source.convert("RGBA" if has_alpha else "RGB")
        if args.max_edge is not None:
            image.thumbnail((args.max_edge, args.max_edge), Image.Resampling.LANCZOS)
        stream = io.BytesIO()
        image.save(stream, format="WEBP", quality=args.quality, method=4)
        encoded = stream.getvalue()
        with Image.open(io.BytesIO(encoded)) as decoded:
            if decoded.format != "WEBP" or decoded.size != image.size:
                raise ValueError("Invalid encoded startup image")
        args.output.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.NamedTemporaryFile(dir=args.output.parent, delete=False) as target:
            target.write(encoded)
            temporary = Path(target.name)
        try:
            os.replace(temporary, args.output)
        finally:
            temporary.unlink(missing_ok=True)
        report = dict(codec="webp-lossy", quality=args.quality, width=image.width, height=image.height,
                      sourceBytes=len(original), outputBytes=len(encoded),
                      sourceSha256=hashlib.sha256(original).hexdigest(), outputSha256=hashlib.sha256(encoded).hexdigest())
        if args.report:
            args.report.parent.mkdir(parents=True, exist_ok=True)
            args.report.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
        print(json.dumps(report))
        return 0
    except (ValueError, OSError, ImportError) as error:
        print("Startup image cook failed: " + str(error), file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
