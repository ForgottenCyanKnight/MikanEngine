#!/usr/bin/env python3
"""Check every packaged native library against an Android NDK API's exports.

This also catches prebuilt dependencies compiled for a newer API than minSdk.
It checks strong ELF imports and DT_NEEDED closure, not optional dlsym calls,
Java API guards, graphics features or driver correctness.
"""
import argparse
import json
from pathlib import Path
import re
import subprocess
import tempfile
import zipfile


def inspect(readelf, path):
    output = subprocess.check_output(
        [str(readelf), '--dyn-syms', '--dynamic', '--wide', str(path)], text=True)
    needed = re.findall(r'Shared library: \[([^\]]+)\]', output)
    exports, imports = set(), set()
    for line in output.splitlines():
        fields = line.split()
        if len(fields) < 8 or not fields[0].rstrip(':').isdigit():
            continue
        symbol = fields[7].split('@', 1)[0]
        if fields[6] == 'UND':
            if fields[4] == 'GLOBAL':
                imports.add(symbol)
        elif fields[4] in ('GLOBAL', 'WEAK') and fields[5] in ('DEFAULT', 'PROTECTED'):
            exports.add(symbol)
    return {'needed': needed, 'exports': exports, 'imports': imports}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--apk', type=Path, required=True)
    parser.add_argument('--ndk', type=Path, required=True)
    parser.add_argument('--api', type=int, default=24)
    parser.add_argument('--report', type=Path)
    args = parser.parse_args()
    hosts = list((args.ndk / 'toolchains/llvm/prebuilt').iterdir())
    host = next(p for p in hosts if (p / 'bin/llvm-readelf').is_file()
                or (p / 'bin/llvm-readelf.exe').is_file())
    readelf = host / ('bin/llvm-readelf.exe' if (host / 'bin/llvm-readelf.exe').exists()
                      else 'bin/llvm-readelf')
    triples = {'arm64-v8a': 'aarch64-linux-android', 'armeabi-v7a': 'arm-linux-androideabi',
               'x86': 'i686-linux-android', 'x86_64': 'x86_64-linux-android'}
    results = {}
    with zipfile.ZipFile(args.apk) as archive, tempfile.TemporaryDirectory() as work:
        for abi, triple in triples.items():
            names = [n for n in archive.namelist() if n.startswith(f'lib/{abi}/') and n.endswith('.so')]
            if not names:
                continue
            packaged = {}
            for name in names:
                path = Path(work) / abi / Path(name).name
                path.parent.mkdir(exist_ok=True)
                path.write_bytes(archive.read(name))
                packaged[path.name] = path
            system = host / 'sysroot/usr/lib' / triple / str(args.api)
            cache = {}

            def load(name):
                if name not in cache:
                    path = packaged.get(name, system / name)
                    cache[name] = inspect(readelf, path) if path.is_file() else None
                return cache[name]

            for name in packaged:
                info = load(name)
                visited, exports, missing_libraries = set(), set(), set()
                pending = [name]
                while pending:
                    dependency = pending.pop()
                    if dependency in visited:
                        continue
                    visited.add(dependency)
                    data = load(dependency)
                    if data is None:
                        missing_libraries.add(dependency)
                        continue
                    exports.update(data['exports'])
                    pending.extend(data['needed'])
                results[f'{abi}/{name}'] = {
                    'strongImports': len(info['imports']),
                    'missingLibraries': sorted(missing_libraries),
                    'unresolvedImports': sorted(info['imports'] - exports),
                }
    if not results:
        raise ValueError('APK contains no supported native libraries')
    report = {'api': args.api, 'apk': str(args.apk), 'libraries': results,
              'passed': all(not r['missingLibraries'] and not r['unresolvedImports']
                            for r in results.values())}
    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report, indent=2))
    return 0 if report['passed'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
