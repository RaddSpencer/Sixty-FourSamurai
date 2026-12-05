"""Build the selected game's big-endian program image and its RAM code image from the MAME ROM set.

Usage: build_image_sams.py <game zip, or a folder of its files> <work dir>
Writes <work>/<game>_program_be.bin (the whole program ROM as the CPU sees it at 0x04000000) and
<work>/<game>_code_<vram>.bin (the block the loader copies to the start of the code range).
Checks the header names the game, so a wrong zip fails early.
"""
import os, sys, zipfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from games import GAME, G

zip_path, work = sys.argv[1:3]
os.makedirs(work, exist_ok=True)
if os.path.isdir(zip_path):   # a folder of the set's files under their MAME names (the installer's, checked by CRC)
    names = {n: os.path.join(zip_path, n) for n in os.listdir(zip_path)}
    read = lambda n: open(n, 'rb').read()
else:
    z = zipfile.ZipFile(zip_path)
    names = {os.path.basename(n): n for n in z.namelist()}
    read = z.read

prg = bytearray(0x800000 * len(G['prg']))
for k, (hi_name, lo_name) in enumerate(G['prg']):
    for side, name in ((2, hi_name), (0, lo_name)):
        if name not in names:
            sys.exit('%s is missing %s' % (zip_path, name))
        data = read(names[name])
        base = 0x800000 * k + side
        end = 0x800000 * (k + 1)
        # 16-bit words, byte-swapped, into every other 16-bit slot of a big-endian region.
        prg[base + 1:end:4] = data[0::2]
        prg[base:end:4] = data[1::2]

if prg[0x60:0x6E] != b'HYPER NEOGEO64' or not prg[0:10].startswith(b'SAMURAI'):
    sys.exit('header does not look like %s: %r / %r' % (G['title'], bytes(prg[0:32]), bytes(prg[0x60:0x70])))

open(os.path.join(work, GAME + '_program_be.bin'), 'wb').write(prg)

# RAM as the loader leaves it (before BSS is cleared): every copy at its address.
RAM = 0x80000000
ram_end = max(dst + size for _src, size, dst in G['copies'])
ram = bytearray(ram_end - RAM)
for src, size, dst in G['copies']:
    ram[dst - RAM:dst - RAM + size] = prg[src:src + size]
open(os.path.join(work, '%s_ram_%08x.bin' % (GAME, RAM)), 'wb').write(ram)

# The main code section runs from the start of the code range to the end of RAM the loader filled,
# so the data after the code (jump tables, constants) sits in the same section, as N64Recomp
# expects. Functions are only taken from the code range itself (sections.py lo/hi).
lo, hi = G['code']
out = os.path.join(work, '%s_code_%08x.bin' % (GAME, lo))
open(out, 'wb').write(ram[lo - RAM:])
# Ghidra gets the code range alone: given the data too, it takes data for code and splits real
# functions in the wrong places (seen 2026-11-13: branches out of func_80140204 and func_80141F8C).
open(os.path.join(work, '%s_ghidra_%08x.bin' % (GAME, lo)), 'wb').write(ram[lo - RAM:hi - RAM])
print('%s: program %d MB, code %08X-%08X, section to %08X -> %s' % (GAME, len(prg) >> 20, lo, hi, ram_end, out))
for name, src, size, vram, *_only in G.get('extra_code', []):
    out = os.path.join(work, '%s_code_%08x.bin' % (GAME, vram))
    open(out, 'wb').write(prg[src:src + size])
    print('%s: extra code %s %08X-%08X -> %s' % (GAME, name, vram, vram + size, out))
