#!/usr/bin/env python3
"""Build indexed plain/AES-128-GCM resource packs. Encrypt after asset cooking.

Only the builder uses Python cryptography; the engine uses a minimal Mbed TLS
subset. A fresh 128-bit salt derives an archive key with HKDF-SHA256. Nonce zero
authenticates the index, and payload blocks use distinct monotonically numbered
96-bit nonces. Header and file/block identities are authenticated as AAD.
"""
import argparse
import json
import os
from pathlib import Path
import secrets
import struct
import sys
import tempfile
import zlib

HEADER = struct.Struct('<8sIIIIQQ16sQ16s')
MAGIC = b'MIKPAK01'
INFO = b'MikanAssetPack-v1'


def keygen(path):
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open('xb') as out:
        out.write(secrets.token_bytes(16))
    try: path.chmod(0o600)
    except OSError: pass


def build(args):
    root = args.root.resolve()
    output = args.output.resolve() if args.output else root / 'resources.pak'
    if not root.is_dir(): raise ValueError('Package root does not exist')
    if args.chunk_size not in (65536, 131072, 262144): raise ValueError('Use 64, 128 or 256 KiB blocks')
    if (root / '.git').exists() or (root / 'CMakeLists.txt').exists():
        raise ValueError('Build a disposable package tree first; never pack a source checkout')
    files = []
    for path in sorted(root.rglob('*')):
        if not path.is_file() or path == output: continue
        logical = path.relative_to(root).as_posix()
        if args.include and not any(logical == prefix or logical.startswith(prefix.rstrip('/') + '/') for prefix in args.include): continue
        if path.is_symlink() or root not in path.resolve().parents: raise ValueError('Linked package assets are not supported')
        if logical.endswith('.pak'): continue
        files.append((logical, path))
    if not files: raise ValueError('No package assets selected')
    if len(files)>100000:raise ValueError('Archive has too many files')
    encrypted = args.mode == 'encrypted'
    key = args.key_file.read_bytes()
    if len(key) != 16: raise ValueError('Key must contain 16 bytes')
    salt = secrets.token_bytes(16)
    cipher = None
    if encrypted:
        from cryptography.hazmat.primitives.ciphers.aead import AESGCM
        from cryptography.hazmat.primitives.kdf.hkdf import HKDF
        from cryptography.hazmat.primitives import hashes
        cipher = AESGCM(HKDF(algorithm=hashes.SHA256(), length=16, salt=salt, info=INFO).derive(key))
    entries, offset, counter = [], HEADER.size, 1
    output.parent.mkdir(parents=True, exist_ok=True)
    temporary = None
    compression_temp = tempfile.TemporaryDirectory(prefix='mikan-pack-compress-')
    try:
        payloads=[]
        for file_id,(logical,path) in enumerate(files):
            size=path.stat().st_size;payload=path;compressed=False
            if path.suffix.lower() in {'.json','.txt','.fnt','.list','.spv','.glsl'} and size<=64*1024*1024:
                data=zlib.compress(path.read_bytes(),6)
                if len(data)+32<size:
                    payload=Path(compression_temp.name)/str(file_id);payload.write_bytes(data);compressed=True
            stored=payload.stat().st_size
            count=(stored+args.chunk_size-1)//args.chunk_size
            entries.append({'path':logical,'size':size,'storedSize':stored,'compression':int(compressed),
                            'offset':offset,'firstBlock':counter})
            payloads.append(payload)
            offset+=stored+(count*16 if encrypted else 0);counter+=count
        if counter>0xffffffff:raise ValueError('Archive has too many blocks')
        index=json.dumps(entries,ensure_ascii=False,separators=(',',':')).encode('utf-8')
        if len(index)>16*1024*1024:raise ValueError('Archive index exceeds 16 MiB')
        header=HEADER.pack(MAGIC,1,int(encrypted),args.chunk_size,len(entries),offset,len(index),salt,offset-HEADER.size,bytes(16))
        with tempfile.NamedTemporaryFile(dir=output.parent, delete=False, suffix='.pak-tmp') as out:
            temporary = Path(out.name)
            out.write(header)
            for file_id, (entry, path) in enumerate(zip(entries, payloads)):
                with path.open('rb') as source:
                    block = 0
                    while True:
                        data = source.read(args.chunk_size)
                        if not data: break
                        if cipher:
                            nonce = bytes(8) + struct.pack('>I', entry['firstBlock'] + block)
                            aad = header + struct.pack('<III', file_id, block, len(data))
                            data = cipher.encrypt(nonce, data, aad)
                        out.write(data)
                        block += 1
            if out.tell() != offset: raise ValueError('Source assets changed during packing')
            out.write(cipher.encrypt(bytes(12), index, header) if cipher else index)
        os.replace(temporary, output)
    finally:
        if temporary and temporary.exists(): temporary.unlink()
        compression_temp.cleanup()
    # Sources here are already-disposable package copies, not authoring assets.
    if args.remove_sources:
        for _, path in files: path.unlink()
    report = {'version':1,'mode':args.mode,'files':len(entries),'chunkSize':args.chunk_size,
              'sourceBytes':sum(entry['size'] for entry in entries),'packBytes':output.stat().st_size,
              'blocks':counter-1,'indexBytes':len(index),'compressedFiles':sum(e['compression'] for e in entries)}
    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(json.dumps(report,indent=2)+'\n')
    print(json.dumps(report))


def main():
    p=argparse.ArgumentParser(description=__doc__);sub=p.add_subparsers(dest='command',required=True)
    k=sub.add_parser('keygen');k.add_argument('--key-file',type=Path,required=True)
    b=sub.add_parser('build');b.add_argument('--root',type=Path,required=True);b.add_argument('--output',type=Path)
    b.add_argument('--key-file',type=Path,required=True);b.add_argument('--mode',choices=['plain','encrypted'],required=True)
    b.add_argument('--chunk-size',type=int,default=65536);b.add_argument('--include',action='append',default=[])
    b.add_argument('--remove-sources',action='store_true');b.add_argument('--report',type=Path)
    args=p.parse_args()
    try:
        if args.command=='keygen':keygen(args.key_file)
        else:build(args)
    except (OSError,ValueError,ImportError) as error:
        print('Resource pack failed: '+str(error),file=sys.stderr);return 1
    return 0


if __name__=='__main__':sys.exit(main())
