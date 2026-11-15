"""Per-game facts: program ROM files and the memory layout the game's own loader sets up.

The layouts come from disassembling each game's loader (cart +0x200, copied by the BIOS to RAM
0x80001000 and started there). The loader copies blocks from the cart (0xA4000000 + offset) into
RAM, clears BSS, then calls main. See NOTES.md, "Samurai Shodown 64 loader".

Select the game with the SAMS_GAME environment variable (default sams64).
"""
import os

# The loader itself (cart 0x200, 4 KB; the BIOS copies it to RAM 0x1000 from the header and jumps to
# 0x80001000). Recompiled like the rest, so the runtime boots by running it. Only the loader's own
# functions are taken (the 5th field): the rest of those 4 KB is data and a second copy of the
# exception code, which Ghidra also turns into "functions" (one is a data word read as code).
def loader(only):
    return ('.loader', 0x00200, 0x01000, 0x80001000, only)

GAMES = {
    'sams64': dict(
        title='Samurai Shodown 64',
        # MAME ROM_LOAD32_WORD_SWAP pairs: (file at +2, file at +0), 8 MB of program per pair.
        prg=[('002-pro1a.81', '002-pro2a.82'), ('002-pro3a.83', '002-pro4a.84')],
        # (cart offset, size, RAM address) for each copy the loader makes.
        copies=[(0x00500, 0x00500, 0x80000800),    # exception handler code
                (0x00A00, 0x04960, 0x8006AA00),    # small data (gp = 0x8006CA90)
                (0x05360, 0x9EB00, 0x800C0000),    # main code, then data
                (0xA3E60, 0x148700, 0x80180000)],  # data
        bss=(0x80004000, 0x669F4),
        sp=0x80003FD0, gp=0x8006CA90,
        main=0x800CEF50,
        code=(0x800C0000, 0x80160000),             # recompiled range (last `jr ra` is 0x8015EAF0)
        # More code outside that range: the block at 0x80000800 holds the exception handler and
        # small routines the game calls (0x80000B6C and 0x80000BD4, 22 calls each; 0x80000C3C).
        # (name, cart offset, size, vram[, only these function entries])
        extra_code=[('.low', 0x00500, 0x00500, 0x80000800),
                    loader({0x80001000, 0x80001238, 0x80001240})],   # main, an empty call, the RAM test
    ),
    'sams64_2': dict(
        title='Samurai Shodown 64: Warriors Rage',
        prg=[('005pr01a.81', '005pr02a.82'), ('005pr03a.83', '005pr04a.84'),
             ('005pr05a.85', '005pr06a.86'), ('005pr07a.87', '005pr08a.88')],
        copies=[(0x00510, 0x0B040, 0x802F2B10),    # small data (gp = 0x802F7FD8)
                (0x0B550, 0xC7130, 0x80100000)],   # main code, then data
        # The loader also writes a 20-byte trampoline at 0x80000800 that jumps to 0x80100000.
        bss=(0x80200000, 0xF2B04),
        sp=0x80007FD0, gp=0x802F7FD8,
        main=0x8011D130,                           # read through the pointer at 0x802FB220
        code=(0x80100000, 0x8019ECF0),             # last `jr ra` is 0x8019ECE4; data after it (Ghidra took 0x8019ECF4 for code)
        extra_code=[loader({0x80001000, 0x80001224, 0x8000122C, 0x80001248})],   # main, two calls, the RAM test
    ),
}

GAME = os.environ.get('SAMS_GAME', 'sams64')
if GAME not in GAMES:
    raise SystemExit('SAMS_GAME must be one of: ' + ', '.join(GAMES))
G = GAMES[GAME]
