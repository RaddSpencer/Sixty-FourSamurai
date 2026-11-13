"""Put PNG and BMP images side by side in rows, scaled down, as one PNG (no extra libraries).

Usage: contact_png.py out.png [--scale 0.5] [--cols N] [--label] img1 [img2 ...]
  PNG: 8-bit RGB / RGBA, not interlaced (what MAME's snapshots are). BMP: 24/32-bit.
  --label writes nothing on the image; it only prints which file went where.
Pictures of the game are game content: write them under work/, which is git-ignored.
"""
import struct, sys, zlib

def read_png(path):
    d = open(path, 'rb').read()
    if d[:8] != b'\x89PNG\r\n\x1a\n':
        raise SystemExit(path + ': not a PNG')
    pos, idat, w = 8, b'', 0
    while pos < len(d):
        n, kind = struct.unpack('>I4s', d[pos:pos + 8])
        body = d[pos + 8:pos + 8 + n]
        if kind == b'IHDR':
            w, h, depth, ctype, _c, _f, inter = struct.unpack('>IIBBBBB', body)
            if depth != 8 or ctype not in (2, 6) or inter:
                raise SystemExit('%s: unsupported PNG (depth %d, colour type %d, interlace %d)' % (path, depth, ctype, inter))
            bpp = 3 if ctype == 2 else 4
        elif kind == b'IDAT':
            idat += body
        pos += 12 + n
    raw = zlib.decompress(idat)
    stride = w * bpp
    rows, prev, i = [], bytearray(stride), 0
    for _ in range(h):
        f = raw[i]; line = bytearray(raw[i + 1:i + 1 + stride]); i += 1 + stride
        for x in range(stride):
            a = line[x - bpp] if x >= bpp else 0
            b = prev[x]
            c = prev[x - bpp] if x >= bpp else 0
            if f == 1: line[x] = (line[x] + a) & 255
            elif f == 2: line[x] = (line[x] + b) & 255
            elif f == 3: line[x] = (line[x] + ((a + b) >> 1)) & 255
            elif f == 4:
                p = a + b - c; pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[x] = (line[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        rows.append(line); prev = line
    return w, h, lambda x, y: tuple(rows[y][x * bpp:x * bpp + 3])

def read_bmp(path):
    d = open(path, 'rb').read()
    off = struct.unpack('<I', d[10:14])[0]
    w, h = struct.unpack('<ii', d[18:26])
    bpp = struct.unpack('<H', d[28:30])[0] // 8
    flip = h > 0; h = abs(h)
    row = (w * bpp + 3) & ~3
    px = d[off:]
    def get(x, y):
        i = (h - 1 - y if flip else y) * row + x * bpp
        return px[i + 2], px[i + 1], px[i]
    return w, h, get

def write_png(path, w, h, rgb):
    raw = b''.join(b'\0' + bytes(rgb[y * w * 3:(y + 1) * w * 3]) for y in range(h))
    def chunk(k, b): return struct.pack('>I', len(b)) + k + b + struct.pack('>I', zlib.crc32(k + b) & 0xFFFFFFFF)
    open(path, 'wb').write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0))
                           + chunk(b'IDAT', zlib.compress(raw, 6)) + chunk(b'IEND', b''))

args = sys.argv[1:]
out = args.pop(0)
scale, cols, files = 0.5, 6, []
while args:
    a = args.pop(0)
    if a == '--scale': scale = float(args.pop(0))
    elif a == '--cols': cols = int(args.pop(0))
    elif a == '--label': pass
    else: files.append(a)
imgs = [(read_png if f.lower().endswith('.png') else read_bmp)(f) for f in files]
cw = max(int(w * scale) for w, _, _ in imgs); ch = max(int(h * scale) for _, h, _ in imgs)
gap = 4
ncols = min(cols, len(imgs)); nrows = (len(imgs) + ncols - 1) // ncols
W, H = ncols * cw + (ncols - 1) * gap, nrows * ch + (nrows - 1) * gap
rgb = bytearray([40]) * (W * H * 3)
for k, (w, h, get) in enumerate(imgs):
    ox, oy = (k % ncols) * (cw + gap), (k // ncols) * (ch + gap)
    ow, oh = int(w * scale), int(h * scale)
    for y in range(oh):
        sy = min(h - 1, int(y / scale))
        for x in range(ow):
            r, g, b = get(min(w - 1, int(x / scale)), sy)
            i = ((oy + y) * W + ox + x) * 3
            rgb[i:i + 3] = bytes((r, g, b))
    print('%d: row %d col %d  %s (%dx%d)' % (k, k // ncols, k % ncols, files[k], w, h))
write_png(out, W, H, rgb)
print('%s: %dx%d' % (out, W, H))
