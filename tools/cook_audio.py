#!/usr/bin/env python3
"""Cook audio in a disposable package tree; never rewrite authoring assets.

The runtime resolves <logical-path>.mkaudio before <logical-path>. The cooked
payload is ordinary Ogg/Vorbis, FLAC or IMA ADPCM/WAV, decoded by miniaudio.
FFmpeg and Python are build tools only, and are never shipped with the game.
"""
import argparse
import fnmatch
import hashlib
import json
import math
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

VERSION = 1
SUFFIX = ".mkaudio"
EXTENSIONS = {".wav", ".flac", ".ogg", ".mp3"}
CODECS = {"auto", "copy", "vorbis", "flac", "adpcm"}
DEFAULTS = {"codec": "auto", "quality": 4, "sampleRate": 0, "channels": 0,
            "musicThresholdSeconds": 5, "shortCodec": "flac"}


def read_json(path):
    return json.loads(Path(path).read_text(encoding="utf-8-sig"))


def within(path, parent):
    return path == parent or parent in path.parents


def file_hash(path):
    digest = hashlib.sha256()
    with path.open("rb") as source:
        for block in iter(lambda: source.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def settings(value):
    if not isinstance(value, dict):
        raise ValueError("audioCompression must be an object")
    unknown = set(value) - set(DEFAULTS)
    if unknown:
        raise ValueError("Unknown audioCompression settings: " + ", ".join(sorted(unknown)))
    result = dict(DEFAULTS, **value)
    if result["codec"] not in CODECS or result["shortCodec"] not in CODECS - {"auto"}:
        raise ValueError("Audio codec must be auto, copy, vorbis, flac or adpcm")
    for key, low, high in (("quality", -1, 10), ("musicThresholdSeconds", 0, 3600)):
        number = result[key]
        if isinstance(number, bool) or not isinstance(number, (int, float)) or not math.isfinite(number) or not low <= number <= high:
            raise ValueError(f"Invalid audioCompression.{key}")
    rate, channels = result["sampleRate"], result["channels"]
    if type(rate) is not int or (rate != 0 and not 8000 <= rate <= 192000):
        raise ValueError("sampleRate must be 0 (preserve) or 8000..192000")
    if type(channels) is not int or channels not in (0, 1, 2):
        raise ValueError("channels must be 0 (preserve), 1 or 2")
    return result


def configuration(manifest, platform):
    raw = manifest.get("audioCompression", {})
    if not isinstance(raw, dict) or type(raw.get("enabled", False)) is not bool:
        raise ValueError("audioCompression.enabled must be boolean")
    raw = dict(raw)
    enabled = raw.pop("enabled", False)
    overrides = raw.pop("overrides", [])
    platforms = raw.pop("platforms", {})
    if not isinstance(platforms, dict) or set(platforms) - {"android", "linux", "windows"}:
        raise ValueError("audioCompression.platforms supports android, linux and windows")
    base = settings(raw)
    for name, options in platforms.items():
        settings(dict(base, **options))
    base = settings(dict(base, **platforms.get(platform, {})))
    if not isinstance(overrides, list):
        raise ValueError("audioCompression.overrides must be an array")
    rules = []
    for item in overrides:
        if not isinstance(item, dict):
            raise ValueError("Audio override must be an object")
        item = dict(item)
        pattern = item.pop("pattern", None)
        if not isinstance(pattern, str) or not pattern or "\\" in pattern or pattern.startswith("/"):
            raise ValueError("Audio override needs a relative, slash-separated pattern")
        rules.append((pattern, settings(dict(base, **item))))
    return enabled, base, rules


def run(command):
    result = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
                            encoding="utf-8", errors="replace")
    if result.returncode:
        raise RuntimeError(f"{Path(command[0]).name} failed: {result.stderr[-2000:]}")
    return result.stdout


def find_tool(value):
    found = shutil.which(value)
    if not found:
        raise RuntimeError(f"Audio cooking requires {value}. Install FFmpeg (ffmpeg + ffprobe), "
                           "or set MIKAN_FFMPEG / MIKAN_FFPROBE. Authoring audio is unchanged.")
    return found


def probe(ffprobe, path):
    data = json.loads(run([ffprobe, "-v", "error", "-select_streams", "a:0", "-show_streams",
                           "-show_format", "-of", "json", str(path)]))
    if not data.get("streams"):
        raise ValueError(f"No audio stream: {path}")
    stream = data["streams"][0]
    duration = float(stream.get("duration", data.get("format", {}).get("duration", 0)))
    if not math.isfinite(duration) or duration <= 0:
        raise ValueError(f"Invalid audio duration: {path}")
    return {"codec": stream["codec_name"], "duration": duration,
            "sampleRate": int(stream["sample_rate"]), "channels": int(stream["channels"])}


def encode(ffmpeg, source, output, options):
    command = [ffmpeg, "-nostdin", "-hide_banner", "-loglevel", "error", "-y", "-i", str(source),
               "-map", "0:a:0", "-vn", "-map_metadata", "-1", "-threads", "1"]
    if options["sampleRate"]:
        command += ["-ar", str(options["sampleRate"])]
    if options["channels"]:
        command += ["-ac", str(options["channels"])]
    if options["codec"] == "vorbis":
        command += ["-c:a", "libvorbis", "-q:a", str(options["quality"]), "-f", "ogg"]
    elif options["codec"] == "flac":
        command += ["-c:a", "flac", "-compression_level", "8", "-f", "flac"]
    elif options["codec"] == "adpcm":
        command += ["-c:a", "adpcm_ima_wav", "-f", "wav"]
    else:
        raise ValueError("Unresolved audio codec")
    run(command + [str(output)])


def cook(args):
    manifest_path, root = args.manifest.resolve(), args.root.resolve()
    if not root.is_dir():
        raise ValueError(f"Package asset directory not found: {root}")
    # Also reject an enclosing tree: otherwise scanning it could reach sources.
    if within(root, manifest_path.parent) or within(manifest_path.parent, root):
        raise ValueError("Audio cook root and authoring project must be disjoint")
    if args.report and within(args.report.resolve(), manifest_path.parent):
        raise ValueError("Audio report must not overwrite authoring files")
    enabled, base, rules = configuration(read_json(manifest_path), args.platform)
    report = {"version": VERSION, "enabled": enabled, "platform": args.platform, "files": []}
    if not enabled:
        return report
    sources = sorted(p for p in root.rglob("*") if p.suffix.lower() in EXTENSIONS and p.is_file())
    if not sources:
        return report
    ffmpeg, ffprobe = find_tool(args.ffmpeg), find_tool(args.ffprobe)
    encoder_version = run([ffmpeg, "-version"]).splitlines()[0]
    cache = args.cache_dir.resolve() if args.cache_dir else None
    if cache:
        if within(cache, root) or within(cache, manifest_path.parent):
            raise ValueError("Audio cache must be outside both package assets and authoring project")
        cache.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="mikan-audio-cook-") as temporary:
        pending = []
        for index, source in enumerate(sources):
            if source.is_symlink() or not within(source.resolve(), root):
                raise ValueError(f"Audio cook refuses linked source: {source}")
            logical = source.relative_to(root).as_posix()
            output = Path(str(source) + SUFFIX)
            if output.exists() or Path(str(output) + ".json").exists():
                raise ValueError(f"Cooked audio would overwrite an existing asset: {output}")
            options = dict(base)
            for pattern, override in rules:
                if fnmatch.fnmatchcase(logical, pattern):
                    options = dict(override)  # Last matching rule wins.
            original = probe(ffprobe, source)
            if options["codec"] == "auto":
                if original["codec"] in {"vorbis", "mp3", "opus", "aac"} and not options["sampleRate"] and not options["channels"]:
                    options["codec"] = "copy"  # Avoid generational lossy encoding.
                else:
                    options["codec"] = ("vorbis" if original["duration"] >= options["musicThresholdSeconds"]
                                        else options["shortCodec"])
                    # FLAC cannot preserve arbitrary floating-point PCM exactly.
                    if options["codec"] == "flac" and original["codec"] in {"pcm_f32le", "pcm_f64le", "pcm_s32le", "pcm_s32be"}:
                        options["codec"] = "copy"
            row = {"path": logical, "sourceBytes": source.stat().st_size,
                   "outputBytes": source.stat().st_size, "source": original,
                   "codec": original["codec"], "action": "copy", "cacheHit": False}
            if options["codec"] == "copy" or (options["codec"] == "flac" and original["codec"] == "flac"
                                               and not options["sampleRate"] and not options["channels"]):
                report["files"].append(row)
                continue
            digest = file_hash(source)
            key = hashlib.sha256(json.dumps([VERSION, digest, options, encoder_version], sort_keys=True).encode()).hexdigest()
            cached = cache / (key + SUFFIX) if cache else None
            candidate = Path(temporary) / (str(index) + SUFFIX)
            if cached and cached.is_file():
                shutil.copyfile(cached, candidate)
                row["cacheHit"] = True
            else:
                encode(ffmpeg, source, candidate, options)
            encoded = probe(ffprobe, candidate)
            expected_rate = options["sampleRate"] or original["sampleRate"]
            expected_channels = options["channels"] or original["channels"]
            if encoded["sampleRate"] != expected_rate or encoded["channels"] != expected_channels:
                raise ValueError(f"Cooked sample rate/channel mismatch: {logical}")
            tolerance = .15 if options["codec"] == "adpcm" else .03
            if abs(encoded["duration"] - original["duration"]) > tolerance:
                raise ValueError(f"Cooked duration mismatch: {logical}")
            if cached and not row["cacheHit"]:
                with tempfile.NamedTemporaryFile(dir=cache, suffix=".tmp", delete=False) as cache_file:
                    temporary_cache = Path(cache_file.name)
                try:
                    shutil.copyfile(candidate, temporary_cache)
                    os.replace(temporary_cache, cached)
                finally:
                    temporary_cache.unlink(missing_ok=True)
            metadata = {"version": VERSION, "durationSeconds": encoded["duration"],
                        "sampleRate": encoded["sampleRate"], "channels": encoded["channels"]}
            metadata_text = json.dumps(metadata) + "\n"
            if candidate.stat().st_size + len(metadata_text.encode("utf-8")) < row["sourceBytes"]:
                row.update(outputBytes=candidate.stat().st_size + len(metadata_text.encode("utf-8")), codec=encoded["codec"],
                           action="cook", output=logical + SUFFIX, encoded=encoded)
                pending.append((source, output, candidate, metadata_text))
            else:
                row["reason"] = "Encoded file is not smaller; preserve original"
            report["files"].append(row)
        # All encoders and checks must succeed before removing any staged source.
        for source, output, candidate, metadata_text in pending:
            staged = output.with_suffix(output.suffix + ".tmp")
            shutil.copyfile(candidate, staged)
            os.replace(staged, output)
            Path(str(output) + ".json").write_text(metadata_text, encoding="utf-8")
            source.unlink()
    report["sourceBytes"] = sum(row["sourceBytes"] for row in report["files"])
    report["outputBytes"] = sum(row["outputBytes"] for row in report["files"])
    report["savedBytes"] = report["sourceBytes"] - report["outputBytes"]
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--manifest", type=Path, required=True, help="Authoring project.json (read only)")
    parser.add_argument("--root", type=Path, required=True, help="Disposable, already copied package assets")
    parser.add_argument("--platform", choices=["android", "linux", "windows"], required=True)
    parser.add_argument("--cache-dir", type=Path)
    parser.add_argument("--report", type=Path)
    parser.add_argument("--ffmpeg", default=os.environ.get("MIKAN_FFMPEG", "ffmpeg"))
    parser.add_argument("--ffprobe", default=os.environ.get("MIKAN_FFPROBE", "ffprobe"))
    args = parser.parse_args()
    try:
        report = cook(args)
        if args.report:
            args.report.parent.mkdir(parents=True, exist_ok=True)
            args.report.write_text(json.dumps(report, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
        print(f"Audio: {report.get('sourceBytes', 0)} -> {report.get('outputBytes', 0)} bytes; "
              f"saved {report.get('savedBytes', 0)} bytes; enabled={report['enabled']}")
        return 0
    except (ValueError, OSError, RuntimeError, KeyError, TypeError) as error:
        print(f"Audio cook failed: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
