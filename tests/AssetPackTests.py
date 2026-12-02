#!/usr/bin/env python3
import json
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

try: import cryptography
except ImportError:
    print('Install Python cryptography to test encrypted resource packs');sys.exit(77)
tool=Path(__file__).resolve().parents[1]/'tools/asset_pack.py'
native=sys.argv[1]
with tempfile.TemporaryDirectory(prefix='mikan-pack-test-') as temporary:
    base=Path(temporary);key=base/'key';key.write_bytes(bytes(range(16)))
    for mode in ('plain','encrypted'):
        root=base/mode;(root/'nested').mkdir(parents=True)
        (root/'data.bin').write_bytes(bytes((i*17+3)&255 for i in range(200003)))
        (root/'nested/config.json').write_text('{"value":42}')
        (root/'empty.bin').write_bytes(b'')
        (root/'nested/repeated.txt').write_bytes(b'asset-data-'*16000)
        subprocess.run([sys.executable,str(tool),'build','--root',str(root),'--key-file',str(key),
                        '--mode',mode,'--remove-sources'],check=True)
        archive=root/'resources.pak'
        # A loose forged file must never override the archive namespace.
        (root/'unindexed.json').write_text('{"cheat":true}')
        (root/'nested/config.json').write_text('{"value":999}')
        subprocess.run([native,str(archive),str(root),str(key),mode],check=True)
        if mode=='plain':
            subprocess.run([native,str(archive),str(root),str(key),'reject'],check=True)
            continue
        data=archive.read_bytes()
        assert b'nested/config.json' not in data
        wrong=base/'wrong-key';wrong.write_bytes(bytes(16))
        subprocess.run([native,str(archive),str(root),str(wrong),'reject'],check=True)
        # Ciphertext, authenticated header, authenticated index, truncated file.
        for name,offset,action in [('payload',80,'reject-block'),('header',41,'reject'),('index',len(data)-2,'reject')]:
            damaged=bytearray(data);damaged[offset]^=0x40
            target=root/(name+'.pak');target.write_bytes(damaged)
            subprocess.run([native,str(target),str(root),str(key),action],check=True)
        target=root/'truncated.pak';target.write_bytes(data[:-7])
        subprocess.run([native,str(target),str(root),str(key),'reject'],check=True)
print('PASS: Python AESGCM/HKDF interoperates with native Mbed TLS; tampering and downgrades rejected')
