#!/usr/bin/env python3
"""Build a compile-only compact FS request, or check a harvested pack against the same keys."""
import argparse
import csv
import json
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'native/tools/seed'))
import shl

def fragments(file):
    data = file.read_bytes()
    if data[:8] != b'VGXPACK1':
        raise ValueError("bad pack magic")
    count, start = struct.unpack_from('<II', data, 8)
    if not 16 + 24 * count <= start <= len(data):
        raise ValueError("bad pack index")
    seen = set()
    for key, kind, off, size, reserved in struct.iter_unpack('<QIIII', data[16:16 + count * 24]):
        if (kind, key) in seen or kind > 1 or reserved or off < start or off % 16 or size < 32 or off + size > len(data):
            raise ValueError("invalid pack entry")
        if data.find(b'GXP\0', off, off + 12) - off not in (4, 8):
            raise ValueError("bad program header")
        seen.add((kind, key))
    return {key for kind, key in seen if kind == 1}

def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('catalogue', type=Path)
    cli.add_argument('csv', type=Path)
    cli.add_argument('pack', type=Path)
    cli.add_argument('--request', type=Path, help='new .shl of missing keys; otherwise fail on any missing key')
    a = cli.parse_args()
    source = shl.read(a.catalogue)
    have = fragments(a.pack)
    with a.csv.open() as f:
        rows = [r for r in csv.DictReader(line for line in f if not line.startswith('#'))
                if r['catalogue'] == 'catalogue33-master' and r['kind'] == 'fs']
    if not rows or len(rows) != len(source.fs) or any(int(r['ordinal']) != i for i, r in enumerate(rows)):
        raise ValueError("shader list does not match census")
    expected = {}
    for r, raw in zip(rows, source.fs):
        if r['rewrite'] == 'rewritten':
            expected.setdefault(int(r['compact_hash'], 16), raw)
    if not expected:
        raise ValueError("no compact variants")
    missing = expected.keys() - have
    print(json.dumps(dict(fragment_keys=len(rows), unique_variants=len(expected),
                          packed=len(expected) - len(missing), missing=len(missing),
                          declared_rows_before=sum(int(r['old_tev_rows']) for r in rows),
                          declared_rows_after=sum(int(r['new_tev_rows']) for r in rows)), indent=2))
    if not a.request:
        return 1 if missing else 0
    if a.request.exists() or Path(str(a.request) + '.tmp').exists():
        raise ValueError("refusing to overwrite an existing list")
    if missing:
        request = shl.SList()
        request.vsSize, request.fsSize, request.gen = source.vsSize, source.fsSize, source.gen
        for key in sorted(missing):
            request.add_fs(expected[key])
        shl.write(request, str(a.request), noprograms=True)
        if len(shl.read(a.request).fs) != len(missing):
            raise ValueError("request readback failed")
    return 0

if __name__ == '__main__':
    sys.exit(main())
