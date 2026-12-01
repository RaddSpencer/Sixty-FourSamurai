"""Write a Hyper Neo Geo 64 game's 3D textures in the game's colours, from SAMS_TEXLOG captures.

Usage: export_textures_hng64.py --game sams64 --roms recomp/roms --out DIR  TEXLOGDIR [TEXLOGDIR ...]

A run with SAMS_TEXLOG=dir (video3d.cpp) writes texlog_<page>_<palette offset>_<bpp>.bin: which texels the
renderer read for that page / palette / bit depth (1024x1024 bitmap, row = s) and the 256 palette words used.
Each combination becomes tex_<page>_pal<offset>_<bpp>.png: an indexed PNG, 8-bit with the 256 colours of the game's
palette (or 4-bit with its 16), the texels' own colour indices, cropped to the texels drawn; index 0 is transparent,
as in the game, and texels not drawn are 0 too. Palettes captured all black (a fade, or not loaded yet) are left out.
Runs that captured different palettes for the same page and offset (characters share palette offsets) give one file
per palette (_a, _b ...), each with the texels those runs drew. index.txt lists sizes, sources and notes.
Each PNG has a .pal beside it: the same palette as JASC-PAL text (Paint Shop Pro).
Pictures of the game are game content: write them under work/, which is git-ignored.
"""
import glob, os, struct, sys, zlib
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import dump_gfx_hng64 as G

def wpng_indexed(path, w, h, idx, depth, plte):
    """idx: a palette index per pixel, row by row; depth 8 or 4; plte: (r, g, b) entries. Index 0 transparent."""
    rows = []
    for y in range(h):
        r = idx[y * w:(y + 1) * w]
        if depth == 8:
            rows.append(b'\0' + bytes(r))
        else:
            if len(r) & 1: r = r + [0]
            rows.append(b'\0' + bytes((r[i] << 4) | r[i + 1] for i in range(0, len(r), 2)))
    raw = b''.join(rows)
    def ch(k, b): return struct.pack('>I', len(b)) + k + b + struct.pack('>I', zlib.crc32(k + b) & 0xFFFFFFFF)
    with open(path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + ch(b'IHDR', struct.pack('>IIBBBBB', w, h, depth, 3, 0, 0, 0)) +
                ch(b'PLTE', b''.join(bytes(c) for c in plte)) + ch(b'tRNS', b'\0') +
                ch(b'IDAT', zlib.compress(raw, 6)) + ch(b'IEND', b''))

def wpal_jasc(path, plte):
    """plte: (r, g, b) entries, written as a JASC-PAL text palette (Paint Shop Pro), CRLF line ends."""
    with open(path, 'w', newline='\r\n') as f:
        f.write('JASC-PAL\n0100\n%d\n' % len(plte) + ''.join('%d %d %d\n' % c for c in plte))

def main(argv):
    a = {'game': 'sams64', 'roms': os.path.join('recomp', 'roms'), 'out': os.path.join('work', 'textures')}
    dirs = []
    i = 0
    while i < len(argv):
        if argv[i].startswith('--'): a[argv[i][2:]] = argv[i + 1]; i += 2
        else: dirs.append(argv[i]); i += 1
    g = G.GAMES[a['game']]
    roms = G.Roms(a['roms'], a['game'])
    tex = bytearray(0x1000000)
    for name, off in g['textures']:
        d = roms.read(name); tex[off:off + len(d)] = d
    combos = {}                                   # (page, palette offset, bpp) -> [(coverage, palette, run)]
    for d in dirs:
        for p in sorted(glob.glob(os.path.join(d, 'texlog_*.bin'))):
            _, page, pal, bpp = os.path.basename(p)[:-4].split('_')
            key = (int(page, 16), int(pal, 16), int(bpp))
            b = open(p, 'rb').read()
            combos.setdefault(key, []).append((b[:0x20000], struct.unpack('>256I', b[0x20000:0x20400]), d))
    os.makedirs(a['out'], exist_ok=True)
    R = int(a.get('close', '3'))
    def close(bits):
        # fill holes up to 2R texels wide inside drawn areas: dilate by R, then erode by R
        rows = [int.from_bytes(bits[r * 128:(r + 1) * 128], 'little') for r in range(1024)]
        full = (1 << 1024) - 1
        def dil(rs):
            h = []
            for v in rs:
                o = v
                for k in range(1, R + 1): o |= (v << k) | (v >> k)
                h.append(o & full)
            out = []
            for r in range(1024):
                o = 0
                for k in range(-R, R + 1):
                    if 0 <= r + k < 1024: o |= h[r + k]
                out.append(o)
            return out
        d = dil(rows)
        e = [full ^ v for v in dil([full ^ v for v in d])]
        return b''.join(v.to_bytes(128, 'little') for v in e)
    # per combination, the runs grouped by the palette they captured
    groups = []
    for (page, pal, bpp), runs in sorted(combos.items()):
        n = 16 if bpp == 4 else 256
        by = {}
        for bits, palw, d in runs:
            by.setdefault(tuple(w & 0xFFFFFF for w in palw[:n]), []).append((bits, d))
        good = sorted(((k, v) for k, v in by.items() if any(k[1:])), key=lambda kv: -len(kv[1]))
        black = [x for k, v in by.items() if not any(k[1:]) for x in v]
        # runs that only captured a black palette keep their texels too, as a variant with a grey ramp (the indices
        # are the game's; the colours aren't known)
        grey = tuple((i * 255 // (n - 1)) * 0x010101 for i in range(n))
        variants = [(k, v, '') for k, v in good] + ([(grey, black, '\tpalette captured all black: grey ramp')] if black else [])
        for vi, (pkey, lst, note) in enumerate(variants):
            bits = lst[0][0]
            for b2, _ in lst[1:]: bits = bytes(x | y for x, y in zip(bits, b2))
            suffix = '' if len(variants) == 1 else '_' + chr(ord('a') + vi)
            groups.append((page, pal, bpp, suffix, bits, pkey, [d for _, d in lst], note))
    lines = []
    for page, pal, bpp, suffix, bits, pkey, srcs, note in groups:
        if R: bits = close(bits)
        rows = [r for r in range(1024) if any(bits[r * 128:(r + 1) * 128])]
        if not rows: continue
        # exact column range: scan all covered rows
        c0, c1 = 1024, -1
        for r in rows:
            row = bits[r * 128:(r + 1) * 128]
            for k, byte in enumerate(row):
                if byte:
                    lo = k * 8 + (byte & -byte).bit_length() - 1
                    hi = k * 8 + byte.bit_length() - 1
                    c0 = min(c0, lo); c1 = max(c1, hi)
        r0, r1 = rows[0], rows[-1]
        W, H = c1 - c0 + 1, r1 - r0 + 1
        plte = [((w >> 16) & 255, (w >> 8) & 255, w & 255) for w in pkey]
        idx = [0] * (W * H)
        base = page * 0x100000
        for r in range(r0, r1 + 1):
            row = bits[r * 128:(r + 1) * 128]
            if not any(row): continue
            for c in range(c0, c1 + 1):
                if not (row[c >> 3] >> (c & 7)) & 1: continue
                if bpp == 8: e = tex[base + r * 1024 + c]
                else:
                    v = tex[base + r * 512 + (c >> 1)]
                    e = (v >> 4) & 15 if c & 1 else v & 15
                idx[(r - r0) * W + (c - c0)] = e
        name = 'tex_%X_pal%03X_%d%s.png' % (page, pal, bpp, suffix)
        wpng_indexed(os.path.join(a['out'], name), W, H, idx, 8 if bpp == 8 else 4, plte)
        wpal_jasc(os.path.join(a['out'], name[:-4] + '.pal'), plte)
        lines.append('%s\tpage %X rows %d-%d cols %d-%d\t%d bpp\tpalette offset %03X\tfrom %s%s' %
                     (name, page, r0, r1, c0, c1, bpp, pal,
                      ' '.join(sorted(set(os.path.basename(os.path.dirname(s.rstrip('/\\'))) or s for s in srcs))), note))
    open(os.path.join(a['out'], 'index.txt'), 'w').write('\n'.join(lines) + '\n')
    print(len(lines), 'textures')

if __name__ == '__main__':
    main(sys.argv[1:])
