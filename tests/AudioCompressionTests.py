#!/usr/bin/env python3
"""Real FFmpeg + native engine decoder/package contract. No game assets needed."""
import argparse
import hashlib
import json
import math
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
import wave

ARGS = None
COOKER = Path(__file__).resolve().parents[1] / "tools/cook_audio.py"


def wave_file(path, seconds):
    path.parent.mkdir(parents=True, exist_ok=True)
    rate = 44100
    samples = bytearray()
    for i in range(int(rate * seconds)):
        a = int(10000 * math.sin(i * 440 * math.tau / rate) + 4000 * math.sin(i * 923 * math.tau / rate))
        samples += struct.pack("<hh", a, a // 2)
    with wave.open(str(path), "wb") as output:
        output.setnchannels(2); output.setsampwidth(2); output.setframerate(rate)
        output.writeframes(samples)


class AudioCompressionTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="mikan-audio-test-")
        self.base = Path(self.temp.name)
        self.source = self.base / "source"
        self.source.mkdir()
        self.manifest = self.source / "project.json"
        self.stage = self.base / "stage"
        self.stage.mkdir()
        self.report = self.base / "report.json"
        self.configure({"enabled": True})

    def tearDown(self):
        self.temp.cleanup()

    def configure(self, settings):
        self.manifest.write_text(json.dumps({"audioCompression": settings}), encoding="utf-8")

    def invoke(self, root=None, success=True, tools=True):
        result = subprocess.run([sys.executable, str(COOKER), "--manifest", str(self.manifest),
            "--root", str(root or self.stage), "--platform", "android", "--cache-dir", str(self.base / "cache"),
            "--report", str(self.report), "--ffmpeg", ARGS.ffmpeg if tools else "missing-mikan-encoder",
            "--ffprobe", ARGS.ffprobe if tools else "missing-mikan-probe"], capture_output=True, text=True)
        self.assertEqual(result.returncode == 0, success, result.stdout + result.stderr)
        return json.loads(self.report.read_text()) if success else result.stderr

    def test_disabled_needs_no_codec_tools(self):
        self.configure({"enabled": False})
        wave_file(self.stage / "effect.wav", .25)
        self.assertFalse(self.invoke(tools=False)["enabled"])
        self.assertTrue((self.stage / "effect.wav").is_file())

    def test_authoring_tree_is_rejected(self):
        self.assertIn("disjoint", self.invoke(root=self.source, success=False))

    def test_bad_settings_and_missing_tools_fail(self):
        wave_file(self.stage / "effect.wav", .25)
        self.configure({"enabled": True, "codec": "not-a-codec"})
        self.assertIn("codec", self.invoke(success=False))
        self.configure({"enabled": True})
        self.assertIn("requires", self.invoke(success=False, tools=False))
        self.assertTrue((self.stage / "effect.wav").is_file())

    def test_encode_failure_keeps_all_staged_sources(self):
        wave_file(self.stage / "a.wav", 6)
        (self.stage / "z.wav").write_bytes(b"bad audio")
        self.invoke(success=False)
        self.assertTrue((self.stage / "a.wav").exists())
        self.assertFalse((self.stage / "a.wav.mkaudio").exists())

    def test_real_codecs_cache_and_native_playback(self):
        self.configure({"enabled": True, "platforms": {"android": {"quality": 3}},
            "overrides": [{"pattern": "effects/adpcm.wav", "codec": "adpcm"},
                          {"pattern": "keep.wav", "codec": "copy"}]})
        for name, duration in (("music.wav", 6), ("effects/lossless.wav", .25),
                               ("effects/adpcm.wav", .25), ("keep.wav", .25)):
            wave_file(self.source / name, duration)
        subprocess.run([ARGS.ffmpeg, "-nostdin", "-v", "error", "-i", str(self.source / "music.wav"),
            "-c:a", "libvorbis", "-q:a", "4", str(self.source / "existing.ogg")], check=True)
        files = [p for p in self.source.rglob("*") if p.suffix in {".wav", ".ogg"}]
        hashes = {p: hashlib.sha256(p.read_bytes()).hexdigest() for p in files}
        for p in files:
            target = self.stage / p.relative_to(self.source)
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(p, target)
        report = self.invoke()
        rows = {row["path"]: row for row in report["files"]}
        self.assertEqual(rows["music.wav"]["codec"], "vorbis")
        self.assertEqual(rows["effects/lossless.wav"]["codec"], "flac")
        self.assertEqual(rows["effects/adpcm.wav"]["codec"], "adpcm_ima_wav")
        self.assertEqual(rows["keep.wav"]["action"], "copy")
        self.assertEqual(rows["existing.ogg"]["action"], "copy")
        self.assertLess(rows["music.wav"]["outputBytes"], rows["music.wav"]["sourceBytes"] * .2)
        for logical, row in rows.items():
            if row["action"] != "cook":
                continue
            self.assertFalse((self.stage / logical).exists())
            self.assertTrue((self.stage / row["output"]).exists())
            self.assertEqual(row["encoded"]["sampleRate"], 44100)
            self.assertEqual(row["encoded"]["channels"], 2)
            if ARGS.desktop_test:
                subprocess.run([ARGS.desktop_test, str(self.stage / logical), str(row["encoded"]["duration"])], check=True)
            if ARGS.vfs_test:
                subprocess.run([ARGS.vfs_test, str(self.stage / row["output"])], check=True)
        self.assertEqual(hashes, {p: hashlib.sha256(p.read_bytes()).hexdigest() for p in files})
        # A fresh asset synchronization reuses encoded cache entries.
        shutil.rmtree(self.stage); self.stage.mkdir()
        for p in files:
            target = self.stage / p.relative_to(self.source)
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(p, target)
        cached = self.invoke()
        self.assertTrue(all(row["cacheHit"] for row in cached["files"] if row["action"] == "cook"))


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--ffmpeg", default="ffmpeg")
    parser.add_argument("--ffprobe", default="ffprobe")
    parser.add_argument("--desktop-test")
    parser.add_argument("--vfs-test")
    ARGS, remaining = parser.parse_known_args()
    unittest.main(argv=[sys.argv[0]] + remaining)
