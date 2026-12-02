#!/usr/bin/env python3
"""Lossless WebP cooking in a disposable package tree; logical paths stay stable.

Authoring PNGs are never modified. ImageIO detects the cooked payload by magic,
so scene/atlas references and authenticated pack paths need no rewriting.
"""
import argparse
import hashlib
import io
import json
import os
from pathlib import Path
import shutil
import sys
import tempfile

VERSION = 1


def inside(path, root):
    return path == root or root in path.parents


def configuration(manifest, platform):
    raw = manifest.get("textureCompression", {})
    if not isinstance(raw, dict):
        raise ValueError("textureCompression must be an object")
    raw = dict(raw)
    platforms = raw.pop("platforms", {})
    if not isinstance(platforms, dict) or set(platforms) - {"android", "linux", "windows"}:
        raise ValueError("Invalid textureCompression.platforms")
    defaults = dict(enabled=False, format="webp-lossless", method=4, minSavingsBytes=32)
    def checked(value):
        if not isinstance(value, dict) or set(value) - set(defaults):
            raise ValueError("Unknown textureCompression setting")
        result = dict(defaults, **value)
        if type(result["enabled"]) is not bool or result["format"] != "webp-lossless":
            raise ValueError("Only optional lossless WebP cooking is supported")
        for key, maximum in (("method", 6), ("minSavingsBytes", 16 * 1024 * 1024)):
            if type(result[key]) is not int or not 0 <= result[key] <= maximum:
                raise ValueError("Invalid textureCompression." + key)
        return result
    base = checked(raw)
    for options in platforms.values():
        if not isinstance(options, dict):
            raise ValueError("Texture platform options must be an object")
        checked(dict(base, **options))
    return checked(dict(base, **platforms.get(platform, {})))


def cook(args):
    root, manifest = args.root.resolve(), args.manifest.resolve()
    if not root.is_dir() or inside(root, manifest.parent) or inside(manifest.parent, root):
        raise ValueError("Texture cook root and authoring project must be disjoint directories")
    if args.report and (inside(args.report.resolve(), manifest.parent) or inside(args.report.resolve(), root)):
        raise ValueError("Texture report must be outside authoring and asset directories")
    options = configuration(json.loads(manifest.read_text(encoding="utf-8-sig")), args.platform)
    report = dict(version=VERSION, platform=args.platform, **options, files=[])
    if not options["enabled"]:
        return report
    from PIL import Image, features, __version__ as pillow_version
    if not features.check("webp"):
        raise ValueError("Pillow needs WebP support for texture cooking")
    encoder = [pillow_version, features.version("webp")]
    report["encoder"] = encoder
    cache = args.cache_dir.resolve() if args.cache_dir else None
    if cache:
        if inside(cache, root) or inside(cache, manifest.parent):
            raise ValueError("Texture cache must be outside source and package assets")
        cache.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="mikan-texture-cook-") as temporary:
        pending = []
        for index, source in enumerate(sorted(root.rglob("*"))):
            if source.suffix.lower() != ".png" or not source.is_file():
                continue
            if source.is_symlink() or not inside(source.resolve(), root):
                raise ValueError("Refusing linked texture: " + str(source))
            original = source.read_bytes()
            row = dict(path=source.relative_to(root).as_posix(), sourceBytes=len(original),
                       outputBytes=len(original), action="copy", cacheHit=False)
            with Image.open(io.BytesIO(original)) as image:
                if image.format == "WEBP":
                    row["action"] = "already-cooked"
                    report["files"].append(row)
                    continue
                if image.format != "PNG":
                    raise ValueError("Expected a PNG authoring image: " + str(source))
                # WebP stores eight-bit channels. Pillow's RGBA conversion of
                # a 16-bit PNG is not proof of lossless source preservation.
                if len(original) < 26 or original[24] > 8:
                    row["reason"] = "Preserve PNG bit depth greater than 8"
                    report["files"].append(row)
                    continue
                if getattr(image, "n_frames", 1) != 1:
                    row["reason"] = "Preserve animated PNG"
                    report["files"].append(row)
                    continue
                rgba = image.convert("RGBA")
                profile = image.info.get("icc_profile", b"")
            row.update(width=rgba.width, height=rgba.height)
            key = hashlib.sha256(json.dumps([VERSION, hashlib.sha256(original).hexdigest(),
                                            options, encoder], sort_keys=True).encode()).hexdigest()
            cached = cache / (key + ".webp") if cache else None
            if cached and cached.is_file():
                encoded = cached.read_bytes()
                row["cacheHit"] = True
            else:
                buffer = io.BytesIO()
                rgba.save(buffer, format="WEBP", lossless=True, exact=True,
                          method=options["method"], icc_profile=profile)
                encoded = buffer.getvalue()
            with Image.open(io.BytesIO(encoded)) as decoded:
                if decoded.format != "WEBP" or decoded.size != rgba.size or decoded.convert("RGBA").tobytes() != rgba.tobytes():
                    raise ValueError("Cooked WebP failed exact RGBA verification: " + row["path"])
            row["exactRgbaMatch"] = True
            if cached and not row["cacheHit"]:
                with tempfile.NamedTemporaryFile(dir=cache, delete=False) as output:
                    output.write(encoded)
                    staged = Path(output.name)
                os.replace(staged, cached)
            if len(encoded) + options["minSavingsBytes"] < len(original):
                candidate = Path(temporary) / str(index)
                candidate.write_bytes(encoded)
                pending.append((source, candidate))
                row.update(action="cook", outputBytes=len(encoded), encoding="webp-lossless")
            else:
                row["reason"] = "WebP does not save enough bytes; preserve PNG"
            report["files"].append(row)
        # Validate every conversion before replacing any staged image. The
        # source path is logical; its cooked payload is content-sniffed WebP.
        for source, candidate in pending:
            staged = source.with_name(source.name + ".mikan-cook-tmp")
            shutil.copyfile(candidate, staged)
            os.replace(staged, source)
    report["sourceBytes"] = sum(x["sourceBytes"] for x in report["files"])
    report["outputBytes"] = sum(x["outputBytes"] for x in report["files"])
    report["savedBytes"] = report["sourceBytes"] - report["outputBytes"]
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--manifest", type=Path, required=True)
    parser.add_argument("--root", type=Path, required=True)
    parser.add_argument("--platform", choices=["android", "linux", "windows"], required=True)
    parser.add_argument("--cache-dir", type=Path)
    parser.add_argument("--report", type=Path)
    args = parser.parse_args()
    try:
        report = cook(args)
        if args.report:
            args.report.parent.mkdir(parents=True, exist_ok=True)
            args.report.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
        print(f"Textures: {report.get('sourceBytes', 0)} -> {report.get('outputBytes', 0)} bytes; "
              f"saved {report.get('savedBytes', 0)} bytes; enabled={report['enabled']}")
        return 0
    except (ValueError, OSError, RuntimeError, ImportError, TypeError) as error:
        print(f"Texture cook failed: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
