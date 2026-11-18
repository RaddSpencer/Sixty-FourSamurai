"""Render a Hyper Neo Geo 64 game's tilemap layers (backgrounds) whole, in the game's palette, from dumps.

Usage: render_tilemaps_hng64.py --game sams64 --roms recomp/roms --out DIR  DUMPDIR [DUMPDIR ...]

Each DUMPDIR holds SAMS_PALDUMP output: pal_NNNNN.bin (palette RAM) and vram_NNNNN.bin (tilemap RAM 512 KB +
video registers, big-endian). For every frame and every enabled layer (0-3) the whole tile map (not just
the visible window) is drawn with the raw palette RAM (fades not applied: the "default" colours), cropped to
its used tiles and written as layer<tm>_<hash>.png; identical pictures are written once. index.txt lists
which frames / dump folders each picture came from. Decoding follows recomp/runtime/video.cpp
(tilemap_pixel, draw_tilemap): 8x8 or 16x16 characters, 4 or 8 bpp, 128x128 or 256x64 tiles.
Pictures of the game are game content: write them under work/, which is git-ignored.
"""
import glob, hashlib, os, struct, sys, zlib
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import dump_gfx_hng64 as G

def wpng_rgba(path, w, h, px):
    raw = b''.join(b'\0' + bytes(px[y * w * 4:(y + 1) * w * 4]) for y in range(h))
    def ch(k, b): return struct.pack('>I', len(b)) + k + b + struct.pack('>I', zlib.crc32(k + b) & 0xFFFFFFFF)
    with open(path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + ch(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 6, 0, 0, 0)) +
                ch(b'IDAT', zlib.compress(raw, 6)) + ch(b'IEND', b''))

class Chars:
    """Scroll ROM characters: rows of palette indexes per (kind, code)."""
    KINDS = {0: 'scroll8x4', 1: 'scroll8x8', 2: 'scroll16x4', 3: 'scroll16x8'}
    def __init__(self, region):
        self.data = G.permute(region, G.P4)
        self.cache = {}
    def rows(self, gfxn, code):
        key = (gfxn, code)
        r = self.cache.get(key)
        if r is not None: return r
        tb, w, h, bpp, gs, rowf = G.LAYOUTS[self.KINDS[gfxn]]
        n = len(self.data) // tb
        code %= n
        base = code * tb
        out = []
        for y in range(h):
            row = b''.join(self.data[base + o:base + o + gs] for o in rowf(y))
            if bpp == 4: row = bytes(G.expand4(row))
            out.append(row)
        self.cache[key] = out
        return out

def render(vram, pal, chars, tm):
    words = struct.unpack('>%dI' % (len(vram) // 4), vram)
    regs = words[0x20000:]
    tileregs = (regs[0x02 + ((tm >> 1) & 1)] >> (0 if tm & 1 else 16)) & 0xFFFF
    if not (tileregs >> 6) & 1: return None
    big = (tileregs >> 9) & 1
    bpp8 = (tileregs >> 10) & 1
    dims = (regs[0] >> 24) & 3
    if dims == 0: tw, cols, rows = (16, 128, 128) if big else (8, 128, 128)
    else: tw, cols, rows = (16, 256, 64) if big else (8, 128, 128)
    used = []
    for idx in range(cols * rows):
        t = words[idx + (tm << 14)]
        tileno = t
        if (tileno >> 21) & 1 and (regs[1] >> 16) & 1: tileno = (tileno & regs[0x0B]) | regs[0x0C]
        tileno &= 0x1FFFFF
        if not tileno: continue
        palno = (t >> 24) & 0xFF; flip = (t >> 22) & 3
        if tw == 8:
            gfxn, code, color = (1, tileno >> 1, palno >> 4) if bpp8 else (0, tileno, palno)
        else:
            gfxn, code, color = (3, tileno >> 3, palno >> 4) if bpp8 else (2, tileno >> 2, palno)
        gran = 256 if gfxn in (1, 3) else 16
        colors = 0x10 if gran == 256 else 0x100
        used.append((idx % cols, idx // cols, gfxn, code, gran * (color % colors), flip))
    if not used: return None
    x0 = min(u[0] for u in used); x1 = max(u[0] for u in used) + 1
    y0 = min(u[1] for u in used); y1 = max(u[1] for u in used) + 1
    W, H = (x1 - x0) * tw, (y1 - y0) * tw
    px = bytearray(W * H * 4)
    lut = [bytes(pal[i * 3:i * 3 + 3]) + b'\xff' for i in range(4096)]
    for cx, cy, gfxn, code, cbase, flip in used:
        rws = chars.rows(gfxn, code)
        if not any(any(r) for r in rws): continue
        for y in range(tw):
            row = rws[tw - 1 - y if flip & 2 else y]
            if flip & 1: row = row[::-1]
            o = ((cy - y0) * tw + y) * W * 4 + (cx - x0) * tw * 4
            for x, p in enumerate(row):
                if p: px[o + x * 4:o + x * 4 + 4] = lut[cbase + p]
    return W, H, px, (x0 * tw, y0 * tw)

def main(argv):
    args = {'game': 'sams64', 'roms': os.path.join('recomp', 'roms'), 'out': os.path.join('work', 'tilemaps')}
    dirs = []
    i = 0
    while i < len(argv):
        if argv[i].startswith('--'): args[argv[i][2:]] = argv[i + 1]; i += 2
        else: dirs.append(argv[i]); i += 1
    g = G.GAMES[args['game']]
    roms = G.Roms(args['roms'], args['game'])
    chars = Chars(G.hng64_reorder(G.load_interleaved(roms, g['scrtile'], g['scrtile_size'], 2)))
    os.makedirs(args['out'], exist_ok=True)
    seen = {}
    index = os.path.join(args['out'], 'index.txt')
    if os.path.exists(index):
        for line in open(index):
            seen[line.split('\t')[0]] = line.rstrip('\n')
    lastkey = {}; lastname = {}; counts = {}; group = {}
    for d in dirs:
        for vp in sorted(glob.glob(os.path.join(d, 'vram_*.bin'))):
            f = os.path.basename(vp)[5:10]
            pp = os.path.join(d, 'pal_%s.bin' % f)
            if not os.path.exists(pp): continue
            vram = open(vp, 'rb').read(); palw = struct.unpack('>4096I', open(pp, 'rb').read()[:16384])
            pal = bytearray()
            for w in palw: pal += bytes(((w >> 16) & 255, (w >> 8) & 255, w & 255))
            for tm in range(4):
                # skip a layer whose tile words and palette are the same as at the previous dump of this folder
                words = vram[(tm << 16):(tm << 16) + 0x10000]
                key = hashlib.md5(words + bytes(pal) + vram[0x80000:]).hexdigest()
                if lastkey.get((d, tm)) == key:
                    if lastname.get((d, tm)): counts[lastname[(d, tm)]] = counts.get(lastname[(d, tm)], 0) + 1
                    continue
                lastkey[(d, tm)] = key
                r = render(vram, pal, chars, tm)
                if not r: lastname[(d, tm)] = None; continue
                W, H, px, org = r
                h = hashlib.md5(px).hexdigest()[:12]
                name = 'layer%d_%s.png' % (tm, h)
                lastname[(d, tm)] = name
                counts[name] = counts.get(name, 0) + 1
                # content group: the same tile words, whatever the palette RAM holds (fade variants)
                group[name] = hashlib.md5(words).hexdigest()[:12]
                if name in seen:
                    continue
                wpng_rgba(os.path.join(args['out'], name), W, H, px)
                seen[name] = '%s\t%dx%d\tfrom tile (%d,%d)\tfirst %s frame %s' % (name, W, H, org[0], org[1], d, f)
    with open(index, 'w') as fo:
        fo.write('\n'.join(seen[k] for k in sorted(seen)) + '\n')
    # dumps on screen and content group per picture, to pick the normal colours among fade variants
    with open(os.path.join(args['out'], 'counts.txt'), 'a') as fo:
        for k in sorted(counts):
            fo.write('%s\t%d\t%s\n' % (k, counts[k], group.get(k, '')))
    print(len(seen), 'pictures')

if __name__ == '__main__':
    main(sys.argv[1:])
