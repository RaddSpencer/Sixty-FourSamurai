"""Turn a SAMS_GFXEXPORT capture folder into PNGs (Python standard library only).

Usage: gfx_capture_png.py DIR [--keep-bmp] [--sheet OUT.png] [--min-size N]
  Converts DIR's 32-bit BMPs (spr_*.bmp sprite pictures, layer_*.bmp sprite layers) to RGBA PNGs
  (alpha 0 where the game drew nothing) and deletes the BMPs unless --keep-bmp.
  --sheet writes a contact sheet of the sprite pictures at least --min-size pixels wide or tall
  (default 48), largest first, on a grey checkerboard, plus OUT.txt naming each cell.
The pictures are game content: keep them under work/ (git-ignored).
"""
import os, struct, sys, zlib

def read_bmp32(path):
    d = open(path, 'rb').read()
    off = struct.unpack('<I', d[10:14])[0]
    w, h = struct.unpack('<ii', d[18:26])
    bpp = struct.unpack('<H', d[28:30])[0]
    if bpp != 32:
        raise ValueError('%s: %d bpp' % (path, bpp))
    flip = h > 0
    h = abs(h)
    px = d[off:off + w * h * 4]
    rows = [px[y * w * 4:(y + 1) * w * 4] for y in range(h)]
    if flip:
        rows.reverse()
    out = bytearray()
    for r in rows:   # BGRA -> RGBA
        r = bytearray(r)
        b = r[0::4]; r[0::4] = r[2::4]; r[2::4] = b
        out += r
    return w, h, out

def write_png_rgba(path, w, h, rgba):
    raw = b''.join(b'\0' + bytes(rgba[y * w * 4:(y + 1) * w * 4]) for y in range(h))
    def chunk(k, b): return struct.pack('>I', len(b)) + k + b + struct.pack('>I', zlib.crc32(k + b) & 0xFFFFFFFF)
    with open(path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 6, 0, 0, 0))
                + chunk(b'IDAT', zlib.compress(raw, 6)) + chunk(b'IEND', b''))

def read_png_rgba(path):
    d = open(path, 'rb').read()
    pos, idat = 8, b''
    while pos < len(d):
        n, kind = struct.unpack('>I4s', d[pos:pos + 8])
        if kind == b'IHDR':
            w, h = struct.unpack('>II', d[pos + 8:pos + 16])
        elif kind == b'IDAT':
            idat += d[pos + 8:pos + 8 + n]
        pos += 12 + n
    raw = zlib.decompress(idat)   # written by write_png_rgba: filter 0 on every line
    return w, h, b''.join(raw[y * (w * 4 + 1) + 1:(y + 1) * (w * 4 + 1)] for y in range(h))

def main(argv):
    if not argv:
        raise SystemExit(__doc__)
    d = argv[0]
    keep = '--keep-bmp' in argv
    sheet = argv[argv.index('--sheet') + 1] if '--sheet' in argv else None
    min_size = int(argv[argv.index('--min-size') + 1]) if '--min-size' in argv else 48
    n = 0
    for name in sorted(os.listdir(d)):
        if not name.endswith('.bmp'):
            continue
        p = os.path.join(d, name)
        w, h, rgba = read_bmp32(p)
        write_png_rgba(p[:-4] + '.png', w, h, rgba)
        if not keep:
            os.remove(p)
        n += 1
    print('%s: %d BMPs converted' % (d, n))
    if sheet:
        pics = []
        for name in sorted(os.listdir(d)):
            if name.startswith('spr_') and name.endswith('.png'):
                w, h, rgba = read_png_rgba(os.path.join(d, name))
                if w >= min_size or h >= min_size:
                    pics.append((w * h, name, w, h, rgba))
        pics.sort(key=lambda p: (-p[0], p[1]))
        W, gap = 2048, 4
        x = y = rowh = 0
        place = []
        for _, name, w, h, rgba in pics:
            if x + w > W:
                x, y, rowh = 0, y + rowh + gap, 0
            place.append((x, y, name, w, h, rgba))
            x += w + gap
            rowh = max(rowh, h)
        H = y + rowh
        img = bytearray(W * H * 4)
        for yy in range(H):
            for xx in range(0, W, 8):
                c = 0x60 if ((xx >> 3) + (yy >> 3)) & 1 else 0x50
                img[(yy * W + xx) * 4:(yy * W + xx + 8) * 4] = bytes([c, c, c, 255]) * 8
        for px, py, name, w, h, rgba in place:
            for r in range(h):
                src = rgba[r * w * 4:(r + 1) * w * 4]
                dst = (py + r) * W * 4 + px * 4
                line = bytearray(img[dst:dst + w * 4])
                for i in range(3, w * 4, 4):
                    if src[i]:
                        line[i - 3:i + 1] = src[i - 3:i + 1]
                img[dst:dst + w * 4] = line
        write_png_rgba(sheet, W, H, img)
        with open(os.path.splitext(sheet)[0] + '.txt', 'w') as f:
            for px, py, name, w, h, _ in place:
                f.write('%d %d %s\n' % (px, py, name))
        print('%s: %d pictures, %dx%d' % (sheet, len(place), W, H))

if __name__ == '__main__':
    main(sys.argv[1:])
