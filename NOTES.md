# Samurai Shodown 64 recomp: working notes

Static recompilation of SNK's Samurai Shodown 64 (`sams64`) and, later, Samurai Shodown 64: Warriors
Rage (`sams64_2`), both Hyper Neo Geo 64. The project starts from
[ReBuriki](https://github.com/QuietClubGames/ReBuriki), the Buriki One recomp for the same board.
Its working diary is kept in `docs/ReBuriki-NOTES.md`: most of what it says about the hardware applies
here unchanged.

Nothing made from the ROMs is committed: `work/`, `recomp/generated/` and the other generated files
are git-ignored. The ROM sets used are the MAME sets in `C:\dev\hng64` (`sams64.zip`, `sams64_2.zip`,
`hng64.zip`).

## Toolchain (2026-11-13, all in `third_party/`, checksums verified)

| Tool | Notes |
| --- | --- |
| `llvm-mingw-20261104-ucrt-x86_64` | clang++. Its `bin` must be on PATH to run N64Recomp too (libunwind/libc++ DLLs). |
| `N64Recomp` (commit 598ce20, the one ReBuriki uses) | Built with llvm-mingw. Needed `-DCMAKE_CXX_FLAGS="-include cstdlib"`: the bundled rabbitizer misses that include. |
| `ghidra_12.2_PUBLIC` + `jdk-25.0.5+8` | The launcher needs `JAVA_HOME` set to the JDK to start. `support/launch.properties` sets `JAVA_HOME_OVERRIDE` and moves Ghidra's settings and cache to `third_party/ghidra_home` (its OSGi cache couldn't be written under AppData). |

Build: `powershell -ExecutionPolicy Bypass -File tools\recomp_sams.ps1 [-Game sams64] [-Ghidra]`.
It builds the images, the symbols file, runs the kernel-function check, N64Recomp, the fix-ups, and
compiles the generated C. It does not link yet (the runtime still has Buriki One's addresses).

## Hardware: same board setup as Buriki One

MAME runs `sams64`, `sams64_2` and `buriki` with the same machine config (`hng64_fight`) and init
(`init_hng64_fght`), so ReBuriki's hardware layer (memory map, video, 3D, sound board, I/O MCU) should
carry over. The program ROMs load the same way (`ROM_LOAD32_WORD_SWAP` pairs, 8 MB per pair):
`tools/build_image_sams.py`.

## The loaders (2026-11-13)

Unlike Buriki One, whose header makes the BIOS copy 13 MB of program straight to RAM 0, both
Samurai Shodown games have the BIOS copy a 4 KB loader (header +0x50: source 0x04000200, dest 0,
0x400 words, entry 0x80001000). The loader tests RAM, copies the program's blocks out of the cart
(0xA4000000 + offset), writes the exception vectors at 0x0/0x80/0x180 (they jump to 0x80000800
through k0), clears BSS and calls main. No compression. The layouts are in `tools/games.py`.

| | Samurai Shodown 64 | Warriors Rage |
| --- | --- | --- |
| sp / gp | 0x80003FD0 / 0x8006CA90 | 0x80007FD0 / 0x802F7FD8 |
| Copies (cart offset -> RAM, size) | 0x500 -> 0x80000800, 0x500 (exception handler and small routines)<br>0xA00 -> 0x8006AA00, 0x4960 (small data)<br>0x5360 -> 0x800C0000, 0x9EB00 (code, 0x800C0000-0x8015EB00)<br>0xA3E60 -> 0x80180000, 0x148700 (data) | 0x510 -> 0x802F2B10, 0xB040 (small data)<br>0xB550 -> 0x80100000, 0xC7130 (code, then data) |
| 0x80000800 | Exception handler (copied); it calls the dispatcher at 0x800C0840 | A 20-byte trampoline the loader writes, jumping to 0x80100000 |
| BSS | 0x80004000, 0x669F4 bytes | 0x80200000, 0xF2B04 bytes |
| main | 0x800CEF50 (direct `jal`) | 0x8011D130 (through the pointer at 0x802FB220) |

## First recompile, Samurai Shodown 64 (2026-11-13): done

- Ghidra (`SeedAndExport.java`, seeded with main) found **2,212 functions** in 0x800C0000-0x80160000.
- The main code calls three routines in the block at 0x80000800 (0x80000B6C and 0x80000BD4, 22 calls
  each; 0x80000C3C), so that block is a second section, `.low` (9 functions; entry seeds in
  `tools/data/seeds_sams64_80000800.txt`). Warriors Rage calls nothing outside its code range.
- **Jump tables live in the data block** (e.g. 0x80287450). N64Recomp only reads a jump table from
  the section of the function that uses it, at the same offset as in RAM. So the `.text` image is RAM
  as the loader leaves it, from 0x800C0000 to the end of the last copy (0x802C8700), and only the
  functions come from the code range. `build_image_sams.py` writes that, plus the whole loaded RAM
  (`work/<game>_ram_80000000.bin`, for the runtime's boot later).
- **11 functions need hand-written versions** (`[patches] ignored` in `recomp/sams64.toml`):
  - `func_800C9F90`: write a TLB entry.
  - `func_800CA018`, `func_800CA03C`, `func_800CA124`: cache mode (Config), some with `cache` instructions.
  - `func_800CA09C`, `func_800CA0E0`: cache line flushes. `find_kernel_funcs.py` now also flags `cache`.
  - `func_80000800`: the exception handler (Cause/EPC, eret). The runtime delivers interrupts by calling
    the dispatcher itself, as in Buriki One; to be checked against 0x800C0840.
  - The same 4 BIOS services as Buriki One.
  - No cycle-counter (Count) reader, unlike Buriki One's random number generator.
- N64Recomp translated all **2,225** functions (17 MB of C, one note about an indirect tail call in
  `func_801129F4`). The 11 ignored ones are declared in `runtime/kernel_game.h`, generated from the
  config by `tools/make_kernel_decls.py`.
- The generated code uses `DMULT` (Buriki One never did) with unsigned lo/hi pointers, which C++
  rejects; `make_recomp_header.py` adds overloads for `DMULT` and `DDIV`.
- clang++ compiles all 23 generated files with no errors (2,214 functions).

## Next

1. Runtime boot for SS64: load `work/sams64_ram_80000000.bin`, clear BSS, set sp/gp/Status like the
   loader and BIOS, call `func_800CEF50`. Replace Buriki's addresses in the runtime (`kernel.cpp`, the
   interrupt dispatcher call in `hw.cpp`, `main.cpp`, netplay/savestate frame point, ROM file names).
2. Write the 11 kernel functions (most map onto Buriki's: TLB write, cache no-ops).
3. Link, boot headless, compare against MAME.

## Ideas for the end product

- **Warriors Rage debug mode.** MAME has it compiled out (`#if 0` in `hng64_v.cpp`, `screen_update`):
  during attract mode, write 0x02 to RAM 0x002F27C8 (0x802F27C8) to open the game's debug screen.
  Make it a menu option. Not yet tried.
