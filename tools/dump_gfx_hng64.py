"""Dump a Hyper Neo Geo 64 game's 2D tiles, sprites and 3D textures to PNG contact sheets.

Usage:
  dump_gfx_hng64.py [--game sams64_2] [--roms C:\\dev\\hng64] [--out work/wr_gfx]
                    [--what sprite8,scroll16x8,textures] [--pal pal_NNNNN.bin --bank N]
                    [--start T --count N] [--cols C --rows R]

Decodes the ROMs the way recomp/runtime/video.cpp and video3d.cpp do (MAME's ROM_LOAD16_BYTE /
ROM_LOAD32_BYTE interleave, hng64_reorder for the tilemap characters, MAME's gfx layouts). Python
standard library only. The ROMs are read from the MAME zip (<roms>/<game>.zip) or a folder <roms>/<game>/.

What can be dumped (--what, comma-separated):
  sprite8      sprite characters, 16x16, 8 bits per pixel (what the games draw: gfx region 5)
  sprite4      the same ROM as 16x16, 4 bits per pixel (gfx region 4, sprite register bit 23)
  scroll8x4 scroll8x8 scroll16x4 scroll16x8   tilemap characters, size x bits per pixel
  textures     the 3D texture ROM: 16 pages of 1024x1024, 8 bits per texel
  textures4    the same pages read as 4 bits per texel (1024 wide, 1024 rows of 512 bytes each half)

Colour: the ROMs hold palette indexes only. Without --pal a grey ramp is used (index 0 transparent).
--pal takes a palette RAM dump (SAMS_PALDUMP: 4096 big-endian words 00RRGGBB); --bank picks the
256-colour bank (8 bpp) or 16-colour bank (4 bpp). Sprites use bank = palette & 15 at 8 bpp.

Sheets are named <kind>_<first character, hex>.png; character numbers are the ones the hardware uses
(sprite8: the sprite list's tile number >> 1). Pages that are all zero are skipped.
Pictures of the game are game content: write them under work/, which is git-ignored.
"""
import os, struct, sys, zipfile, zlib

# ---- PNG (indexed colour) -------------------------------------------------------------------------
def write_png_indexed(path, w, h, pix, plte, trns=None):
    """pix: bytes of w*h palette indexes; plte: list of (r,g,b); trns: list of alphas or None."""
    raw = bytearray()
    for y in range(h):
        raw += b'\0'
        raw += pix[y * w:(y + 1) * w]
    def chunk(k, b):
        return struct.pack('>I', len(b)) + k + b + struct.pack('>I', zlib.crc32(k + b) & 0xFFFFFFFF)
    data = b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 3, 0, 0, 0))
    data += chunk(b'PLTE', b''.join(bytes(c) for c in plte))
    if trns is not None:
        data += chunk(b'tRNS', bytes(trns))
    data += chunk(b'IDAT', zlib.compress(bytes(raw), 6)) + chunk(b'IEND', b'')
    with open(path, 'wb') as f:
        f.write(data)

# ---- ROM loading (the GameInfo tables in recomp/runtime/games/*.cpp) ------------------------------
GAMES = {
    'sams64_2': {
        'scrtile_size': 0x4000000,
        'scrtile': [('005sc01a.97', 0x0000000), ('005sc02a.99', 0x0000001), ('005sc05a.98', 0x1000000),
                    ('005sc06a.100', 0x1000001), ('005sc03a.101', 0x2000000), ('005sc04a.103', 0x2000001),
                    ('005sc07a.102', 0x3000000), ('005sc08a.104', 0x3000001)],
        'sprtile_size': 0x4000000,
        'sprtile': [('005sp01a.105', 0x0000000), ('005sp02a.109', 0x0000001), ('005sp03a.113', 0x0000002),
                    ('005sp04a.117', 0x0000003), ('005sp05a.106', 0x2000000), ('005sp06a.110', 0x2000001),
                    ('005sp07a.114', 0x2000002), ('005sp08a.118', 0x2000003)],
        'textures': [('005tx01a.1', 0x0000000), ('005tx02a.2', 0x0400000), ('005tx03a.3', 0x0800000),
                     ('005tx04a.4', 0x0c00000)],
    },
    'sams64': {
        'scrtile_size': 0x2000000,
        'scrtile': [('002-sc01a.41', 0x0000000), ('002-sc02a.42', 0x0000001), ('002-sc05a.45', 0x0800000),
                    ('002-sc06a.46', 0x0800001), ('002-sc03a.43', 0x1000000), ('002-sc04a.44', 0x1000001),
                    ('002-sc07a.47', 0x1800000), ('002-sc08a.48', 0x1800001)],
        'sprtile_size': 0x2000000,
        'sprtile': [('002-sp01a.53', 0x0000000), ('002-sp02a.54', 0x0000001), ('002-sp03a.55', 0x0000002),
                    ('002-sp04a.56', 0x0000003), ('002-sp05a.57', 0x1000000), ('002-sp06a.58', 0x1000001),
                    ('002-sp07a.59', 0x1000002), ('002-sp08a.60', 0x1000003)],
        'textures': [('002-tx01a.13', 0x0000000), ('002-tx02a.14', 0x0400000), ('002-tx03a.15', 0x0800000),
                     ('002-tx04a.16', 0x0c00000)],
    },
}

class Roms:
    def __init__(self, root, game):
        self.zip = None
        z = os.path.join(root, game + '.zip')
        self.dir = os.path.join(root, game)
        if os.path.exists(z):
            self.zip = zipfile.ZipFile(z)
    def read(self, name):
        if self.zip is not None:
            return self.zip.read(name)
        with open(os.path.join(self.dir, name), 'rb') as f:
            return f.read()

def load_interleaved(roms, files, size, stride):
    region = bytearray(size)
    for name, off in files:
        d = roms.read(name)
        region[off:off + len(d) * stride:stride] = d
    return region

def hng64_reorder(r):
    """MAME hng64_reorder: two 4bpp tiles share each 8bpp tile; put them next to each other."""
    tilesize, half = 32, len(r) // 2
    out = bytearray(len(r))
    for i in range(0, half, tilesize):
        out[i * 2 + tilesize:i * 2 + 2 * tilesize] = r[i:i + tilesize]
        out[i * 2:i * 2 + tilesize] = r[i + half:i + half + tilesize]
    return out

def permute(data, perm):
    """Reorder the bytes of every len(perm)-byte group: out[g*n + p] = data[g*n + perm[p]]."""
    n = len(perm)
    out = bytearray(len(data))
    for p, k in enumerate(perm):
        out[p::n] = data[k::n]
    return out

# ---- layouts --------------------------------------------------------------------------------------
# MAME's layouts read pixel x of a row from a bit offset; within each 4-byte (tilemaps) or 8-byte
# (sprites) group the pixels come from the bytes in this order (MSB-first bit numbering):
P4 = [3, 1, 2, 0]                    # tilemap xoffs 24, 8, 16, 0  (4bpp: 24/28, 8/12, ...)
P8 = [7, 3, 6, 2, 5, 1, 4, 0]        # sprite xoffs 56, 24, 48, 16, 40, 8, 32, 0
# Each layout: (bytes per character, width, height, bits per pixel, group size, row(y) -> byte
# offsets of the row's (already permuted) groups, in pixel order).
LAYOUTS = {
    'scroll8x4':  (32, 8, 8, 4, 4, lambda y: [y * 4]),
    'scroll8x8':  (64, 8, 8, 8, 4, lambda y: [y * 4, 32 + y * 4]),
    'sprite4':    (128, 16, 16, 4, 8, lambda y: [y * 8]),
    'sprite8':    (256, 16, 16, 8, 8, lambda y: [y * 8, 128 + y * 8]),
}
def _row16(y): return y * 4 if y < 8 else 64 + (y - 8) * 4
LAYOUTS['scroll16x4'] = (128, 16, 16, 4, 4, lambda y: [_row16(y), _row16(y) + 32])
LAYOUTS['scroll16x8'] = (256, 16, 16, 8, 4, lambda y: [_row16(y) + o for o in (0, 32, 128, 160)])

HI = bytes((b >> 4) for b in range(256))
LO = bytes((b & 15) for b in range(256))

def expand4(packed):
    """4bpp packed bytes to one index per byte, high nibble first (MAME's MSB-first order)."""
    out = bytearray(len(packed) * 2)
    out[0::2] = packed.translate(HI)
    out[1::2] = packed.translate(LO)
    return out

def palette(args, bpp):
    if args.get('pal'):
        d = open(args['pal'], 'rb').read()
        words = struct.unpack('>4096I', d[:16384])
        n = 256 if bpp == 8 else 16
        base = int(args.get('bank', 0)) * n
        plte = [((w >> 16) & 255, (w >> 8) & 255, w & 255) for w in words[base:base + n]]
    elif bpp == 8:
        plte = [(i, i, i) for i in range(256)]
    else:
        plte = [(i * 17, i * 17, i * 17) for i in range(16)]
    trns = [0] + [255] * (len(plte) - 1)
    return plte, trns

def dump_chars(region, kind, args, out):
    tb, w, h, bpp, gs, rowf = LAYOUTS[kind]
    data = permute(region, P4 if gs == 4 else P8)
    cols, rows = int(args.get('cols', 16)), int(args.get('rows', 256))
    per_page = cols * rows
    total = len(data) // tb
    start = int(args.get('start', '0'), 0)
    count = int(args.get('count', str(total)), 0)
    end = min(total, start + count)
    plte, trns = palette(args, bpp)
    rowoffs = [rowf(y) for y in range(h)]
    gbytes = gs if bpp == 8 else gs   # group bytes; 4bpp groups give 2*gs pixels
    pages = 0
    for first in range(start, end, per_page):
        last = min(end, first + per_page)
        chunk = data[first * tb:last * tb]
        if not any(chunk):
            continue
        lines = []
        n = last - first
        nrows = (n + cols - 1) // cols
        blank = bytes(len(rowoffs[0]) * gbytes)
        for r in range(nrows):
            for y in range(h):
                parts = []
                for c in range(cols):
                    t = r * cols + c
                    if t >= n:
                        parts.append(blank)
                        continue
                    base = t * tb
                    for o in rowoffs[y]:
                        parts.append(chunk[base + o:base + o + gbytes])
                lines.append(b''.join(parts))
        pix = b''.join(lines)
        if bpp == 4:
            pix = expand4(pix)
        name = os.path.join(out, '%s_%06X.png' % (kind, first))
        write_png_indexed(name, cols * w, nrows * h, pix, plte, trns)
        pages += 1
    print('%s: %d characters, %d sheets (%d x %d characters each)' % (kind, end - start, pages, cols, rows))

def dump_textures(tex, args, out, four=False):
    plte, trns = palette(args, 4 if four else 8)
    for page in range(16):
        d = tex[page * 0x100000:(page + 1) * 0x100000]
        if not any(d):
            continue
        if four:
            # video3d.cpp: texel (s, t) = byte s*512 + t/2, low nibble for even t. One page holds two
            # such 1024x1024 pictures (s 0-1023 uses the first 512 KB); show both, one above the other.
            pix = bytearray(len(d) * 2)
            pix[0::2] = d.translate(LO)
            pix[1::2] = d.translate(HI)
            write_png_indexed(os.path.join(out, 'texture4_%X.png' % page), 1024, 2048, bytes(pix), plte, trns)
        else:
            write_png_indexed(os.path.join(out, 'texture_%X.png' % page), 1024, 1024, d, plte, trns)
    print('textures%s: done' % ('4' if four else ''))

def main(argv):
    args = {'game': 'sams64_2', 'roms': r'C:\dev\hng64', 'out': os.path.join('work', 'wr_gfx'),
            'what': 'sprite8,scroll16x8,scroll8x4,textures'}
    i = 0
    while i < len(argv):
        a = argv[i]
        if not a.startswith('--') or i + 1 >= len(argv):
            raise SystemExit(__doc__)
        args[a[2:]] = argv[i + 1]
        i += 2
    g = GAMES[args['game']]
    roms = Roms(args['roms'], args['game'])
    out = args['out']
    os.makedirs(out, exist_ok=True)
    what = args['what'].split(',')
    if any(w.startswith('sprite') for w in what):
        spr = load_interleaved(roms, g['sprtile'], g['sprtile_size'], 4)
        for w in what:
            if w.startswith('sprite'):
                dump_chars(spr, w, args, out)
        del spr
    if any(w.startswith('scroll') for w in what):
        scr = hng64_reorder(load_interleaved(roms, g['scrtile'], g['scrtile_size'], 2))
        for w in what:
            if w.startswith('scroll'):
                dump_chars(scr, w, args, out)
        del scr
    if 'textures' in what or 'textures4' in what:
        tex = bytearray(0x1000000)
        for name, off in g['textures']:
            d = roms.read(name)
            tex[off:off + len(d)] = d
        if 'textures' in what:
            dump_textures(tex, args, out)
        if 'textures4' in what:
            dump_textures(tex, args, out, True)

if __name__ == '__main__':
    main(sys.argv[1:])
