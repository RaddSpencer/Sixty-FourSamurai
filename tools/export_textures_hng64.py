"""Write a Hyper Neo Geo 64 game's 3D textures in the game's colours, from SAMS_TEXLOG captures.

Usage: export_textures_hng64.py --game sams64 --roms recomp/roms --out DIR  TEXLOGDIR [TEXLOGDIR ...]

A run with SAMS_TEXLOG=dir (video3d.cpp) writes texlog_<page>_<palette offset>_<bpp>.bin: which texels the
renderer read for that page / palette / bit depth (1024x1024 bitmap, row = s) and the 256 palette words used.
Coverage from all the given folders is merged; each combination becomes tex_<page>_pal<offset>_<bpp>.png,
cropped to the texels drawn (everything else and colour 0 transparent). index.txt lists sizes and sources.
Pictures of the game are game content: write them under work/, which is git-ignored.
"""
import glob, os, struct, sys, zlib
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import dump_gfx_hng64 as G

def wpng_rgba(path, w, h, px):
    raw = b''.join(b'\0' + bytes(px[y * w * 4:(y + 1) * w * 4]) for y in range(h))
    def ch(k, b): return struct.pack('>I', len(b)) + k + b + struct.pack('>I', zlib.crc32(k + b) & 0xFFFFFFFF)
    with open(path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + ch(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 6, 0, 0, 0)) +
                ch(b'IDAT', zlib.compress(raw, 6)) + ch(b'IEND', b''))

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
    combos = {}
    for d in dirs:
        for p in sorted(glob.glob(os.path.join(d, 'texlog_*.bin'))):
            _, page, pal, bpp = os.path.basename(p)[:-4].split('_')
            key = (int(page, 16), int(pal, 16), int(bpp))
            b = open(p, 'rb').read()
            bits, palw = b[:0x20000], struct.unpack('>256I', b[0x20000:0x20400])
            if key in combos:
                old = combos[key]
                combos[key] = (bytes(x | y for x, y in zip(old[0], bits)), old[1], old[2] + [d])
            else:
                combos[key] = (bits, palw, [d])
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
    lines = []
    for (page, pal, bpp), (bits, palw, srcs) in sorted(combos.items()):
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
        lut = [bytes(((w >> 16) & 255, (w >> 8) & 255, w & 255, 255)) for w in palw]
        px = bytearray(W * H * 4)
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
                if e:
                    o = ((r - r0) * W + (c - c0)) * 4
                    px[o:o + 4] = lut[e]
        name = 'tex_%X_pal%03X_%d.png' % (page, pal, bpp)
        wpng_rgba(os.path.join(a['out'], name), W, H, px)
        lines.append('%s\tpage %X rows %d-%d cols %d-%d\t%d bpp\tpalette offset %03X\tfrom %s' %
                     (name, page, r0, r1, c0, c1, bpp, pal, ' '.join(sorted(set(os.path.basename(os.path.dirname(s.rstrip('/\\'))) or s for s in srcs)))))
    open(os.path.join(a['out'], 'index.txt'), 'w').write('\n'.join(lines) + '\n')
    print(len(lines), 'textures')

if __name__ == '__main__':
    main(sys.argv[1:])
