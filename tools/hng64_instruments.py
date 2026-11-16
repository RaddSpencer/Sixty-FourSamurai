"""Read the instrument (patch) tables of SNK's HNG64 sound driver (Samurai Shodown 64: Warriors Rage).
Python standard library only. Used by hng64_music_to_sf2.py; run alone to list the patches.

Usage: hng64_instruments.py [--image work/sams64_2_program_be.bin]

Layout (sound RAM = program image +1E00000; the driver's banks 1-9 = pages 03-0B, so a "bank-space" linear
address L (segments 1000-9FFF) is sound RAM 030000 + L - 10000):
  10000            byte: number of instrument banks
  10010 + 256 b + 2 p   word per bank b / program p: patch paragraph - 1000 (FFFF = none)
  patch (0x50 bytes, then key zones of 0x80 bytes, a linked list):
     zone +00 next zone (paragraph - 1000, FFFF / 0 = last)   +02 low key   +03 high key
          +1F transpose (signed semitones)   +1E fine tune (signed, about 1/272 semitone: measured once,
          on bank 14 program 45: 0x23 gave +0.129)
          +26, +32, +3E, +4A: up to four layers, each a wave record (paragraph - 1000, FFFF = none)
  wave record (0x80 bytes):
     +00 flags (bit 0 clear: one octave lower)   +01 root key   +03 element   +06 fine tune (signed, 1/256 semitone)
     +08 sample base in the sound ROM (dword)    +10 first sample (offset from the base, dword)
     +18 + 12 * element: end (offset, dword; the chip plays to (base + end) & ~F), loop length (16.16 + 16)
The chip plays a note at step = 4096 * 2 ^ ((key + transpose + tune - root + fine / 256 [- 12]) / 12)
(4096 = the sample's own speed at 44,100 Hz), from the driver's note-on code (page 1F, 86F7-8712) and chip logs.
"""
import os, struct, sys

SND_BASE = 0x1E00000

def bank_lin(L):
    return 0x030000 + (L - 0x10000)

def para(w):
    return bank_lin((w + 0x1000) * 16)

def u16(d, o): return struct.unpack('<H', d[o:o + 2])[0]
def u32(d, o): return struct.unpack('<I', d[o:o + 4])[0]

def wave(ram, addr):
    flags, root, elem = ram[addr], ram[addr + 1], ram[addr + 3]
    fine = struct.unpack('<h', ram[addr + 6:addr + 8])[0]
    base = u32(ram, addr + 8)
    first = u32(ram, addr + 0x10)
    e = addr + 0x18 + 12 * elem
    end = u32(ram, e)
    loop = u16(ram, e + 6)                      # integer part of the 16.16(+16) loop length
    start = base + first
    stop = (base + end) & ~0xF
    return {'addr': addr, 'flags': flags, 'root': root, 'fine': fine, 'start': start, 'end': stop,
            'loop': loop if 0 < loop <= stop - start else 0,
            'pitch_offset': (60 - root) + fine / 256.0 - (0 if flags & 1 else 12)}

def patches(ram):
    nbanks = ram[bank_lin(0x10000)]
    out = {}
    for b in range(16):
        for p in range(128):
            w = u16(ram, bank_lin(0x10010 + b * 256 + p * 2))
            if w == 0xFFFF:
                continue
            zones = []
            z = para(w) + 0x50
            seen = set()
            while z not in seen and len(zones) < 128:
                seen.add(z)
                layers = []
                for off in (0x26, 0x32, 0x3E, 0x4A):
                    lw = u16(ram, z + off)
                    if lw != 0xFFFF:
                        layers.append(wave(ram, para(lw)))
                sb = lambda v: v - 256 if v >= 128 else v
                zones.append({'addr': z, 'lo': ram[z + 2], 'hi': ram[z + 3], 'layers': layers,
                              'transpose': sb(ram[z + 0x1F]), 'tune': sb(ram[z + 0x1E]) / 272.0,
                              'raw': ram[z:z + 0x80]})
                nxt = u16(ram, z)
                if nxt in (0xFFFF, 0):
                    break
                z = para(nxt)
            out[(b, p)] = {'addr': para(w), 'zones': zones, 'raw': ram[para(w):para(w) + 0x50]}
    return nbanks, out

def load_ram(image):
    return open(image, 'rb').read()[SND_BASE:SND_BASE + 0x200000]

if __name__ == '__main__':
    image = sys.argv[sys.argv.index('--image') + 1] if '--image' in sys.argv else os.path.join('work', 'sams64_2_program_be.bin')
    ram = load_ram(image)
    nb, pats = patches(ram)
    print('%d banks, %d patches' % (nb, len(pats)))
    for (b, p), pt in sorted(pats.items()):
        print('bank %2d prog %3d @%06X: %d zones: %s' % (b, p, pt['addr'], len(pt['zones']), ' '.join(
            '%d-%d:%s' % (z['lo'], z['hi'], '+'.join('%06X' % l['start'] for l in z['layers'])) for z in pt['zones'][:6])))
