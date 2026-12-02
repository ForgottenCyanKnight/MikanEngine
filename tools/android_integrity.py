#!/usr/bin/env python3
"""Freeze an Android signing identity, seal final payloads, then sign the APK."""
import argparse
import base64
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile
import zipfile

MANIFEST = 'assets/mikan-integrity.manifest'
SIGNATURE = 'assets/mikan-integrity.sig'
ROOT = Path(__file__).resolve().parent.parent


def build_tool(directory, name):
    for suffix in ('', '.exe', '.bat'):
        path = directory / (name + suffix)
        if path.is_file(): return path
    raise FileNotFoundError('Android build tool not found: ' + name)


def excluded(name):
    return name in (MANIFEST, SIGNATURE) or bool(re.fullmatch(r'META-INF/(MANIFEST\.MF|[^/]+\.(SF|RSA|DSA|EC))', name))


def configuration(path):
    data = json.loads(path.read_text())
    for field in ('storeFile', 'keyAlias', 'storePasswordEnv', 'keyPasswordEnv'):
        if not isinstance(data.get(field), str) or not data[field]:
            raise ValueError('Missing signing configuration field: ' + field)
    store = Path(data['storeFile']).expanduser()
    if not store.is_absolute(): store = path.resolve().parent / store
    if not store.is_file(): raise ValueError('Signing keystore does not exist')
    data['storeFile'] = str(store.resolve())
    for field in ('storePasswordEnv', 'keyPasswordEnv'):
        if not re.fullmatch(r'[A-Za-z_][A-Za-z0-9_]*', data[field]) or data[field] not in os.environ:
            raise ValueError('Signing password environment variable is missing: ' + data[field])
    return data


def signing_tool(java, config, mode, output, source=None):
    command = [str(java), str(ROOT/'tools/android_integrity/MikanSigningTool.java'), mode,
               config['storeFile'], config['keyAlias'], config['storePasswordEnv'],
               config['keyPasswordEnv'], str(output)]
    if source is not None: command.append(str(source))
    subprocess.run(command, check=True)


def identity(args):
    if not re.fullmatch(r'[A-Za-z][A-Za-z0-9_.]*', args.package) or not args.version.isdigit():
        raise ValueError('Invalid application identity')
    args.output.mkdir(parents=True, exist_ok=True)
    config = configuration(args.config)
    signing_tool(args.java, config, 'identity', args.output/'identity.json')
    data = json.loads((args.output/'identity.json').read_text())
    data.update({'package': args.package, 'version': args.version, 'abi': 'arm64-v8a'})
    (args.output/'identity.json').write_text(json.dumps(data, indent=2)+'\n')
    fields = {'PACKAGE':data['package'], 'VERSION':data['version'], 'ABI':data['abi'],
              'SIGNER':data['signerSha256'], 'PUBLIC_KEY':data['publicKey'],
              'KEY_ALGORITHM':data['keyAlgorithm'], 'SIGNATURE_ALGORITHM':data['signatureAlgorithm']}
    java = args.java_output/'com/mikanengine/MikanIntegrityPolicy.java'
    java.parent.mkdir(parents=True, exist_ok=True)
    java.write_text('package com.mikanengine;\nfinal class MikanIntegrityPolicy {\n' +
                    ''.join(' static final String '+k+' = '+json.dumps(v)+';\n' for k,v in fields.items())+'}\n')
    args.native_output.mkdir(parents=True, exist_ok=True)
    public = base64.b64decode(data['publicKey'], validate=True)
    header = '#pragma once\n#include <cstdint>\nnamespace MikanIntegrityPolicy {\n'
    header += ''.join('inline constexpr char '+k+'[] = '+json.dumps(v)+';\n' for k,v in fields.items() if k != 'PUBLIC_KEY')
    header += 'inline constexpr uint8_t PUBLIC_KEY[] = {'+','.join(map(str,public))+'};\n}\n'
    (args.native_output/'MikanIntegrityPolicy.h').write_text(header)


def manifest_for(archive, data):
    lines = ['MIKAN-INTEGRITY-1', 'package\t'+data['package'], 'version\t'+data['version'],
             'signer\t'+data['signerSha256']]
    seen = set()
    for item in sorted(archive.infolist(), key=lambda i:i.filename):
        name = item.filename
        if name in seen: raise ValueError('Duplicate ZIP entry: '+name)
        seen.add(name)
        if item.is_dir() or excluded(name): continue
        if any(c in name for c in '\t\r\n\0\\') or name.startswith('/') or any(p in ('','.','..') for p in name.split('/')):
            raise ValueError('Invalid APK entry name')
        digest = hashlib.sha256()
        with archive.open(item) as source:
            while block := source.read(1024*1024): digest.update(block)
        lines.append(digest.hexdigest()+'\t'+str(item.file_size)+'\t'+name)
    return ('\n'.join(lines)+'\n').encode()


def seal(args):
    config = configuration(args.config); data = json.loads(args.identity.read_text())
    args.output.mkdir(parents=True, exist_ok=True)
    metadata = json.loads((args.input/'output-metadata.json').read_text())
    reports = []
    for element in metadata['elements']:
        source = args.input/element['outputFile']
        output_name = source.name.replace('-unsigned.apk', '.apk')
        with tempfile.TemporaryDirectory(prefix='mikan-seal-') as work:
            work = Path(work)
            current_identity = work/'identity.json'
            signing_tool(args.java, config, 'identity', current_identity)
            current = json.loads(current_identity.read_text())
            for name in ('signerSha256','publicKey','keyAlgorithm','signatureAlgorithm'):
                if current[name] != data[name]: raise ValueError('Signing identity changed during build; rebuild the policy first')
            with zipfile.ZipFile(source) as original:
                payload = manifest_for(original, data)
                (work/'manifest').write_bytes(payload)
                signing_tool(args.java, config, 'sign', work/'signature', work/'manifest')
                with zipfile.ZipFile(work/'sealed.apk', 'w') as target:
                    for entry in original.infolist():
                        if excluded(entry.filename): continue
                        target.writestr(entry, original.read(entry))
                    target.writestr(MANIFEST, payload, compress_type=zipfile.ZIP_DEFLATED)
                    target.writestr(SIGNATURE, (work/'signature').read_bytes(), compress_type=zipfile.ZIP_STORED)
            subprocess.run([str(build_tool(args.build_tools,'zipalign')), '-P','16','-f','4',str(work/'sealed.apk'),str(work/'aligned.apk')],check=True)
            output = args.output/output_name
            subprocess.run([str(build_tool(args.build_tools,'apksigner')),'sign','--ks',config['storeFile'],
                            '--ks-key-alias',config['keyAlias'],'--ks-pass','env:'+config['storePasswordEnv'],
                            '--key-pass','env:'+config['keyPasswordEnv'],'--v2-signing-enabled','true',
                            '--out',str(output),str(work/'aligned.apk')],check=True)
            subprocess.run([str(build_tool(args.build_tools,'apksigner')),'verify',str(output)],check=True)
            subprocess.run([str(build_tool(args.build_tools,'zipalign')),'-c','-P','16','4',str(output)],check=True)
            certificate = subprocess.check_output([str(build_tool(args.build_tools,'apksigner')),'verify','--print-certs',str(output)],text=True)
            if 'certificate SHA-256 digest: '+data['signerSha256'] not in certificate:
                raise ValueError('Final APK signer does not match compiled identity')
            reports.append({'file':output_name,'bytes':output.stat().st_size,
                            'sha256':hashlib.sha256(output.read_bytes()).hexdigest(),
                            'payloadEntries':len(payload.decode().splitlines())-4,
                            'signerSha256':data['signerSha256']})
            element['outputFile'] = output_name
    (args.output/'output-metadata.json').write_text(json.dumps(metadata,indent=2)+'\n')
    (args.output/'integrity-report.json').write_text(json.dumps(reports,indent=2)+'\n')
    print(json.dumps(reports,indent=2))


def main():
    parser=argparse.ArgumentParser(description=__doc__); sub=parser.add_subparsers(dest='command',required=True)
    for name in ('identity','seal'):
        p=sub.add_parser(name);p.add_argument('--config',type=Path,required=True);p.add_argument('--java',type=Path,required=True)
        p.add_argument('--output',type=Path,required=True)
        if name=='identity':
            p.add_argument('--java-output',type=Path,required=True);p.add_argument('--native-output',type=Path,required=True)
            p.add_argument('--package',required=True);p.add_argument('--version',required=True)
        else:
            p.add_argument('--identity',type=Path,required=True);p.add_argument('--input',type=Path,required=True)
            p.add_argument('--build-tools',type=Path,required=True)
    args=parser.parse_args()
    try: globals()[args.command](args)
    except (ValueError,OSError,subprocess.CalledProcessError) as error:
        parser.exit(1,'Android integrity build failed: '+str(error)+'\n')


if __name__=='__main__': main()
