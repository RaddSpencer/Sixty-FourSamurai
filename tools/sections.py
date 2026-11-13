"""The code sections that get recompiled. Shared by make_symbols.py and the build script.

Each section is a raw big-endian code image loaded at `vram`. Only functions whose entry
falls inside [lo, hi) are recompiled.

The function lists (tools/data/functions_*.txt: start and end address per line) come from Ghidra's
analysis (build_recomp.ps1 -Ghidra). They hold addresses only, no game code, and are kept in the
repository so a build needs neither Ghidra nor Java. They fit the game chosen by SAMS_GAME (see
games.py) and BIOS brom1.bin.
"""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from games import GAME, G
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# Where the code images made from the ROMs are (and the combined ROM goes). The installer's build
# (tools/install/build_from_rom.py) points this at its own scratch folder with SAMS_WORK.
WORK = os.environ.get('SAMS_WORK') or os.path.join(ROOT, 'work')

def p(*parts):
    return os.path.join(ROOT, *parts)

def w(name):
    return os.path.join(WORK, name)

CODE_LO, CODE_HI = G['code']
SECTIONS = [
    # Main game code: the block the game's loader copies to the start of the code range.
    dict(name='.text', image=w('%s_code_%08x.bin' % (GAME, CODE_LO)), vram=CODE_LO,
         funcs=p('tools', 'data', 'functions_%s.txt' % GAME),
         extra=p('tools', 'data', 'extra_functions_%s.txt' % GAME),
         lo=CODE_LO, hi=CODE_HI),
] + [
    # Other code blocks the loader copies (games.py extra_code), e.g. SS64's block at 0x80000800.
    dict(name=e[0], image=w('%s_code_%08x.bin' % (GAME, e[3])), vram=e[3],
         funcs=p('tools', 'data', 'functions_%s_%08x.txt' % (GAME, e[3])), extra=None,
         lo=e[3], hi=e[3] + e[2], only=e[4] if len(e) > 4 else None)
    for e in G.get('extra_code', [])
] + [
    # BIOS service routines: BIOS 0x8000-0xBFFF. The BIOS copies them to RAM 0x80004000 at
    # boot and the game calls that copy through function pointers. Recompiled at their
    # original address (0x9FC08000+); the runtime maps the RAM-copy addresses onto them.
    dict(name='.bios', image=w('bios_9fc00000.bin'), vram=0x9FC00000,
         funcs=p('tools', 'data', 'functions_bios.txt'), extra=None,
         lo=0x9FC08100, hi=0x9FC0C000,
         # The BIOS is hand-written assembly that N64Recomp doesn't fully understand, and the
         # game only uses a few services. So only functions listed here are included; the
         # runtime names any other service the game calls ("indirect call to ...").
         only={0x9FC08100, 0x9FC09300, 0x9FC09B04, 0x9FC09B24}),
]

COMBINED_ROM = w('recomp_rom.bin')
