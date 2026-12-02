#!/usr/bin/env python3
"""Real encoder -> engine decoder -> encrypted VFS integration contracts."""
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

try:
    from PIL import Image, features
    import cryptography
    if not features.check("webp"):
        raise ImportError("Pillow WebP support unavailable")
except ImportError as error:
    print(error)
    sys.exit(77)

repo = Path(__file__).resolve().parents[1]
native = Path(sys.argv[1]).resolve()
cooker = repo / "tools/cook_textures.py"
packer = repo / "tools/asset_pack.py"


def run(command, good=True):
    p = subprocess.run([str(x) for x in command], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    assert (p.returncode == 0) == good, (command, p.returncode, p.stdout, p.stderr)
    return p


with tempfile.TemporaryDirectory(prefix="mikan-texture-test-") as temporary:
    root = Path(temporary)
    author = root / "author"
    author.mkdir()
    manifest = author / "project.json"
    manifest.write_text(json.dumps({"textureCompression": {"enabled": True, "minSavingsBytes": 64}}))
    image = Image.new("RGBA", (257, 131))
    image.putdata([((x * 7) % 256, (y * 13) % 256, (x + y) % 256,
                    0 if (x + y) % 3 == 0 else (127 if x % 2 else 255))
                   for y in range(131) for x in range(257)])
    image.save(author / "sprite.png", compress_level=0)
    # Tiny savings below the configured threshold keep the original PNG.
    Image.new("RGBA", (1, 1)).save(author / "tiny.png")
    Image.new("I;16", (8, 8), 1024).save(author / "height.png", compress_level=0)
    hashes = {p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in author.iterdir()}
    package = root / "package"
    shutil.copytree(author, package)
    report = root / "report.json"
    command = [sys.executable, cooker, "--manifest", manifest, "--root", package,
               "--platform", "android", "--cache-dir", root / "cache", "--report", report]
    run(command)
    summary = json.loads(report.read_text())
    assert summary["savedBytes"] > 0
    assert (package / "sprite.png").read_bytes()[8:12] == b"WEBP"
    assert (package / "tiny.png").read_bytes().startswith(b"\x89PNG")
    assert (package / "height.png").read_bytes() == (author / "height.png").read_bytes()
    assert any(x["path"] == "height.png" and "bit depth" in x["reason"] for x in summary["files"])
    assert hashes == {p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in author.iterdir()}
    expected = struct.pack("<II", *image.size) + image.tobytes()
    output = root / "pixels.bin"
    for path in (author / "sprite.png", package / "sprite.png"):
        run([native, path, output])
        assert output.read_bytes() == expected
    run([native, package / "tiny.png", output])
    assert output.read_bytes() == struct.pack("<II", 1, 1) + bytes(4)
    # Corrupt and animated WebP must not silently become a placeholder image.
    bad = root / "bad.webp"
    bad.write_bytes((package / "sprite.png").read_bytes()[:25])
    run([native, bad, output], False)
    anim = root / "animated.webp"
    image.save(anim, save_all=True, append_images=[Image.new("RGBA", image.size, "red")], duration=100, loop=0, lossless=True)
    run([native, anim, output], False)
    # Cache, platform opt-out and source-tree protection.
    shutil.rmtree(package)
    shutil.copytree(author, package)
    run(command)
    assert any(x["cacheHit"] for x in json.loads(report.read_text())["files"])
    run([sys.executable, cooker, "--manifest", manifest, "--root", author, "--platform", "android"], False)
    manifest.write_text(json.dumps({"textureCompression": {"enabled": True, "platforms": {"android": {"enabled": False}}}}))
    shutil.rmtree(package)
    shutil.copytree(author, package)
    run(command)
    assert (package / "sprite.png").read_bytes() == (author / "sprite.png").read_bytes()
    manifest.write_text(json.dumps({"textureCompression": {"enabled": True}}))
    run(command)
    # Package only the cooked content, then read the unchanged PNG logical path
    # through the authenticated archive using the production native decoder.
    key = root / "key"
    key.write_bytes(os.urandom(16))
    run([sys.executable, packer, "build", "--root", package, "--key-file", key,
         "--mode", "encrypted", "--remove-sources"])
    run([native, package / "sprite.png", output, package / "resources.pak", package, key])
    assert output.read_bytes() == expected
    assert not (package / "sprite.png").exists()
    print("PNG/WebP exact RGBA, transparency, corruption, animation, cooking, cache, opt-out and encrypted VFS passed")
