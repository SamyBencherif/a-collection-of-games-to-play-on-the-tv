#!/usr/bin/env python3
"""Builds the Pi's game pack from the itch.io web export (original.pck), unchanged except that:
 - the floor texture is stored uncompressed, because the web build has it only as S3TC (DXT1),
   which ARM graphics chips may not read;
 - gamepad.gd is added (listed as an autoload in override.cfg);
 - the Jolt physics add-on is left out: it has no ARM64 Linux build, and the web version runs without it too.
Usage: python3 repack.py original.pck extra.gd... out.pck"""
import hashlib, os, struct, sys

def read_pck(path):
    d = open(path, 'rb').read()
    assert d[:4] == b'GDPC' and struct.unpack('<I', d[4:8])[0] == 2, 'not a Godot 4 pack'
    base, = struct.unpack('<Q', d[24:32])
    off, files = 32 + 64, {}
    n, = struct.unpack('<I', d[off:off + 4]); off += 4
    for _ in range(n):
        l, = struct.unpack('<I', d[off:off + 4]); off += 4
        name = d[off:off + l].rstrip(b'\0').decode(); off += l
        o, s = struct.unpack('<QQ', d[off:off + 16]); off += 16 + 16 + 4
        files[name] = d[base + o:base + o + s]
    return d[8:20], files

def write_pck(path, version, files):
    index = b''
    for name in files:
        b = name.encode(); b += b'\0' * (4 - len(b) % 4)
        index += struct.pack('<I', len(b)) + b + b'\0' * 36      # offset, size and md5 filled in below
    base = 32 + 64 + 4 + len(index)
    base += -base % 32
    head, body, pos, entries = b'', b'', 0, []
    for name, data in files.items():
        b = name.encode(); b += b'\0' * (4 - len(b) % 4)
        entries.append(struct.pack('<I', len(b)) + b + struct.pack('<QQ', pos, len(data)) +
                       hashlib.md5(data).digest() + struct.pack('<I', 0))
        pad = -len(data) % 32
        body += data + b'\0' * pad; pos += len(data) + pad
    head = b'GDPC' + struct.pack('<I', 2) + version + struct.pack('<IQ', 0, base) + b'\0' * 64
    head += struct.pack('<I', len(files)) + b''.join(entries)
    open(path, 'wb').write(head + b'\0' * (base - len(head)) + body)

def dxt1_to_rgb(data, w, h):
    px = bytearray(w * h * 3)
    def c565(c): return ((c >> 11 & 31) * 255 // 31, (c >> 5 & 63) * 255 // 63, (c & 31) * 255 // 31)
    i = 0
    for by in range(0, h, 4):
        for bx in range(0, w, 4):
            a, b, bits = struct.unpack('<HHI', data[i:i + 8]); i += 8
            ca, cb = c565(a), c565(b)
            if a > b: pal = [ca, cb, tuple((2 * x + y) // 3 for x, y in zip(ca, cb)), tuple((x + 2 * y) // 3 for x, y in zip(ca, cb))]
            else: pal = [ca, cb, tuple((x + y) // 2 for x, y in zip(ca, cb)), (0, 0, 0)]
            for k in range(16):
                x, y = bx + k % 4, by + k // 4
                px[(y * w + x) * 3:(y * w + x) * 3 + 3] = bytes(pal[bits >> (2 * k) & 3])
    return px

def halve(px, w, h):
    nw, nh = max(1, w // 2), max(1, h // 2)
    out = bytearray(nw * nh * 3)
    for y in range(nh):
        for x in range(nw):
            for c in range(3):
                s = [px[((min(2 * y + dy, h - 1)) * w + min(2 * x + dx, w - 1)) * 3 + c] for dy in (0, 1) for dx in (0, 1)]
                out[(y * nw + x) * 3 + c] = (sum(s) + 2) // 4
    return out, nw, nh

def uncompress_ctex(ctex):
    """A DXT1 .ctex (Godot 4 CompressedTexture2D) to the same texture as plain RGB8 with mipmaps."""
    assert ctex[:4] == b'GST2'
    w, h, mips, fmt = struct.unpack('<HHII', ctex[0x28:0x34])
    assert fmt == 17, f'expected DXT1, got image format {fmt}'
    px = dxt1_to_rgb(ctex[0x34:], w, h)
    levels, cw, ch = [px], w, h
    for _ in range(mips):
        px, cw, ch = halve(px, cw, ch); levels.append(px)
    return ctex[:0x30] + struct.pack('<I', 4) + b''.join(levels)      # 4 = Image.FORMAT_RGB8

src, extras, out = sys.argv[1], sys.argv[2:-1], sys.argv[-1]
version, files = read_pck(src)
for k in [k for k in files if 'godot-jolt' in k or k.endswith('extension_list.cfg')]:
    del files[k]
for k in [k for k in files if k.endswith('.import')]:
    text = files[k].decode()
    if '"vram_texture": true' not in text: continue
    old = next(l for l in text.splitlines() if l.startswith('path.s3tc=')).split('"')[1]
    new = old.replace('.s3tc.ctex', '.rgb.ctex')
    files[new] = uncompress_ctex(files.pop(old))
    text = text.replace(f'path.s3tc="{old}"', f'path="{new}"').replace('["s3tc_bptc"]', '[]')
    files[k] = text.replace('"vram_texture": true', '"vram_texture": false').encode()
for e in extras:
    files['res://' + os.path.basename(e)] = open(e, 'rb').read()
write_pck(out, version, files)
print(f'Wrote {out}: {len(files)} files')
