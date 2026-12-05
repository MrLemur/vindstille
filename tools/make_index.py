#!/usr/bin/env python3
"""Write a Zigbee2MQTT OTA override index for a directory of .ota files.

usage: make_index.py DIR [--keep N]
Scans DIR for *.ota built by make_ota.py, reads each file's own header (manufacturer,
image type, version) and writes DIR/index.json with bare-filename urls and sha512 values.
Lists the newest N versions per manufacturer and image type (default 1).
"""
import argparse, glob, hashlib, json, os, struct

ap = argparse.ArgumentParser()
ap.add_argument('dir')
ap.add_argument('--keep', type=int, default=1)
a = ap.parse_args()

entries = []
for path in sorted(glob.glob(os.path.join(a.dir, '*.ota'))):
    d = open(path, 'rb').read()
    magic, _, _, _, manu, itype, ver = struct.unpack_from('<IHHHHHI', d, 0)
    if magic != 0x0BEEF11E:
        raise SystemExit(f'{path}: not a Zigbee OTA file')
    entries.append({'fileVersion': ver, 'fileSize': len(d), 'manufacturerCode': manu,
                    'imageType': itype, 'sha512': hashlib.sha512(d).hexdigest(),
                    'url': os.path.basename(path)})
entries.sort(key=lambda e: (e['imageType'], e['fileVersion']), reverse=True)
out, seen = [], {}
for e in entries:
    n = seen.get((e['manufacturerCode'], e['imageType']), 0)
    if n < a.keep:
        out.append(e)
    seen[(e['manufacturerCode'], e['imageType'])] = n + 1
json.dump(out, open(os.path.join(a.dir, 'index.json'), 'w'), indent=2)
print(f'wrote {a.dir}/index.json with {len(out)} entr{"y" if len(out) == 1 else "ies"}:')
for e in out:
    print(f"  v{e['fileVersion']}  {e['url']}  {e['fileSize']} B")
