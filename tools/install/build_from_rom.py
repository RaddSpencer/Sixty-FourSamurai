#!/usr/bin/env python3
"""
Build playable Samurai Shodown 64 games from the player's own ROMs: the step Setup runs on their PC.

    python tools/install/build_from_rom.py --rom sams64.zip [--rom sams64_2.zip] --bios hng64.zip --dest "D:/Games/X"

Each game whose MAME set is found is built: Samurai Shodown 64 (sams64.zip) and Samurai Shodown 64: Warriors Rage
(sams64_2.zip). Besides the zips given, sams64.zip, sams64_2.zip and hng64.zip lying next to them are used too,
so choosing one game's zip in a MAME ROM folder installs both games.

For each game:
1. check the ROM sets by checksum and unpack what the game reads   (any file names, any MAME version)
2. cut the game's code out of the program ROMs
3. translate it to C                        (N64Recomp, then tools/fix_generated.py)
4. compile and link                         (64-bit clang++, in parallel)
5. start the new game once without a window to make sure it boots
6. copy the game and its ROM data to --dest  (settings, saves and controls already there are kept)

Nothing made from the ROMs is ever shipped: this script makes it on the player's machine. Lines starting
with "@@" are for Setup: "@@progress <0-100> <text>", "@@error <text>", "@@game <exe>|<name>" (one per game
installed, for its shortcut), "@@done <path to the first exe>".

"@@wrong <zip> <text>" goes before an error that is one chosen file's fault.

--update builds again without the zips, from the ROM data an earlier build left in <dest>/roms (checked by checksum
again), and leaves out every game that this version already built. The launcher uses it (tools/install/launcher.cpp).

Everything is written under <dest>/_build (removed afterwards) and <dest>; the source folder is only read.
"""
import argparse
import array
import concurrent.futures
import ctypes
import hashlib
import os
import re
import shutil
import subprocess
import sys
import time
import traceback
import zipfile
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
import product  # noqa: E402

NO_WINDOW = getattr(subprocess, "CREATE_NO_WINDOW", 0)   # no console windows flashing up under Setup
# as tools/recomp_sams.ps1 links them
LIBS = ["user32", "gdi32", "winmm", "d3d11", "dxgi", "ole32", "windowscodecs", "dinput8", "dxguid", "ws2_32",
        "shell32", "mfplat", "mfreadwrite", "mfuuid"]
ACH_DIR = ("recomp", "thirdparty", "recompachievements")  # Recomp Achievements (C)
RUNTIME_SUBDIRS = ["iomcu", "audiocpu", "frontend"]      # I/O board MCU, sound CPU, PC front end

# What each game reads at run time: (file name, size, CRC-32), from MAME's hng64.cpp (sets "sams64" and
# "sams64_2"). Files are found by size and checksum, whatever their names.
GAME_ROMS = {
    "sams64": [
        ("002-pro1a.81", 0x400000, 0xE5B907C5), ("002-pro2a.82", 0x400000, 0x803ED2EB),
        ("002-pro3a.83", 0x400000, 0x582156A7), ("002-pro4a.84", 0x400000, 0x5A8291E9),
        ("002-sc01a.41", 0x400000, 0x77C3DF69), ("002-sc02a.42", 0x400000, 0x60065174),
        ("002-sc05a.45", 0x400000, 0xFD242BEE), ("002-sc06a.46", 0x400000, 0x87AFC297),
        ("002-sc03a.43", 0x400000, 0x5D4A5289), ("002-sc04a.44", 0x400000, 0xAA5536FA),
        ("002-sc07a.47", 0x400000, 0xE01E8A95), ("002-sc08a.48", 0x400000, 0xA17464D0),
        ("002-sp01a.53", 0x400000, 0xC73CF9B4), ("002-sp02a.54", 0x400000, 0x04B0ECC8),
        ("002-sp03a.55", 0x400000, 0x13C80B74), ("002-sp04a.56", 0x400000, 0xB1A6A06D),
        ("002-sp05a.57", 0x400000, 0xFA71E825), ("002-sp06a.58", 0x400000, 0x1BCFE48E),
        ("002-sp07a.59", 0x400000, 0xA5049BD7), ("002-sp08a.60", 0x400000, 0xC2E57813),
        ("002-tx01a.1", 0x400000, 0x233749B5), ("002-tx02a.2", 0x400000, 0xD5074BE2),
        ("002-tx03a.3", 0x400000, 0x68C313F7), ("002-tx04a.4", 0x400000, 0xF7DAC24F),
        ("002-tx01a.5", 0x400000, 0x233749B5), ("002-tx02a.6", 0x400000, 0xD5074BE2),
        ("002-tx03a.7", 0x400000, 0x68C313F7), ("002-tx04a.8", 0x400000, 0xF7DAC24F),
        ("002-tx01a.9", 0x400000, 0x233749B5), ("002-tx02a.10", 0x400000, 0xD5074BE2),
        ("002-tx03a.11", 0x400000, 0x68C313F7), ("002-tx04a.12", 0x400000, 0xF7DAC24F),
        ("002-tx01a.13", 0x400000, 0x233749B5), ("002-tx02a.14", 0x400000, 0xD5074BE2),
        ("002-tx03a.15", 0x400000, 0x68C313F7), ("002-tx04a.16", 0x400000, 0xF7DAC24F),
        ("002-vt01a.17", 0x400000, 0x403FD7FD), ("002-vt02a.18", 0x400000, 0xE1885905),
        ("002-vt03a.19", 0x400000, 0x2074A6A6), ("002-vt04a.20", 0x400000, 0xAEFC4D94),
        ("002-vt05a.21", 0x400000, 0xD32EE9CB), ("002-vt06a.22", 0x400000, 0x13BF3636),
        ("002-sd01a.77", 0x400000, 0x6215036B), ("002-sd02a.78", 0x400000, 0x32B28310),
        ("002-sd03a.79", 0x400000, 0x53591413),
    ],
    "sams64_2": [
        ("005pr01a.81", 0x400000, 0xA69D7700), ("005pr02a.82", 0x400000, 0x38B9E6B3),
        ("005pr03a.83", 0x400000, 0x0BC738A8), ("005pr04a.84", 0x400000, 0x6B504852),
        ("005pr05a.85", 0x400000, 0x32A743D3), ("005pr06a.86", 0x400000, 0xC09FA615),
        ("005pr07a.87", 0x400000, 0x44286AD3), ("005pr08a.88", 0x400000, 0xD094EB67),
        ("005sc01a.97", 0x800000, 0x7F11CDA9), ("005sc02a.99", 0x800000, 0x87D1E1A7),
        ("005sc05a.98", 0x800000, 0x4475A3F8), ("005sc06a.100", 0x800000, 0x41C0FBBD),
        ("005sc03a.101", 0x800000, 0xA5D4C535), ("005sc04a.103", 0x800000, 0x14930D77),
        ("005sc07a.102", 0x800000, 0x3505B198), ("005sc08a.104", 0x800000, 0x3139E413),
        ("005sp01a.105", 0x800000, 0x68EEFEE5), ("005sp02a.109", 0x800000, 0x5D9A49B9),
        ("005sp03a.113", 0x800000, 0x9B6530FE), ("005sp04a.117", 0x800000, 0xD4E422CE),
        ("005sp05a.106", 0x400000, 0xD8B1FB26), ("005sp06a.110", 0x400000, 0x87ED72A0),
        ("005sp07a.114", 0x400000, 0x8EB3C173), ("005sp08a.118", 0x400000, 0x05486FBC),
        ("005tx01a.1", 0x400000, 0x05A4CEB7), ("005tx02a.2", 0x400000, 0xB7094C69),
        ("005tx03a.3", 0x400000, 0x34764891), ("005tx04a.4", 0x400000, 0x6BE50882),
        ("005tx01a.5", 0x400000, 0x05A4CEB7), ("005tx02a.6", 0x400000, 0xB7094C69),
        ("005tx03a.7", 0x400000, 0x34764891), ("005tx04a.8", 0x400000, 0x6BE50882),
        ("005tx01a.9", 0x400000, 0x05A4CEB7), ("005tx02a.10", 0x400000, 0xB7094C69),
        ("005tx03a.11", 0x400000, 0x34764891), ("005tx04a.12", 0x400000, 0x6BE50882),
        ("005tx01a.13", 0x400000, 0x05A4CEB7), ("005tx02a.14", 0x400000, 0xB7094C69),
        ("005tx03a.15", 0x400000, 0x34764891), ("005tx04a.16", 0x400000, 0x6BE50882),
        ("005vt01a.17", 0x400000, 0x48A61479), ("005vt02a.18", 0x400000, 0xBA9100C8),
        ("005vt03a.19", 0x400000, 0xF54A28DE), ("005vt04a.20", 0x400000, 0x57AD79C7),
        ("005vt05a.21", 0x400000, 0x49C82BEC), ("005vt06a.22", 0x400000, 0x7BA05B6C),
        ("005sd01a.77", 0x400000, 0x8F68150F), ("005sd02a.78", 0x400000, 0x6B4DA6A0),
        ("005sd03a.79", 0x400000, 0xA529FAB3), ("005sd04a.80", 0x400000, 0xDCA95EAD),
    ],
}
GAME_TITLE = {g: product.GAMES[g][1] for g in GAME_ROMS}
SYSTEM_ROMS = [   # (name, size, crc, required)
    ("brom1.bin", 0x80000, 0xA30DD3DE, True),          # BIOS, Japan: the games' code is matched to this one
    ("tmp87ph40an.bin", 0x8000, 0xB70DF21F, True),     # the I/O board's microcontroller (controls)
    ("bios_us.bin", 0x80000, 0xAB5948D6, False),       # BIOS, USA: English (the default region)
    ("bios_export.bin", 0x80000, 0xBBF07EC6, False),   # BIOS, export: English
]
# Starter files copied next to a game the first time (never over the player's own): the move list
# (the pause menu's Moves page) and the jukebox's track list. Names as the runtime's game_file() has them.
STARTERS = {
    "sams64": [("movelist_sams64.ini", "movelist.ini"), ("tracks_sams64.ini", "tracks.ini"),
               ("sams64.ini", "sams64.ini")],
    "sams64_2": [("movelist_sams64_2.ini", "movelist_sams64_2.ini"), ("tracks_sams64_2.ini", "tracks_sams64_2.ini"),
                 ("sams64_2.ini", "sams64_2.ini")],
}


def say(*parts):
    print(*parts, flush=True)


def progress(pct, text):
    say(f"@@progress {int(pct)} {text}")


_cleanup = []     # the scratch folder, removed if the build stops (unless --keep-work)
SCRATCH = "_build"
SCRATCH_MARK = ".setup-scratch"     # in <dest>/_build: Setup made this folder, so Setup may delete it


def fail(text):
    say(f"@@error {text}")
    for d in _cleanup:
        shutil.rmtree(d, ignore_errors=True)
    sys.exit(1)


def plain_path_hint(path):
    """Older Windows versions can't give the build tools a folder name with letters outside the PC's own set."""
    if path.isascii():
        return ""
    return " Try an install folder whose path has only plain English letters, such as C:\\Games\\" + product.PRODUCT + "."


def run(cmd, cwd, what, env=None, hint=""):
    """Run a step, echoing its output into the log; stop with a readable error if it fails."""
    say("> " + " ".join(os.path.basename(c) if i == 0 else c for i, c in enumerate(cmd)))
    p = subprocess.run(cmd, cwd=cwd, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                       encoding="utf-8", errors="replace", creationflags=NO_WINDOW)
    if p.stdout:
        say(p.stdout.rstrip())
    if p.returncode != 0:
        fail(f"{what} failed (see setup.log).{hint}")
    return p.stdout or ""


def total_ram_gb():
    class MS(ctypes.Structure):
        _fields_ = [("len", ctypes.c_ulong), ("load", ctypes.c_ulong), ("total", ctypes.c_ulonglong),
                    ("avail", ctypes.c_ulonglong), ("pf_total", ctypes.c_ulonglong), ("pf_avail", ctypes.c_ulonglong),
                    ("v_total", ctypes.c_ulonglong), ("v_avail", ctypes.c_ulonglong), ("ext", ctypes.c_ulonglong)]
    try:
        m = MS()
        m.len = ctypes.sizeof(MS)
        ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(m))
        return m.total / 2**30
    except Exception:
        return 8.0


def find_tool(folder, name):
    """<folder>/name or <folder>/bin/name; without a folder, look on PATH (developer machine)."""
    if folder:
        for p in (os.path.join(folder, name), os.path.join(folder, "bin", name)):
            if os.path.isfile(p):
                return p
        return None
    return shutil.which(name)


# ------------------------------------------------------------------ 1. the ROM sets
class LooseRoms:
    """The ROM data of an earlier build (<dest>/roms), read as if it were a zip."""
    def __init__(self, folder):
        self.folder, self.files = folder, []
        for sub in ["hng64"] + list(GAME_ROMS):
            d = os.path.join(folder, sub)
            for n in sorted(os.listdir(d)) if os.path.isdir(d) else []:
                p = os.path.join(d, n)
                crc = 0
                with open(p, "rb") as f:
                    for block in iter(lambda: f.read(1 << 20), b""):
                        crc = zlib.crc32(block, crc)
                info = zipfile.ZipInfo(sub + "/" + n)
                info.file_size, info.CRC = os.path.getsize(p), crc
                self.files.append(info)

    def infolist(self):
        return self.files

    def open(self, info):
        return open(os.path.join(self.folder, info.filename), "rb")

    def close(self):
        pass


def wrong(path):
    """The error that follows is this file's fault."""
    if path:
        say(f"@@wrong {os.path.abspath(path)}")


def source_stamp(game):
    """What a built game is made from: this version and every source file. The launcher builds again when it changes."""
    h = hashlib.sha256(product.VERSION.encode())
    for top in ("recomp", "tools"):
        for d, dirs, files in os.walk(os.path.join(SRC, top)):
            dirs[:] = sorted(x for x in dirs if x != "__pycache__" and not x.startswith(("generated", "build")))
            for f in sorted(files):
                if f.endswith((".cpp", ".c", ".h", ".py", ".toml", ".txt", ".inc")) and "movelist" not in f:
                    h.update(f.encode())
                    with open(os.path.join(d, f), "rb") as fh:
                        h.update(fh.read())
    return game + " " + h.hexdigest()


def stamp_file(dest, game):
    return os.path.join(dest, "roms", game, ".built")


def is_built(dest, game, stamp):
    try:
        with open(stamp_file(dest, game)) as f:
            return f.read() == stamp and os.path.isfile(os.path.join(dest, product.GAMES[game][0]))
    except OSError:
        return False


def fill_downloads(starter, own):
    """A download address that is still blank in the player's <game>.ini takes the one this version comes with."""
    with open(starter, encoding="utf-8") as f:
        new = dict(re.findall(r"(?m)^(\w+_url)[ \t]*=[ \t]*(\S+)", f.read()))
    with open(own, encoding="utf-8", errors="surrogateescape", newline="") as f:
        old = f.read()
    text = re.sub(r"(?m)^(\w+_url)[ \t]*=[ \t]*(?=\r?$)", lambda m: f"{m[1]} = {new.get(m[1], '')}", old)
    if new and text != old:
        with open(own, "w", encoding="utf-8", errors="surrogateescape", newline="") as f:
            f.write(text)


def zips_to_read(roms, bios):
    """The zips given, then sams64.zip / sams64_2.zip / hng64.zip next to them (once each)."""
    out = []
    for p in roms + [bios]:
        if p and os.path.abspath(p).lower() not in [o.lower() for o in out]:
            out.append(os.path.abspath(p))
    given = len(out)
    for p in list(out):
        for name in ("sams64.zip", "sams64_2.zip", "hng64.zip"):
            q = os.path.join(os.path.dirname(p), name)
            if os.path.isfile(q) and q.lower() not in [o.lower() for o in out]:
                out.append(q)
    return out, given


def open_sets(paths, given):
    """All files in the zips, by (size, crc): MAME names differ between versions, checksums don't. A zip that was
    given and can't be read stops the build; one only found next to it is skipped."""
    found = {}
    zips = []
    for i, path in enumerate(paths):
        try:
            z = zipfile.ZipFile(path)
        except (OSError, zipfile.BadZipFile):
            if i < given:
                wrong(path)
                fail(f"{os.path.basename(path)} can't be read as a zip file. Is the download complete?")
            say(f"note: {path} can't be read as a zip file; left out")
            continue
        zips.append(z)
        for info in z.infolist():
            found.setdefault((info.file_size, info.CRC), (z, info))
        say(f"reading {path}")
    return found, zips


def pick_games(found, roms):
    """The games whose sets are complete. A game zip that was chosen but is incomplete is an error."""
    games = []
    for g, files in GAME_ROMS.items():
        missing = [n for n, size, crc in files if (size, crc) not in found]
        if not missing:
            games.append(g)
        elif len(missing) < len(files):
            wrong(next((r for r in roms if r and os.path.basename(r).lower() == g + ".zip"), roms[0] if roms else None))
            fail(f"The {GAME_TITLE[g]} set is incomplete: {len(missing)} of its {len(files)} files are missing or "
                 f"different (the first is {missing[0]}). It needs MAME's {g}.zip, complete.")
    if not games:
        names = ", ".join(os.path.basename(r) for r in roms if r)
        wrong(roms[0] if roms else None)
        fail(f"{names or 'The file chosen'} is not a Samurai Shodown 64 ROM set. Choose MAME's sams64.zip "
             "(Samurai Shodown 64) or sams64_2.zip (Samurai Shodown 64: Warriors Rage).")
    return games


def check_system(found, bios_zip):
    missing = [n for n, size, crc, req in SYSTEM_ROMS if req and (size, crc) not in found]
    if missing:
        if not bios_zip:
            fail("The Hyper Neo Geo 64 system ROMs are needed too. Choose the MAME set hng64.zip.")
        wrong(bios_zip)
        fail(f"{os.path.basename(bios_zip)} is missing {' and '.join(missing)}. It needs MAME's hng64.zip from a "
             "recent MAME version (one that includes the I/O board file tmp87ph40an.bin).")
    for n in [n for n, size, crc, req in SYSTEM_ROMS if not req and (size, crc) not in found]:
        say(f"note: {n} is not in the system ROM set; that region will fall back to Japan")


def unpack(found, folder, name, size, crc):
    z, info = found[(size, crc)]
    os.makedirs(folder, exist_ok=True)
    out = os.path.join(folder, name)
    check = 0
    try:
        with z.open(info) as src, open(out, "wb") as dst:
            while True:
                block = src.read(1 << 20)
                if not block:
                    break
                check = zlib.crc32(block, check)
                dst.write(block)
    except (zipfile.BadZipFile, zlib.error, EOFError):
        check = None                                   # damaged data inside the zip
    except (NotImplementedError, RuntimeError) as e:   # a compression method or encryption Python can't read
        say(f"{name}: {e}")
        fail(f"{name} is packed in the zip in a way Setup can't read. Unpack the set and zip it again normally.")
    if check != crc:
        fail(f"{name} did not unpack correctly (the zip file may be damaged).")
    return out


def unpack_sets(found, roms, games, p0, p1):
    todo = [("hng64", n, s, c) for n, s, c, _ in SYSTEM_ROMS if (s, c) in found]
    for g in games:
        todo += [(g, n, s, c) for n, s, c in GAME_ROMS[g]]
    total = sum(t[2] for t in todo)
    done = 0
    for folder, name, size, crc in todo:
        unpack(found, os.path.join(roms, folder), name, size, crc)
        done += size
        progress(p0 + (p1 - p0) * done / total, f"Unpacking your ROMs ({done >> 20} of {total >> 20} MB)")


# ------------------------------------------------------------------ 4. compile + link
def compile_all(game, build, gen, hdr, clangxx, jobs, p0, p1, title):
    rt = os.path.join(SRC, "recomp", "runtime")
    odir = os.path.join(build, "obj")
    os.makedirs(odir, exist_ok=True)
    inc = ["-I", rt, "-I", hdr, "-I", gen, "-I", os.path.join(SRC, *ACH_DIR, "include"),
           f'-DSAMS_VERSION="{product.VERSION_LABEL}"']
    tasks = []
    for f in sorted(os.listdir(gen)):
        if f.startswith("funcs_") and f.endswith(".c"):
            tasks.append((os.path.join(gen, f), "gen_" + f, "-O1"))
    tasks.append((os.path.join(hdr, "func_table.cpp"), "func_table.cpp", "-O2"))
    for sub in [""] + RUNTIME_SUBDIRS:
        d = os.path.join(rt, sub)
        for f in sorted(os.listdir(d)):
            if f.endswith(".cpp") and f != "func_table.cpp":
                tasks.append((os.path.join(d, f), (sub + "_" if sub else "rt_") + f, "-O2"))
    ach = os.path.join(SRC, *ACH_DIR)
    for sub in ("src", "cjson", os.path.join("rcheevos", "src", "runtime"), os.path.join("rcheevos", "src", "util")):
        for f in sorted(os.listdir(os.path.join(ach, sub))):
            if f.endswith(".c"):
                tasks.append((os.path.join(ach, sub, f), "ach_" + f, "-O2"))
    tasks.append((os.path.join(rt, "games", game + ".cpp"), "game_" + game + ".cpp", "-O2"))   # this game's file only
    tasks.sort(key=lambda t: -os.path.getsize(t[0]))             # biggest first, so the slowest don't finish last

    def one(task):
        src, name, opt = task
        obj = os.path.join(odir, name + ".o")
        lang, more = ["-x", "c++", "-std=c++20"], inc
        if name.startswith("ach_"):
            lang = ["-x", "c", "-DRC_DISABLE_LUA"]
            more = [a for d in ("include", "src", "cjson", "rcheevos/include", "rcheevos/src")
                    for a in ("-I", os.path.join(ach, *d.split("/")))]
        cmd = [clangxx] + lang + [opt, "-w"] + more + ["-c", src, "-o", obj]
        p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace",
                           creationflags=NO_WINDOW)
        return src, obj, p.returncode, p.stdout

    objs, done = [], 0
    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as ex:
        futs = [ex.submit(one, t) for t in tasks]
        for f in concurrent.futures.as_completed(futs):
            src, obj, rc, out = f.result()
            done += 1
            if out.strip():
                say(out.rstrip())
            if rc != 0:
                fail(f"Compiling {os.path.basename(src)} failed (see setup.log).")
            objs.append(obj)
            progress(p0 + (p1 - p0) * done / len(tasks), f"{title}: compiling ({done} of {len(tasks)})")
    return objs


# The manifest makes Windows (10 version 1903 and later) give the game its file paths as UTF-8, so it
# runs from folders whose names have characters outside the PC's own code page (a user name in another
# alphabet, for example). The game's code uses the ordinary narrow file functions throughout.
# It also declares the game DPI-aware (a scaled display would otherwise blur the picture), and asks for no
# administrator rights (asInvoker): an exe without that is guessed at by Windows' installer detection.
GAME_MANIFEST = """<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0">
  <trustInfo xmlns="urn:schemas-microsoft-com:asm.v3">
    <security><requestedPrivileges><requestedExecutionLevel level="asInvoker" uiAccess="false"/></requestedPrivileges></security>
  </trustInfo>
  <application xmlns="urn:schemas-microsoft-com:asm.v3">
    <windowsSettings>
      <activeCodePage xmlns="http://schemas.microsoft.com/SMI/2019/WindowsSettings">UTF-8</activeCodePage>
      <dpiAware xmlns="http://schemas.microsoft.com/SMI/2005/WindowsSettings">true</dpiAware>
      <dpiAwareness xmlns="http://schemas.microsoft.com/SMI/2016/WindowsSettings">PerMonitorV2</dpiAwareness>
    </windowsSettings>
  </application>
  <compatibility xmlns="urn:schemas-microsoft-com:compatibility.v1">
    <application><supportedOS Id="{8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a}"/></application>
  </compatibility>
</assembly>
"""

GAME_RC = """%(icon)s
1 24 "game.manifest"
1 VERSIONINFO
FILEVERSION %(n)s
PRODUCTVERSION %(n)s
FILEOS 0x40004
FILETYPE 0x1
BEGIN
  BLOCK "StringFileInfo"
  BEGIN
    BLOCK "040904B0"
    BEGIN
      VALUE "CompanyName", "%(publisher)s"
      VALUE "FileDescription", "%(description)s"
      VALUE "FileVersion", "%(v)s"
      VALUE "InternalName", "%(game)s"
      VALUE "LegalCopyright", "%(copyright)s"
      VALUE "OriginalFilename", "%(exe)s"
      VALUE "ProductName", "%(product)s"
      VALUE "ProductVersion", "%(v)s"
    END
  END
  BLOCK "VarFileInfo"
  BEGIN
    VALUE "Translation", 0x409, 1200
  END
END
"""


def resource_object(game, build, clangxx):
    """The game's icon (tools/install/game.ico, if make_package.py made one), manifest and version details.
    (Version details matter beyond looks: an exe without them is one antivirus heuristics distrust.)"""
    windres = os.path.join(os.path.dirname(clangxx), "llvm-windres.exe")
    if not os.path.isfile(windres):
        return []
    ico = os.path.join(HERE, "game.ico")
    have_icon = os.path.isfile(ico)
    if have_icon:
        shutil.copyfile(ico, os.path.join(build, "game.ico"))
    with open(os.path.join(build, "game.manifest"), "w", encoding="ascii") as f:
        f.write(GAME_MANIFEST)
    v = product.VERSION
    exe, title = product.GAMES[game]
    with open(os.path.join(build, "game.rc"), "w", encoding="ascii") as f:
        f.write(GAME_RC % {
            "icon": '1 ICON "game.ico"' if have_icon else "",
            "n": ",".join((v.split(".") + ["0", "0", "0"])[:4]), "v": product.VERSION_LABEL, "publisher": product.PUBLISHER,
            "description": f"{title} ({product.PRODUCT})", "product": product.PRODUCT, "copyright": product.COPYRIGHT,
            "exe": exe, "game": game})
    obj = os.path.join(build, "game_res.o")
    p = subprocess.run([windres, "--no-preprocess", "--target=pe-x86-64", "game.rc", "-O", "coff", "-o", "game_res.o"],
                       cwd=build, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace",
                       creationflags=NO_WINDOW)
    if p.returncode != 0:
        say("icon and version details skipped: " + p.stdout.strip())
        return []
    return [obj]


def link(game, build, clangxx, objs, exe):
    objs = objs + resource_object(game, build, clangxx)
    rsp = os.path.join(build, "link.rsp")
    with open(rsp, "w") as f:
        for o in objs:
            f.write('"' + o.replace("\\", "/") + '"\n')
    # -static: the C++ runtime goes into the exe (no DLLs to ship); -mwindows: no console window. Not stripped and
    # not packed: a compressed or symbol-less exe is what malware looks like to antivirus heuristics.
    run([clangxx, "-O2", "-static", "-mwindows", "@" + rsp, "-o", exe] + ["-l" + l for l in LIBS], build,
        "Linking the game")
    set_checksum(exe)


def set_checksum(exe):
    """Fill in the exe's checksum field, which this linker leaves at 0 (Microsoft's own programs all have it; a
    zero is one of the small things antivirus heuristics count). The same sum as Windows' CheckSumMappedFile."""
    with open(exe, "r+b") as f:
        b = bytearray(f.read())
        at = int.from_bytes(b[0x3C:0x40], "little") + 0x58
        b[at:at + 4] = bytes(4)
        n = len(b)
        words = array.array("H", bytes(b) + bytes(n & 1))
        s = sum(words)
        while s >> 16:
            s = (s & 0xFFFF) + (s >> 16)
        f.seek(at)
        f.write((s + n).to_bytes(4, "little"))


def our_exes(dest):
    return [os.path.join(dest, exe) for exe, _ in product.GAMES.values()]


def check_dest(dest):
    """Setup deletes and replaces things inside its install folder (roms\\<game>, roms\\hng64, _build), so it only
    installs into a folder that is new, empty, already holds these games, or holds only what a stopped install
    left. Anything else (someone's MAME folder, say) is refused."""
    if not os.path.isdir(dest) or any(os.path.isfile(e) for e in our_exes(dest)):
        return
    ours = {"setup.log"}
    if os.path.isfile(os.path.join(dest, SCRATCH, SCRATCH_MARK)):
        ours.add(SCRATCH.lower())
    others = [n for n in os.listdir(dest) if n.lower() not in ours]
    if others:
        say(f"the install folder has other files in it: {others[:8]}")
        fail(f"{dest} already has other files in it. Choose an empty or new folder for the games, for example "
             f"{os.path.join(dest, product.PRODUCT)}")


def check_not_running(dest, games):
    for g in games:
        exe = os.path.join(dest, product.GAMES[g][0])
        if os.path.exists(exe):
            try:
                open(exe, "ab").close()
            except OSError:
                fail(f"{product.GAMES[g][1]} is running. Close the game, then press Try again.")


def install(game, build, roms, exe_tmp, dest):
    exe = os.path.join(dest, product.GAMES[game][0])
    for sub in (game, "hng64"):                   # the ROM data: only these folders are ever replaced
        src = os.path.join(roms, sub)
        if not os.path.isdir(src):
            continue                              # (hng64: moved with the first game)
        target = os.path.join(dest, "roms", sub)
        if os.path.isdir(target):
            try:
                shutil.rmtree(target)
            except OSError as e:
                say(f"{target}: {e}")
                fail(f"Setup couldn't replace the old ROM data in {target}. Close anything that has that folder "
                     "open, then press Try again.")
        os.makedirs(os.path.join(dest, "roms"), exist_ok=True)
        shutil.move(src, target)
    shutil.copyfile(exe_tmp, exe)
    for src, name in STARTERS[game]:
        s, d = os.path.join(SRC, "tools", "data", src), os.path.join(dest, name)
        if os.path.isfile(s) and not os.path.exists(d):
            shutil.copyfile(s, d)
        elif os.path.isfile(s) and name == game + ".ini":
            fill_downloads(s, d)
    with open(stamp_file(dest, game), "w") as f:             # last: a build cut short is built again
        f.write(source_stamp(game))
    return exe


def build_game(game, build_root, roms, tools_env, clangxx, recomp_exe, recomp_h, jobs, dest, p0, p1):
    """Steps 2-5 for one game, in <build_root>/<game>. Returns the exe made there."""
    title = GAME_TITLE[game]
    span = lambda a, b: (p0 + (p1 - p0) * a, p0 + (p1 - p0) * b)
    build = os.path.join(build_root, game)
    rdir = os.path.join(build, "recomp")
    work = os.path.join(build, "work")
    hdr = os.path.join(rdir, "gen_runtime")                     # recomp.h, kernel_game.h, func_table.cpp
    gen = os.path.join(rdir, "generated_" + game)
    for d in (hdr, work, gen):
        os.makedirs(d)
    shutil.copyfile(os.path.join(SRC, "recomp", game + ".toml"), os.path.join(rdir, game + ".toml"))
    tools = os.path.join(SRC, "tools")
    py = [sys.executable]
    env = dict(tools_env, SAMS_GAME=game, SAMS_WORK=work)

    progress(span(0, 0)[0], f"{title}: reading the game's code")
    run(py + [os.path.join(tools, "build_image_sams.py"), os.path.join(roms, game), work], rdir, "Reading the game's code", env)
    shutil.copyfile(os.path.join(roms, "hng64", "brom1.bin"), os.path.join(work, "bios_9fc00000.bin"))
    syms = game + ".syms.toml"
    run(py + [os.path.join(tools, "make_symbols.py"), syms], rdir, "Listing the game's functions", env)
    run(py + [os.path.join(tools, "find_kernel_funcs.py"), syms, "kernel_funcs_" + game + ".txt"], rdir,
        "Checking the game's low-level functions", env)
    run(py + [os.path.join(tools, "make_func_table.py"), syms, os.path.join(hdr, "func_table.cpp")], rdir,
        "Listing the game's functions", env)
    run(py + [os.path.join(tools, "make_recomp_header.py"), recomp_h,
              os.path.join(SRC, "recomp", "runtime", "recomp_mem_section.txt"), os.path.join(hdr, "recomp.h")],
        rdir, "Preparing the translator", env)
    run(py + [os.path.join(tools, "make_kernel_decls.py"), game + ".toml", os.path.join(hdr, "kernel_game.h")], rdir,
        "Preparing the translator", env)

    progress(span(0.04, 0)[0], f"{title}: translating the game's code to C")
    out = run([recomp_exe, game + ".toml"], rdir, "Translating the game", env, hint=plain_path_hint(dest))
    if "Error" in out:
        fail("Translating the game failed (see setup.log)." + plain_path_hint(dest))
    run(py + [os.path.join(tools, "fix_generated.py"), gen, os.path.join(tools, "data", "indirect_jumps_" + game + ".txt")],
        rdir, "Tidying the translated code", env)

    objs = compile_all(game, build, gen, hdr, clangxx, jobs, *span(0.12, 0.92), title)

    progress(span(0.93, 0)[0], f"{title}: linking")
    exe_tmp = os.path.join(build, product.GAMES[game][0])
    link(game, build, clangxx, objs, exe_tmp)

    progress(span(0.96, 0)[0], f"{title}: testing the new game")
    p = subprocess.run([exe_tmp, "--headless", "--no-sound", "--frames", "300", "--roms", roms], cwd=build,
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace",
                       creationflags=NO_WINDOW, timeout=300)
    say("\n".join((p.stdout or "").splitlines()[-12:]))
    if p.returncode != 0:
        fail(f"{title} was built but did not start correctly (see setup.log)." + plain_path_hint(dest))
    return exe_tmp


# ------------------------------------------------------------------
def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--rom", action="append", default=[],
                    help="a game's MAME set: sams64.zip or sams64_2.zip (may be given twice)")
    ap.add_argument("--bios", help="the MAME hng64.zip (system ROMs); found next to --rom if not given")
    ap.add_argument("--dest", required=True, help="folder to install the games into")
    ap.add_argument("--game", action="append", choices=list(GAME_ROMS), help="build only this game (tests)")
    ap.add_argument("--clang", help="folder with x86_64-w64-mingw32-clang++.exe (default: PATH)")
    ap.add_argument("--n64recomp", help="folder with N64Recomp.exe and its recomp.h "
                                        "(default: third_party/N64Recomp in the source tree)")
    ap.add_argument("--jobs", type=int, default=0, help="parallel compiles (default: by CPU count and memory)")
    ap.add_argument("--keep-work", action="store_true", help="keep the intermediate files in <dest>/_build")
    ap.add_argument("--update", action="store_true",
                    help="use the ROM data already in <dest> too, and build only what this version hasn't built yet")
    a = ap.parse_args()

    t0 = time.time()
    dest = os.path.abspath(a.dest)
    clangxx = find_tool(a.clang, "x86_64-w64-mingw32-clang++.exe")
    if a.n64recomp:
        recomp_exe = find_tool(a.n64recomp, "N64Recomp.exe")
        recomp_h = os.path.join(a.n64recomp, "recomp.h")
    else:
        recomp_exe = os.path.join(SRC, "third_party", "N64Recomp", "build", "N64Recomp.exe")
        recomp_h = os.path.join(SRC, "third_party", "N64Recomp", "include", "recomp.h")
    if not clangxx or not recomp_exe or not os.path.isfile(recomp_exe) or not os.path.isfile(recomp_h):
        fail("Setup's files folder is incomplete (the compiler or the translator is missing). "
             "Unzip the whole Setup download again.")
    jobs = a.jobs or max(1, min(os.cpu_count() or 2, int(total_ram_gb() / 1.5)))   # up to ~1 GB per compile
    build = os.path.join(dest, SCRATCH)
    say(f"{product.PRODUCT} {product.VERSION_LABEL} build: rom={a.rom} bios={a.bios} dest={dest} clang={clangxx} "
        f"jobs={jobs} python={sys.executable}")

    progress(1, "Preparing")
    if not a.update:                             # (--update: the launcher's own folder, where RecompLauncher may put saves back)
        check_dest(dest)
    if a.update:
        # what is wanted: the games given (told by file name; a zip under another name is always read), and those there
        stamps = {g: source_stamp(g) for g in GAME_ROMS}
        have = [g for g in GAME_ROMS if os.path.isdir(os.path.join(dest, "roms", g))]
        new = [r for r in a.rom if not is_built(dest, os.path.basename(r).lower().removesuffix(".zip"),
                                                stamps.get(os.path.basename(r).lower().removesuffix(".zip")))]
        if have and not new and all(is_built(dest, g, stamps[g]) for g in have):
            progress(100, "Already built")
            for g in have:
                say(f"@@game {os.path.join(dest, product.GAMES[g][0])}|{product.GAMES[g][1]}")
            say(f"@@done {os.path.join(dest, product.GAMES[have[0]][0])}")
            return
    if not a.rom and not (a.update and have):
        fail("Choose at least one game's ROM set: MAME's sams64.zip or sams64_2.zip.")
    if os.path.isdir(build):
        shutil.rmtree(build)
    roms = os.path.join(build, "roms")
    os.makedirs(roms)
    open(os.path.join(build, SCRATCH_MARK), "w").close()
    if not a.keep_work:
        _cleanup.append(build)

    progress(2, "Checking your ROMs")
    paths, given = zips_to_read(a.rom, a.bios) if a.rom or a.bios else ([], 0)
    found, zips = open_sets(paths, given)
    if a.update and have:
        loose = LooseRoms(os.path.join(dest, "roms"))
        zips.append(loose)
        for info in loose.infolist():
            found.setdefault((info.file_size, info.CRC), (loose, info))
    games = pick_games(found, a.rom)
    if a.update:
        games = [g for g in games if not is_built(dest, g, stamps[g])]
    if a.game:
        games = [g for g in games if g in a.game]
    check_system(found, a.bios or next((p for p in paths if os.path.basename(p).lower() == "hng64.zip"), None))
    check_not_running(dest, games)
    say("games to build: " + ", ".join(games))
    unpack_sets(found, roms, games, 3, 10)
    for z in zips:
        z.close()

    tools = os.path.join(SRC, "tools")
    env = dict(os.environ, PYTHONPATH=tools)
    # the compiler's folder first on PATH: N64Recomp.exe needs its C++ runtime DLLs from there
    env["PATH"] = os.path.dirname(clangxx) + os.pathsep + os.path.dirname(recomp_exe) + os.pathsep + env.get("PATH", "")
    built = []
    step = 86 / max(1, len(games))
    for i, g in enumerate(games):
        built.append((g, build_game(g, build, roms, env, clangxx, recomp_exe, recomp_h, jobs, dest,
                                    10 + step * i, 10 + step * (i + 1))))

    progress(97, "Installing")
    exes = [(g, install(g, build, roms, exe_tmp, dest)) for g, exe_tmp in built]
    if not a.keep_work:
        shutil.rmtree(build, ignore_errors=True)
    say(f"built in {time.time() - t0:.0f} s")
    progress(100, "Done")
    if a.update:                                 # (what was already built counts as well)
        exes = [(g, e) for g in GAME_ROMS for e in [os.path.join(dest, product.GAMES[g][0])] if os.path.isfile(e)]
    for g, exe in exes:
        say(f"@@game {exe}|{product.GAMES[g][1]}")
    say(f"@@done {exes[0][1]}")


if __name__ == "__main__":
    try:
        main()
    except subprocess.TimeoutExpired:
        fail("A step took far too long and was stopped (see setup.log).")
    except OSError as e:                         # anything not handled where it happened
        say(traceback.format_exc())
        if e.errno == 28 or getattr(e, "winerror", 0) in (39, 112):
            fail("The disk is full. Setup needs about 2 GB free in the install folder while it works.")
        if isinstance(e, PermissionError):
            fail("Setup isn't allowed to write to the install folder. Choose a folder of your own, such as one "
                 "in Documents or on another drive.")
        fail(f"Setup couldn't write its files: {e.strerror or e} (see setup.log).")
    except Exception:
        say(traceback.format_exc())
        fail("Setup ran into a problem it didn't expect (see setup.log).")
