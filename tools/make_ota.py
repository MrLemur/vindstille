#!/usr/bin/env python3
"""Wrap a built application .hex into an unsigned GBL and a Zigbee OTA file.

usage: make_ota.py app.hex out_basename --version N [--image-type 1] [--manufacturer 0x1002]
Writes <out>.gbl and <out>.ota. The bootloader must be built without signature
enforcement (BOOTLOADER_ENFORCE_SIGNED_UPGRADE 0).
"""
import argparse, struct, zlib

def read_hex(path):
    base, mem = 0, {}
    for line in open(path):
        line = line.strip()
        if not line.startswith(':'):
            continue
        n = int(line[1:3], 16); addr = int(line[3:7], 16); t = int(line[7:9], 16)
        data = bytes.fromhex(line[9:9 + 2 * n])
        if t == 0:
            for i, b in enumerate(data):
                mem[base + addr + i] = b
        elif t == 4:
            base = int.from_bytes(data, 'big') << 16
        elif t == 2:
            base = int.from_bytes(data, 'big') << 4
    lo, hi = min(mem), max(mem) + 1
    return lo, bytes(mem.get(a, 0xFF) for a in range(lo, hi))

def tag(tag_id, payload):
    return struct.pack('<II', tag_id, len(payload)) + payload

APP_PROPERTIES_MAGIC = bytes.fromhex('13b779fac925ddb7adf3cfe0f1b614b8')

def application_data(addr, image):
    """ApplicationData_t (type, version, capabilities, productId[16]) from the image's
    sl_app_properties, which vector table entry 13 points to."""
    ptr = struct.unpack_from('<I', image, 13 * 4)[0] - addr
    if not 0 <= ptr <= len(image) - 56 or image[ptr:ptr + 16] != APP_PROPERTIES_MAGIC:
        raise SystemExit('application properties not found via the vector table')
    return image[ptr + 28:ptr + 56]

def build_gbl(addr, image, app_data):
    if addr % 8192:
        raise SystemExit('image start must be page aligned')
    out = tag(0x03A617EB, struct.pack('<II', 0x03000000, 0))          # header v3, type none
    # The application tag is what marks the GBL as holding an application. Without it
    # the bootloader verifies the slot, finds no application and boots the old app.
    out += tag(0xF40A0AF4, app_data)                                  # application info
    out += tag(0xFD0303FD, struct.pack('<I', addr) + image)           # erase + program
    out += struct.pack('<II', 0xFC0404FC, 4)                          # end tag header
    out += struct.pack('<I', zlib.crc32(out) & 0xFFFFFFFF)
    assert zlib.crc32(out) & 0xFFFFFFFF == 0x2144DF1C                 # bootloader residue check
    return out

def build_ota(gbl, manufacturer, image_type, version):
    sub = struct.pack('<HI', 0x0000, len(gbl)) + gbl
    header_len = 56
    total = header_len + len(sub)
    hdr = struct.pack('<IHHHHHIH32sI', 0x0BEEF11E, 0x0100, header_len, 0x0000,
                      manufacturer, image_type, version, 0x0002,
                      b'Vindstille'.ljust(32, b'\0'), total)
    assert len(hdr) == header_len
    return hdr + sub

ap = argparse.ArgumentParser()
ap.add_argument('hex'); ap.add_argument('out')
ap.add_argument('--version', type=int, required=True)
ap.add_argument('--image-type', type=lambda x: int(x, 0), default=1)
ap.add_argument('--manufacturer', type=lambda x: int(x, 0), default=0x1002)
a = ap.parse_args()
if not 1 <= a.version <= 65535:
    ap.error('--version must be between 1 and 65535')
addr, image = read_hex(a.hex)
app_data = application_data(addr, image)
embedded_version = struct.unpack_from('<I', app_data, 4)[0]
if embedded_version != a.version:
    ap.error(f'embedded application version is {embedded_version}, requested {a.version}. '
             f'Rebuild the firmware with FW_VERSION={a.version} before packaging it.')
gbl = build_gbl(addr, image, app_data)
open(a.out + '.gbl', 'wb').write(gbl)
open(a.out + '.ota', 'wb').write(build_ota(gbl, a.manufacturer, a.image_type, a.version))
print(f'app 0x{addr:x}..0x{addr+len(image):x} ({len(image)} B), gbl {len(gbl)} B')
