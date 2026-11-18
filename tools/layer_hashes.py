"""Print the tilemap-layer hashes used by GameInfo::wide_screens (recomp/runtime/game.h) for SAMS_PALDUMP dumps.

Usage: layer_hashes.py DUMPDIR [DUMPDIR ...]

For every vram_NNNNN.bin (tilemap RAM + video registers, written by SAMS_PALDUMP=dir:frames) prints, per enabled
layer, its priority and the FNV-1a 64 hash of its 16K tile words, exactly as video.cpp computes it. To show
another flat screen wide: dump a few frames of it, render the layers (tools/render_tilemaps_hng64.py) to see
which layer is the background, and add {layer, hash, strip} to the game's k_wide_screens (games/<game>.cpp).
"""
import glob, os, struct, sys

def fnv(words):
    h = 0xcbf29ce484222325
    for w in words:
        h = ((h ^ w) * 0x100000001b3) & 0xFFFFFFFFFFFFFFFF
    return h

for d in sys.argv[1:]:
    for p in sorted(glob.glob(os.path.join(d, 'vram_*.bin'))):
        v = open(p, 'rb').read()
        w = struct.unpack('>%dI' % (len(v) // 4), v)
        regs = w[0x20000:]
        out = []
        for tm in range(4):
            tr = (regs[0x02 + ((tm >> 1) & 1)] >> (0 if tm & 1 else 16)) & 0xFFFF
            if not (tr >> 6) & 1:
                continue
            out.append('L%d pri %02X %016X' % (tm, tr & 0x1F, fnv(w[tm << 14:(tm << 14) + 0x4000])))
        print(os.path.basename(p)[5:10], '  '.join(out))
