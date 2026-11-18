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

## Runtime boot, Samurai Shodown 64 (2026-11-13): boots to attract mode

Build and run (ROMs unpacked into `recomp/roms/sams64`, `recomp/roms/sams64_2` and `recomp/roms/hng64`, beside the
exes; git-ignored. Moved there from `roms/` at the top on 2026-11-16; the exes still look one folder up too):

    powershell -ExecutionPolicy Bypass -File tools\recomp_sams.ps1 -Game sams64
    recomp\sams64.exe --headless --no-sound --frames 3000 --dump-dir frames --dump-every 250

(The exe is linked with `-static`, so it needs only Windows' own DLLs. Until 2026-11-13 it needed
llvm-mingw's libc++ / libunwind DLLs, and started only with llvm-mingw's `bin` on PATH: "libc++.dll was
not found" when started any other way.)

**Result:** boots through the I/O board's "initializing sequence" screens, the HNG64 logo and the region
warning into the attract demo, where the 3D fighters fight. 3,000 frames with no errors; two runs give
the same RAM fingerprint (1,500 frames: B520BFCB9CED8275). Headless speed 220-400 fps.

### How the runtime is made per game
- `runtime/game.h`: a `GameInfo` (ROM file names and MAME load offsets for program, tiles, sprites,
  textures, polygon data, samples) and `game_irq_dispatch`. One `runtime/games/<game>.cpp` is built:
  `sams64.cpp`; `buriki.cpp` keeps ReBuriki's for reference. `hw.cpp`, `video.cpp`, `video3d.cpp` and
  `sound.cpp` load the ROMs from that table instead of Buriki's hard-coded names.
- Boot: `hw_boot` still does the BIOS's header DMA (for SS64: the 4 KB loader to RAM 0x1000), and
  `main.cpp` starts the function at the cart header's entry point (+0x5C). **The loader is recompiled**
  (section `.loader`, only its 3 functions; the rest of its 4 KB is data and another copy of the
  exception code, one word of which decodes as an invalid `dsrav $zero`), so it does its own copies,
  BSS clear and RAM test, then calls main.
- Interrupts: SS64 has no separate dispatcher. The exception handler at 0x80000800 reads the level at
  0x1F701104 (and keeps it at 0x80000478), counts nesting in bytes at 0x80000460 + level, acknowledges
  with two writes to 0x1F70111C, sets Status (EXL off, IE on) and calls the handler in the table at
  0x80000400 + level * 4. `games/sams64.cpp` does exactly that. (0x800C0840, which the handler jumps to for
  other exceptions, is the game's crash screen.)
- Buriki One's RAM-based extras (fight state, Silber, the operator settings on the pause menu) are off
  for SS64 (`GameInfo::buriki_extras`). Netplay and save states still have Buriki's frame point and
  haven't been tried.
- The kernel functions: TLB write (`func_800C9F90`, from a struct at a0), five cache no-ops, and the
  exception handler (fatal if ever entered directly). The BIOS ones stay in `kernel.cpp`.

### Fixed on the way
- **Texture ROM names.** MAME lists the same four texture chips four times (.1-.4, .5-.8, .9-.12,
  .13-.16, identical CRCs); the zip only has .13-.16, so SS64 loads those names.
- **Ghidra must see the code alone.** Run on the code-plus-data image (the section N64Recomp needs), it
  splits functions differently and N64Recomp then reports branches out of functions. `build_image_sams.py`
  writes `<game>_ghidra_<vram>.bin` (code range only) for Ghidra.
- **0x800C0000** is an empty function (`jr ra`) only reached through the handler table at 0x80000460, so
  Ghidra missed it: seeded in `tools/data/extra_functions_sams64.txt`. A scan of `lui`/`addiu` address
  pairs found no other code address that isn't a function start.
- **An indirect jump N64Recomp doesn't recognise.** `func_801129F4` loops over a 13-entry table
  (`lw v0,0(s3); jr v0`, s3 stepping 4 bytes through 0x802A43F0); N64Recomp made it a call, which fails
  because the targets (0x80112A80, 0x80112AA0, 0x80112AAC) are inside the function. `fix_generated.py`
  now rewrites jumps listed in `tools/data/indirect_jumps_<game>.txt` into a switch with labels at the
  targets. It was the only "indirect tail call" N64Recomp reported.

## Colours, compared with MAME (2026-11-13): attract mode now matches MAME

**Symptom:** the 3D was flat grey, the HNG64 logo grey, the title screen empty, no stage backgrounds.
**Cause:** the vblank status word (tcram 0x48) read 1 in vblank; MAME's VBLANK port drives all 32
bits (0xFFFFFFFF). SS64's palette upload checks the low half for 0xFFFF and stopped forever.

How it was found (palette RAM was empty, so the 3D palette was only its lighting ramp: grey):
- The palettes are stored as-is in the program ROM (around cart +F7C000). The game keeps 256 palette
  records at 0x80013190 (0x5C bytes each: flags at +0, cart pointer at +0x14, colours at +0x1C),
  dirty bits at 0x80013150, a staging area at 0x8001BDB8 (1 KB per bank).
- `func_800C6070` processes pending records (via `func_800C6160`) only when the request flag at
  0x8001CDC0 is set and the "upload in progress" value at 0x8001CDC2 is 0.
- `func_800C52C4`, the upload, copies pending 1 KB banks to palette RAM (0xC0200000) and, before each,
  checks the halfword at tcram + 0x4A (= [gp+0xEB8] + 0x4A) for 0xFFFF; otherwise it saves its place
  in 0x8001CDC2 and returns. It never got past bank 4, so nothing else was processed after it.

Also added on the way, following MAME: the **raster interrupt** (irq level 1). Writes to 0x1F70100C fill
two position slots in turn; level 1 fires on line slot[0] + 8 when that is before line 224 (power-on
0xFFFFFFFF gives line 7, so it fires every frame, as in MAME). ReBuriki didn't generate it. It is not
what fixed the colours, but SS64 installs a handler for it (0x800C041C) and MAME delivers it.

Result: logo, "presented by", title, the demo fights with textured fighters and backgrounds, and the
"how to play" screens all match MAME 0.289's snapshots (the tutorial's intermittent greyscale is the
game's own, as on hardware). Deterministic: 1,500 frames, RAM fingerprint B65099E28FE37800.
The title says "Samurai Spirits" because headless runs use the Japanese BIOS.

### Comparing with MAME
- MAME 0.289 is in `third_party/mame0289` (official build, SHA-256 checked). 0.280 and 0.289 show the
  same attract mode. Runs are kept out of the player's own MAME setup with `-noreadconfig` and every
  directory pointed into `work/mame289`:

      set SNAP_LAST=3000 & set SNAP_EVERY=50 & set SNAP_PAL=700 & set SNAP_RAM=700 & set SNAP_OUT=C:\dev\sams64\work\mame289
      third_party\mame0289\mame.exe sams64 -noreadconfig -rompath C:\dev\hng64 -homepath work\mame289
        -cfg_directory work\mame289\cfg -nvram_directory work\mame289\nvram -snapshot_directory work\mame289\snap
        -state_directory work\mame289\sta -diff_directory work\mame289\diff -input_directory work\mame289\inp
        -comment_directory work\mame289\comments -video none -sound none -nothrottle -skip_gameinfo
        -autoboot_script work\mame289\snap.lua

  `snap.lua` (in `work/`, not committed) saves snapshots, palette RAM and main RAM on chosen frames.
- MAME's boot is about 50 frames ahead of the recomp's (it runs the BIOS self-tests the recomp skips):
  match screens by content.
- `tools/contact_png.py` puts PNG/BMP frames side by side without extra Python packages.

### Diagnostics added (environment variables, all off by default)
| Variable | What it does |
| --- | --- |
| `SAMS_PALDUMP=dir:f1,f2` | Palette RAM to `dir/pal_NNNNN.bin` (big-endian, same layout as the MAME script) |
| `SAMS_3DSTATS=1` | Flat / textured polygons, texels set / clear, texture pages (every 250 frames) |
| `SAMS_TRACE_PALCART=1` | After frame 300: cart reads per 64 KB block and function, non-zero palette writes per function |
| `SAMS_COUNT_FUNCS=func_X,func_Y` | How often those functions were entered |
| `BURIKI_SPRITES=f1,...` | (ReBuriki's) now also prints non-zero words per 4 KB of sprite RAM |

## Controls (2026-11-13): coin, start and a fight work

ReBuriki's I/O board (the real TMP87PH40AN firmware on its TLCS-870 core) and input mapping work for
SS64 unchanged. This script, headless, goes from the title through character select and the mode
screen into a fight against the computer (round won, round 2 starts by frame 3,600):

    --input-script "1300=coin1;1306=;1400=p1start;1406=;1700=p1b1;1706=;1900=p1b1;1906=;2100=p1b1;2106=;2300=p1b1;2306="

Adding `;2600=p1right;2780=;2800=p1left;2900=` walks player 1 right into the opponent and back again,
so directions work too. Each step holds exactly the listed controls from that frame on (`input.cpp`).
Not yet checked: player 2, the other buttons' moves, the Test menu.

## Sound, compared with MAME (2026-11-13): works, matches in timing, level and pitch

ReBuriki's sound board (V53A sound CPU running the game's own driver, L7A1045 at 44.1 kHz, front
stereo pair only) works for SS64 unchanged: 115 notes started in 3,000 frames of attract mode.

Compared with MAME 0.289 run with `-bios japan` (the recomp's headless BIOS; MAME's default is
"export", whose boot skips the region warning and so runs about 7 s ahead) and `-wavwrite`:
- **Timing:** the loudness over time correlates 0.963 once shifted by 2 s (MAME's BIOS self-test).
- **Level:** the same (about 1,550 RMS per channel in the same music). MAME's WAV has 4 channels;
  the last two are silent in this game.
- **Pitch:** the spectral peaks line up (161/158, 194/199, 382/381, 404/404, 818/814 Hz).
- **Difference:** MAME has ~7% of its energy above 10 kHz, the recomp ~0.1%. Most likely how each
  steps / interpolates the low-rate samples and resamples the output, not something the game does.
  Which is nearer the board needs a hardware recording.
- Known gap (from ReBuriki): the chip's echo effect isn't emulated (nor in MAME).

`tools/wav_compare.py a.wav b.wav` does this comparison (any channel count and rate; envelope
alignment, per-second level and zero-crossing rate). Recordings go in `work/`.

## Window run (2026-11-13): Direct3D 11 and the HD renderer work

`recomp\sams64.exe` with no options opens the window (D3D11 on the RTX 5070, flip-discard swap chain,
enhanced graphics on by default) with sound. A muted, unthrottled check run with the fight script and
`--shot-every 300 --shot-dir shots_win` reached 3,000 frames: start-up, the US BIOS's parental
advisory (a window uses the menu's region setting, US by default), character select and the fight all
draw correctly, with the 3D fighters at window resolution, textured and shadowed, under the 2D HUD.
Not yet checked: the pause menu's pages for this game (several are Buriki's: Silber, Rules), widescreen
on SS64's stages, netplay and save states.

## Floor gap (2026-11-13): fixed

**Symptom** (seen by the user in a window, then in the software picture too): in fights the 3D floor
stopped a few dozen lines above the bottom of the screen, showing what's behind it.
**Cause:** ReBuriki deviates from MAME for 3D projection windows (packet words 10-13) other than exactly
+-256 x +-224: it projects at the full-screen scale and draws only inside the window, which is right
for Buriki's "how to play" monitor (a small window). SS64's fight camera sends a full-size window
(512 x 448) shifted vertically as the camera moves (e.g. top 0x100, bottom -0xC0), so the bottom
~32 lines were never drawn.
**Fix** (`video3d.cpp`, `setCameraProjectionMatrix`): only windows smaller than the screen get the
viewport treatment; a full-size window, shifted or not, uses the packet's edges for the projection as
MAME does, and nothing is clipped. Picture only: the attract-mode RAM fingerprint is unchanged
(3,000 frames: AEA96BFD898AFBC4).

## Pause menu and controls for SS64 (2026-11-13)

Games other than Buriki One (`GameInfo::buriki_extras` false; the front end asks `fe_game_buriki()`) get:
- **Pages:** Display, Audio, Controls, Game, System (`menu.cpp`: `k_sections_std`). Rules (Buriki's
  operator settings) is gone; Online is left out until netplay is checked on SS64 (netplay.cpp still
  finds a frame by Buriki's stack pointer). Pages are looked up by name (`ui_menu_page_index`), also
  for `--menu-test`.
- **Game page:** Language / region, restart to apply, save memory. (Free play, difficulty and the rest
  are in the arcade's own operator menu, System page or F2, until SS64's save-memory layout is found.)
- **Controls:** the arcade's stick and four buttons go straight to the board (`fe_input.cpp`,
  `std_controls()`). ReBuriki's split of L/R into "step" in fights and "select" elsewhere relied on
  Buriki's fight flag, which other games don't have: with it, SS64's button 4 was not on the pad at
  all. One ready-made scheme, Standard (D-pad / left stick = stick; pad A B X Y = arcade A B C D, the
  Neo Geo order; keyboard Z X C V), plus Custom. `controls.ini` says `standard` / `custom`.
- The heading shows the game's title, and the window title too. The menu's portrait picture is off:
  its recipes are Buriki's sprites, which drew noise from SS64's ROMs. (A player's own picture file
  still works.) Real SS64 art is a later job.

## Frame rate (2026-11-13): the game runs at 30

In a fight every other frame is identical, and main RAM changes ~2,200-2,600 words on alternate
vblanks against ~70 (counters, input) in between: SS64 updates and draws at half the board's
59.43 Hz. 60 fps would need frames the game never makes: interpolating the 3D between two game
frames in the HD renderer (adds one game frame of delay, and needs the polygons matched between
frames), or extrapolating (no delay, more artefacts). The 2D would stay at 30. Not started.

## Display proportions (user requirement)

The 512x448 picture is for a 4:3 monitor and must keep 4:3 proportions (not square pixels) in a window,
in full screen and with widescreen. `picture_rect()` (`fe_internal.h`) does this for Arcade 4:3, the
whole-number scale (448-line multiples, width = height * 4/3) and widescreen's 4:3 area; only
"Stretch to fill" distorts, by choice. Widescreen work must give the extra 3D width the same
horizontal scale as the 4:3 area.

## Widescreen (2026-11-13): works on SS64's stages

Display > Picture shape > Widescreen. Stage scenes (fights, the pre-fight intro, the demo fight and the
tutorial) fill the window, up to 21:9; the title, select, versus, continue and warning screens stay
4:3 in the middle. The HUD stays where the arcade put it. Checked in a 16:9 window through a whole
game (select, intro, two rounds, continue): the 2D stage backgrounds and the 3D floor carry on into
the margins without repeats or seams, and the proportions match the 4:3 area (the HD renderer widens
the 3D target by output / (4/3) and divides x by the same factor).

- **When:** ReBuriki goes wide when a perspective-floor tilemap is on screen; SS64's floor is 3D, so
  it never would. SS64 uses a RAM byte instead (`GameInfo::stage_flag_ram`), found by comparing RAM
  over labelled screens and confirmed frame by frame through a lost game and back to attract mode:
  **0x8000DF28** is 0 on the title, select, continue, warning and white screens; 3 in a player's
  fight, 2 in the demo and tutorial, 5 at a round's end. It drops to 0 for 6 frames between rounds,
  so the picture only goes back to 4:3 after 30 frames at 0 (`video.cpp`).
  (Rejected on the way: 0x800041C2 stays 1 after the first stage, it means "stage system started";
  0x800041C9 is 1 in a player's game, 3 in attract mode.)
- **HUD at the screen edges** ("Widescreen display") is laid out for Buriki's fight display: hidden
  and off for other games.
- The full-size shifted 3D window (see "Floor gap") passes the renderer's full-screen-window test.

## Culling in widescreen (2026-11-13): found, not fixed yet

**Symptom** (user): in widescreen, pieces of the 3D floor are missing in the margins (seen on the right
of the autumn stage).
**Cause: the game.** The renderer keeps every polygon it is sent out to 4x the screen width (the wide copy
is made before the 4:3 clip). But the game only sends the models in its own 4:3 view: in fights, per 250
frames, ~3,300 model blocks cross the 4:3 edge and only 100-450 lie wholly outside it (`SAMS_3DSTATS` now
also counts blocks inside / across the edge / outside).

What sets the game's view:
- `func_800C1014(left, top)`, called with -256 / 224 at the start of each scene (9 call sites), saves
  them at 0x8000DF74 / 0x8000DF78, then `func_800C13E4` writes left*32 / top*32 as halfwords to
  [gp+0xEBC] + 8 / + 0xA, and `func_800C2D08` builds the projection window at [gp+0xF24] + 0x4050
  (right = left + [0x8000DF5C], left, top, bottom = top - [0x8000DF60]): packet words 10-13.
  Writing 0x8000DF74 or the window copy in RAM afterwards changes nothing: they are read only then.
- A hook at the start of `func_800C1014` ([[patches.hook]] in `recomp/sams64.toml`, `game_view_hook` in
  `games/sams64.cpp`) can widen the left edge. With x1.5 the game sends 1,000-1,650 blocks wholly
  outside per 250 frames (the margins fill), and `video3d.cpp` divides the packets' edges back
  (`game_view_widen`). **But it also changes the game:** the camera frames the fight as if the screen were
  wider (fighters further apart) and some of the logo's fly-in letters go missing. So it is only an
  experiment, `SAMS_VIEW_WIDEN=factor`; off, the build is unchanged (attract fingerprint AEA96BFD898AFBC4).
- The four functions that send polygon blocks (`func_800C2E04`, `2E78`, `2EC0`, `2F24`, all calling the
  display-list writer `func_800C33E4`) are thin wrappers: the "skip this model" test is further up, in the
  object drawing code. Nothing reads the window fields 0x4050-0x4056 by offset (it's copied as a block).

**The fix to make:** find that per-model test and widen only it (the camera and gameplay keep the arcade's
view). **Apply the same to Warriors Rage** when it gets here (same engine family: check for the same
`func_800C1014`-style view setter and the same test).

## Arranged soundtrack (2026-11-13): works

Put music files in a `music` folder next to the game, named by song number in two hex digits:
`05.mp3`, `0A.flac`, ... (any format Windows' Media Foundation decodes: MP3, WAV, FLAC, AAC / M4A,
WMA). Songs with a file play the file, looping; songs without play the game's own. Audio page:
"Arranged soundtrack" (on by default; does nothing without files) and "Arranged music volume" (60).

**How the game asks for music.** Every request to the sound board is a 32-bit write to 0x68000000 (the
request in the upper half, always 0x00C0 in the lower) and a 1 to 0x68000008 (the V53's IRQ5).
`BURIKI_LOGCMD=1` lists them. By type (the high byte):
- `01 NN`: **play song NN**. Dropping these (`SAMS_DROP_SNDCMD=01`, a test option) loses the music bed
  but keeps the effects and voices (580 notes started in a game -> 54), and the game's RAM stays the
  same: the game doesn't depend on its music.
- `00 8x`: fade the music out (after the coin, at scene changes). `00 00` (twice in a fight) is not a
  stop: the music carries on.
- `20`-`25`: effects and voices; `30`-`33` (`80` / `5B` pairs at scene starts): set-up of some kind.
- Songs seen so far: `05` character select, `02` the autumn stage, `18` `19` `22` after losing
  (continue, game over) and in attract mode. The log names each song once
  (`[music] song NN: no file ...`), which is how to find the rest.

**How it plays** (`runtime/music.cpp`, hooked in `sound.cpp`): when a file stands in for song NN, the
request the sound CPU gets becomes `00 81`, so the board fades out what it was playing and keeps its
effects. The file is decoded once, on its own thread (16-bit stereo; anything not 44.1 kHz stereo is
converted), kept in memory, and mixed into each frame's sound before it's output, so it pauses with
the game and is in `--wav` recordings. The game's `00 8x` fades the file over 1.5 s.
Checked headless with two test tones (22.05 kHz mono WAVs, so the conversion path ran): the select
screen played the 05 tone, the stage the 02 tone, looping, and the RAM fingerprint matched a normal run.
**Not checked yet:** real MP3 / FLAC files, how the fades sound, a window run, the level against the
game's own sound. Online play would need the songs identical on both PCs (Online is hidden for SS64).
`SAMS_MUSIC_DIR` points at another folder (tests).

## Operator settings in the pause menu (2026-11-13): done

The game's own soft-dip settings (Test menu > GAME OPTION and COIN/CREDIT SETTING) are in the pause menu:
Free play on the Game page, the rest on a Rules page. Found by driving the Test menu with the input
script (`test`; Up/Down choose a row, **A cycles its value**; Right does nothing) and dumping the save
memory after each press (`BURIKI_RAMDUMP` now also writes `nv_NNNNN.bin`, the 16 KB save memory):

| Setting | Save memory | Values (0, 1, ...) |
| --- | --- | --- |
| Free play | +2047 | Off, On |
| Difficulty | +2053 | Easy, Normal, Hard, Hardest |
| Continue | +205B | Off, On |
| Credit display | +205F | Off, On |
| Match count (CPU) | +204B | 1-5 rounds |
| Match count (VS) | +204F | 1-5 rounds |
| 1 coin VS | +203F | Off, On |
| VS mode | +203B | Off, On |
| Violence | +2057 | Level 1-3 |
| Demo sound | +206B | Off, On |
| (Language) | +2063 and +2067 | Japanese / English: left out (the region's BIOS sets it) |

- **The game reads them straight from the save memory** (unlike Buriki One, which copies them to RAM at
  power on): no RAM byte followed them while the Test menu changed them, and switching "Credit display"
  off in the save memory alone (`BURIKI_POKE=...:1F80205F=00`) removed the credit count from the next
  screens. So the pause menu writes the save memory only; a change applies from the game's next screen
  or fight.
- Code: `GameSetting` table per game (`game.h`; SS64's in `games/sams64.cpp`), `fe_setting_*` in
  `fe_menu_host.cpp`, and the standard menu builds its Game / Rules rows from it (`menu.cpp`).
- Checked: the pages show the same values as the Test menu, and changing Difficulty in the pause menu
  showed HARD in the Test menu afterwards (`--test-keys`).

## Jukebox (2026-11-13): first version

System page > **Jukebox** (or `--jukebox`) restarts into it; System > "Back to the game" restarts for play.
The game still boots (it uploads its sound driver to the board), but from frame 700 its own requests to
the board are ignored (`sound_block_game_requests`), its picture is hidden, and the menu becomes the
jukebox: always open, not pausing the game (the board only plays while the emulation runs). Pages:
SONGS, SOUNDS (effects and voices), SYSTEM (Stop, Back to the game, Quit). Enter plays the row's request
through `sound_request` (`sound_inject_command`, the same latch + IRQ5 path as the game); a song with an
arranged file plays the file.

**tracks.ini** (next to the game, UTF-8): one section per sound by its request code, `[song NN]`
(request 01 NN) or `[effect TT NN]`, each with `en =` and `ja =`, for the player to fill in. The jukebox
shows the running region's language first (Japanese BIOS: `ja`), then the other, then the code. The
starter (codes only, no names) is `tools/data/tracks_sams64.ini`; the build copies it to
`recomp/tracks.ini` when there is none (never over one that's filled in; `recomp/tracks.ini` is
git-ignored). Arranged files may be named from it: `05 Character Select.mp3` (the code, then a space,
`-`, `_` or `.`).

**The scan** (`--jukebox-scan FILE`, headless, ~10 min) sends every code (01 00-FF, 20-25 00-FF), listens
to the board's output (RMS and a coarse loudness fingerprint, `sound_measure_*`) and writes FILE, keeping
names already in it. Result: **38 songs** (00-27, not 03 or 0B; 04 07 08 0E start only 1-2 notes, maybe
short stings) and **1,432 effect / voice codes**. Counting notes alone doesn't work for effects (every
code starts exactly one), and nearly every code is audible; the fingerprint only matched 4 duplicates.
So the SOUNDS list is long and surely holds variants of the same sounds: a better duplicate test (or the
driver's own tables) would shorten it.

Checked (window, muted, `--test-keys`, `--wav`): the pages show the codes, Enter on song 00 and then 02
played them. A song alone measures ~200-500 RMS, under the in-game figures, but those included effects
and voices; sending the stage set-up requests (30/32/33 with 80 / 5B) first changed nothing, so it isn't
that. Not checked: how it sounds, Japanese names in the menu font, a controller.

## Quick starts (2026-11-16): skip the start-up, jukebox, straight into the viewer

True save states can't skip the start-up: the recompiled game runs on the host's stack, so a state only loads
where the code was when it was taken (savestate.h). Instead the start-up runs **unseen**: `video_set_turbo`
(video.cpp) skips building and showing the picture and the frame pacing up to a frame (the vblank's 3D clear
still happens; `fe_turbo_tick` keeps the window answering every 20 frames with a "Starting..." card; sound is
paused meanwhile). Only with a window, and never with --test-keys, --menu-test or an --input-script, so tests and
headless runs are unchanged (SS64's fingerprint too).
- "Skip the start-up" (System page, settings.ini `skip_startup`, on by default): to `GameInfo::boot_frames`, SS64
  1350 (just before PRESENTED BY), WR 1200 (before the HNG64 logo). SS64: 23.4 s to 2.7 s.
- Jukebox mode always runs to the board being the jukebox's (frame 760, `jukebox_ready_frame`): 2.2 s.
- `--start-viewer` (`GameInfo::start_viewer`): scripted inputs (`input_schedule_press` / `input_schedule_call`,
  input.cpp, on top of the player's own controls) up to the viewer, run unseen. WR: the debug menu, GUSO TOOL >
  MOTION > DISP on (5.5 s). SS64: the viewer switch on (off again at exit), a coin, Start, the select screens,
  the first fight with SEQUENCE DATA CHECK MODE (6.6 s). Checked in a window.

## SS64 debug menu, animation viewer and the bosses (2026-11-16): research

- **Debug menu.** SS64 has the developers' SYSTEM MENU too (SOFT DIP, DEBUG DIP1-8, LEVER TEST, CROSS
  HATCH, SPECIAL LEVER LIST). Its trigger, func_800D0B50, is Warriors Rage's, but the release build skips it
  with a constant (`lui v0,0; addiu v0,1; bne`), not a cart word. It returns 1 when a button combination is
  held, with [gp-0x2698] = 0 (the SYSTEM MENU) or 1 (the Test menu); its caller (0x800D0600) opens debug
  mode when it returns 1 or the Test switch request [gp-0x27B0] (0x8006A2E0) is set. The runtime now has its
  own func_800D0B50 (sams64.cpp; listed as ignored in sams64.toml) that behaves the same and can return 1
  once with [gp-0x2698] = 0: env `SAMS_DEBUG_AT=frame` opens the SYSTEM MENU in tests. In the menu, player 1's Up/Down move,
  **player 2's A** enters, and **player 2's C** returns to the game (cleanly, unlike WR). The replacement keeps
  the generated code's time points (TRACE_ENTRY, two HW_LABEL_TICKs, TRACE_RETURN): without them the 3,000-frame
  fingerprint changed.
- **Debug DIP switches live in the save memory**: [gp+0x1290] = 0xBF802000, DIP 1-8 at +0x2010..+0x2017
  (the menu edits a copy at 0x8006A41F..). Useful ones:
  - DIP 2 (+0x2011): bit 0x01 PLAYER1 COM, 0x02 PLAYER2 COM (flipped: that side takes its player's controls
    even in a one-player game), 0x80 SEQ TOOL.
  - DIP 3 (+0x2012): bits 0x18 COM CHARA: 1 Gandara, 2 Yuga, 3 Deku (the computer's opponent, on its own stage).
  - DIP 6 (+0x2015): BOSS, ENDING, PRACTICE, EXTRA ... (not tried).
- **Animation viewer**: "SEQUENCE DATA CHECK MODE" (func_8015699C), on in fights when DIP 2 bit 0x80 is set
  (BURIKI_POKE=...:1F802011=80). Controls on screen: A play, B pause, C stop, Up/Down character, Left/Right
  sequence (+D: 10), Start sequence/action mode. Its character list: COMMON, HAOHMARU .. RIMURURU, YUGA,
  GANDARA, KUROKO, DEKU(M), DEKU(F) (names at cart +1DDC80).
- **Character ids**: 00-0A as the list, 0B Yuga, 0C Gandara, **0D Deku (male), 0E Dekuina (Deku female)**
  (seen in their fights' name cards, 木偶♂ / 木偶♀; the viewer's list is not in id order). The fight's ids: 0x8006A31F (player 1) / 0x8006A323 (player 2); the computer's opponent is
  written at 0x8006A50B first (with 0x20 set for a computer player, e.g. 21). Player 1's own pick is kept
  elsewhere: poking 0E at 0x8006A507 or 0x8006A31F changed nothing (still Haohmaru).
- **Deku playable (player 2 side)**: COM CHARA = Deku (+0x2012 = 18) with PLAYER2 COM flipped (+0x2011 = 02):
  in a one-player game the opponent is Deku, driven by player 2's controls (checked: it walks with player 2's
  stick and attacks only on player 2's buttons; with the bit off, the computer's Deku attacks at once). The
  same works for Gandara and Yuga. Only one Deku figure was seen in the fight's first round.
- **Pause menu, Game page (SS64)**: "Open / Close the debug menu" (`GameInfo::debug_menu_request`: asks the
  trigger; Close presses player 2's C, `debug_close_player/button`, `input_press`; the menu notices the game
  leaving it through the debug-mode byte 0x8006A387, `debug_mode_ram`), "Animation viewer (in fights)"
  (`viewer_nv/viewer_bit` = DIP 2's SEQ TOOL, kept in the save memory until turned off), and "Player 2 plays
  as" Gandara / Yuga / Deku (`frame_hook` ss_frame sets COM CHARA and PLAYER2 COM every frame while picked,
  clears them on "As chosen" and at exit; `extra_chars_sides` = 2 hides player 1's row). Checked in a window:
  Deku as the opponent under player 2's controls, the viewer over a fight, the debug menu opened and closed.
- **Deku or Dekuina** (user: "which you face prior to Yuga is down to criteria that are not known"): the
  one-player opponents come from a table at 0x802A4D18 (func_800D5730), indexed by a route ([gp-0x2638],
  0x8006A458; 6 routes, 10 stages of 4 bytes: opponent id, a second value) and the stage ([gp-0x25D0]). Stage
  index 8, the fight before Yuga: 0D Deku on routes 0, 2, 3 and 5, 0E Dekuina on routes 1 and 4; stage 9 is
  Yuga on all. The route is **random**, picked when a game starts (func_8010C490, and func_800D8840:
  func_80122BC0's table-driven random byte, mod 6), so Dekuina comes one game in three. Debug DIP 6's BOSS
  switch sets route 0 or 1 by a held button (func_8010EFBC). COM CHARA = 3 only sets stage 8, so it gives the
  route's Deku. "Player 2 plays as" now has Deku and Dekuina separately: COM CHARA 3 with the route held at 0
  or 1 while picked (checked in a window: each comes up as picked, under player 2's controls).
- **One controller (2026-11-17, user: "completely unresponsive")**: the developers' tools read **player 2's**
  controls (the viewer: player 2's Up/Down changed CHARACTER, player 1's did nothing; the debug menu: player 2's
  A enters, C returns). Now, while the debug menu is up (0x8006A387) or a fight runs with the viewer switch on,
  player 1's directions and buttons (not Start or coin) also drive player 2 (`GameInfo::p1_drives_p2`,
  input.cpp). Checked headless with player 1 alone: the menu's Down / A (enters DEBUG DIP 1) / C, the viewer's
  Up (CHARACTER HAOHMARU) and Right (SEQUENCE 001).
- **Blank screen**: `GameInfo::debug_view` (video.cpp): the debug menu shows only tilemap 0 (its text; found by
  hiding layers with BURIKI_HIDE_TM) on the backdrop, no sprites, no 3D; the viewer shows tilemap 0 and the 3D
  layer, no sprites (HUD) or 2D background. SS64's stages are 3D models, so the viewer still shows the stage's
  trees and floor with the fighters (separating them would mean telling the stage's polygons from the
  characters'). 3,000-frame fingerprint unchanged.
- **Into Warriors Rage**: WR's program has no DEKU name anywhere (its character table ends 20-23 Asura /
  Taizan) and, presumably, no Deku model, textures or move data in its ROMs. Bringing them over means
  converting SS64's polygon, texture and sequence data into WR's formats and adding WR table entries
  (select, moves, AI, voices): a large reverse-engineering project, not a setting.

## Warriors Rage (2026-11-14): builds, boots, runs the attract mode like MAME

Same engine as SS64. Its kernel functions are SS64's word for word at other addresses, so the shared
pieces moved to `recomp/runtime/games/sams_common.h` (interrupt dispatch, TLB write, the crash path and the
view-widening experiment). `games/sams64.cpp` and `games/sams64_2.cpp` map their own addresses onto it.
SS64's 3,000-frame fingerprint (AEA96BFD898AFBC4) is unchanged by the move.

| | SS64 | Warriors Rage |
|---|---|---|
| exception handler | 0x80000800 (low block) | 0x80100000 (first function of the code) |
| TLB write | 0x800C9F90 | 0x80107A30 |
| cache functions | 0x800CA018/03C/09C/0E0/124 | 0x80107AB8/ADC/B3C/B80/BC4 |
| crash screen | 0x800C0840 | 0x80100D3C (ignored: reads FCR0 with `cfc1 $0`) |

Problems on the way:
- `cfc1 $a1, $0` in the crash screen: N64Recomp can't translate it. The function is replaced by a fatal error
  that prints what the screen would show.
- Ghidra took the data after the last function (0x8019ECF4: a table) for code with a `sync` in it. The code
  range in `tools/games.py` now ends at 0x8019ECF0, and make_symbols drops anything past it.
- `lwu` (zero-extended word load) appears only in this game: `MEM_WU` added to
  `runtime/recomp_mem_section.txt`.
- Table jumps: none needed rewriting (fix_generated found 0).

Booted headless for 3,000 frames with no fatal error: BIOS tests, the warning text, the HNG64 logo,
"INSERT COIN", the bubbles, the title and the character intros. MAME 0.289 (`-bios japan`) shows the same
screens, about 250 frames later, including the portraits drawn in strips during the character intros.

### Debug menu: works
MAME's compiled-out code writes 02 to RAM 0x802F27C8 in the attract mode. In the recomp it opens the
developers' SYSTEM MENU at once (`BURIKI_POKE=1500-1500:802F27C8=02`): DEBUG DIP 1-16 (some labelled for
SYSTEM, AI-1 to AI-4, DEMO, DEMO-A, CHANGE CHR/MAIN), SPECIAL LEVER LIST, GUSO TOOL, TASK DISPLAY. "C =
RETURN GAME". It is an option now: `GameInfo::debug_menu_ram`, offered as "Open the debug menu" on the pause
menu's Game page when the game has one (not online, not in the jukebox). The menu's text is in
`work/wr_debug_menu.txt` (not committed).

Checked with scripted input (2026-11-15): Up / Down move the cursor, A opens an entry (DEBUG DIP 3 is a page
of switches such as SPRITE DISP / NONDISP; A flips one), B goes back to the SYSTEM MENU. But nothing returns
to the game: not C, D, Start, Service or player 2's C, and the word stays 02. The game's code only ever
clears it (gp-0x5810) in its general reset. Writing 00 resumes the attract mode but leaves the menu's text
on screen; writing 01 freezes it. So the pause menu now has "Close the debug menu" (in place of "Open" while
it is up): the tilemap memory (0x20100000, 512 KB) is copied on opening, the game draws nothing else while
the menu is up, so on closing every word that differs is the menu's text and is put back (about 400
words), then the word is set to 0. Checked in a window: open, close, the attract mode carries on clean.
**SPECIAL LEVER LIST rebooted the board** (user report: "a crash in the debug menu"): the other 18 entries
were opened one by one headless without trouble; this one jumps to the BIOS reset (func_801030EC writes 3
to 0xBF700004 and calls [gp+0x33DC] = 0xBFC00000), which the recomp turns into a relaunch. Its handler
(func_8011FE88) does that when func_8015C4E0 returns non-zero, and that function returns the cart's word at
0x180, which is **1 on the release cart**. The same word turns off the game's own button combination for
the menu (below) and is read by the crash screen: it tells the release board from the developers'. While
the pause menu has the debug menu open, the cart word now reads 0 (put back on closing, or when the game
leaves the menu itself, checked every frame: `fe_debug_menu_frame`). Then SPECIAL LEVER LIST restarts the
game's start-up sequence (warning, logo, attract mode) without a reboot; no list appeared on screen. It may
list the special moves' inputs in fights; not checked. (A reboot's relaunch now prints the recently entered
functions and the host address of the jump in the log.)
The game also has its own way in (0x8011F838): with [gp+0x4788]+0xA0 & 0x300 set and +0xA2 & 0xF0 = 0x40
it sets the word to 2 (0xC0: 1). Which buttons those bits are hasn't been worked out.

### Jukebox: scanned
`--jukebox-scan` (about 25 minutes headless) found 24 songs (01 00-1B, none above) and 1,534 effects and
voices: `tools/data/tracks_sams64_2.ini`, copied to `recomp/tracks_sams64_2.ini` by the build when missing.
Arranged files for this game go in `music_sams64_2\`.

### Debug menu: model viewer fixed, background colour
User report: GUSO TOOL > MOTION, DISP on, then changing CHARA or MAIN crashed (fine in MAME). The entries
are chosen with A, changed with Left / Right, and B or C goes back to moving up and down. The crash was
"indirect call to 8010FBCC" (CHARA) / "8010FBDC" (MAIN): func_8010FB38 and func_8010F018 jump through tables
with a register that walks them ("lw v0,0(s6); jr v0"), which N64Recomp reported only as "Indirect tail
call". `tools/data/indirect_jumps_sams64_2.txt` lists both (fix_generated rewrites them into switches), as
SS64's func_801129F4. Checked: CHARA goes Haohmaru, Genjuro, Galford, Hanma; MAIN steps the animations.
The picture's empty background (palette 0 or black, video.cpp screen_update) can be any colour while the
debug menu is open: Game page "Debug menu background" (Black / Green / Magenta / Blue / White / Custom) and
"Background colour (RRGGBB)", settings.ini `debug_background`. Checked in both renderers.

### Bosses as players: Gandara and Yuga
The user's character list (from the debug menu's model viewer) is in `tools/data/movelist_sams64_2.ini`:
00-0A Slash, 0B Yuga (first form), 0C Gandara, 0D-0F support characters (Poppy, Shikuruu, Mamahaha),
10-1A Bust (16 Enja Kazuki, 17 Suija Sogetsu), 1B / 1C Yuga's second and third forms, 1D / 1E special
Nakoruru, 1F Mamahaha again, 20 / 21 Asura / Taizan, 22 / 23 their Bust versions. `wr_character` maps each
to its Slash id for the themes (so 22 / 23 get Asura's and Taizan's songs).
- The character id is the low byte of the word at 0x802FC860 (player 1) / 64 (player 2), gp+0x4888 / 488C.
  Writing a boss's id there right after the select screen sets it makes that player the boss: normal health
  bar, controls, its moves, the normal stage and story (checked: Gandara and Yuga's first and second forms
  as player 1 in a one-player game, "BATTLE #1" to "VICTORY!!"; Gandara as player 2 in versus).
- Pause menu, Game page: "Player 1 plays as" / "Player 2 plays as" (As chosen / Gandara / Yuga first,
  second, third form), offline, not kept. `GameInfo::extra_chars`, `g_char_pick`; Warriors Rage's
  `wr_pick_frame` (from the per-frame hook) puts the pick in place whenever the game writes a new id for
  that player. In a one-player game "Player 2" changes the computer's opponents instead.
- **Yuga 2 into Yuga 3**: func_8016FEE0 writes 1C into the player's character word when the character is 1B
  and bit 0 of the player state's +0x98 is set. It is a handler in a table of move handlers (pointer at
  0x801C1FA4), so a move or animation event does it. Not found yet: 81 inputs tried as Yuga 2 (button
  combinations; 236 214 623 421 41236 63214 632146 22 2141236 6321463214 with A B C D CD AB BC) changed
  nothing, and a computer-controlled Yuga 2 beaten in a one-player game came back as 1B. Next: find which
  move's data refers to that handler.

A Shift-JIS scan of the program finds no sentences, only the font's character lists (kanji in JIS order,
e.g. at +936953): the game's text is stored as indexes into those lists. Capturing the story, endings and
win quotes means finding the text routine and decoding that format (or reading the text as it is drawn).
The scan is in `work/wr_text_sjis.txt` (not committed).

Found by comparing RAM over labelled screens and watching candidates through a lost game: 1 from the
pre-fight chapter card through the fight and the round ends (0 for 2 frames between rounds), and in the
attract mode's tutorial; 0 on the title, select, continue and attract screens. It flips to 1 for a frame or
two on the game-over screen, so `GameInfo::stage_flag_settle` (10 frames) makes the picture wait before going
wide (SS64: 0, unchanged). 0x802F255B was the other candidate but is 0 for 320 frames at each round end.
Checked in a 16:9 window (Enhanced graphics): the stage carries on past the 4:3 edges, the HUD stays.

### Operator settings: in the pause menu
GAME OPTION and SYSTEM OPTION > COIN/CREDIT SETTING, cycled in the Test menu with the RAM compared after each
press. The game works from a copy in RAM at 0x802423A0 (one 32-bit word per setting, value in the low byte)
and keeps it in the save memory twice, at +350C and +3564, followed by the sum of one copy's 22 words at
+35BC. (Changing one copy only makes the game take the other.) `GameInfo::setting_written`
(wr_setting_written) writes the second copy, the checksum and the RAM copy after the pause menu writes the
first. Save-memory offsets: Free play 351B, VS mode 3517, 1 coin VS 350F, Match count CPU 3547 / VS 354B,
Difficulty 354F, Violence 3553, Continue 3557, Demo sound 3563. No credit-display option in this game.
Checked: Difficulty = Hardest from the pause menu shows in the Test menu at once and after a restart. Not
checked: that Difficulty has 4 values and Match count 5 (as in SS64).

### Board reset
Leaving the Test menu makes the game jump to the BIOS reset address 0xBFC00000. `get_function` (stubs.cpp)
now calls `fe_board_reset()`: in a window it saves the save memory and starts the game again (as "Restart now"
does); headless it saves and exits 0. Applies to SS64 too (not tried in a window).

### Training mode
Pause menu, Game page: "Training mode" Off / Opponent on the right / Opponent on the left (offline only, not
kept). `GameInfo::training_frame`, called every frame from hw.cpp; Warriors Rage's (wr_training_frame) works
only while the stage flag is set:
- Health: [gp+0x3448 + 4 * player] (gp = 0x802F7FD8) points to each player's state, whose word 0 is the
  health, 65536 = full (0x802116E0 / 0x8021174C in practice). Found by RAM searches over a fight with player 1
  idle, then a write-watch: the bars at 0x8026D4C8 / 0x8026D52C (and their animated copies 4C4 / 528, and
  0x8024BDB7 = 208 * health / 65536) only display it, and writing them changes nothing. +0xC is the rage gauge.
- Clock: [gp-0x5638] (0x802F29A0) in game ticks, 30 a second; 1800 shows 60. 0x8026D588 only displays it;
  0x802F2944 / 2584 are stack copies.
Checked in a window: turned on from the pause menu mid-fight, player 2's bar stayed full through constant
attacks and the clock stayed at 59-60; player 1 still loses normally.
**Versus dummy** (2026-11-15, user: the dummy mustn't fight back): Training mode "Versus dummy (player 2)"
inserts player 2's coin and presses Start (the game's challenger screen), lets player 2's controls pick its
character (or the select timer), and in fights (stage flag set) gives player 2 no input at all (input.cpp,
training_dummy); its health and the clock stay full as in mode 1. Checked in a window: it stands and takes
hits, full bar, clock at 59.
(The write-watch, a temporary `SAMS_WRITEWATCH` check in hw_mem.h's RAM writes, was taken out again: it costs
a compare on every write. Put it back the same way for the next hunt.)

### Move list
Pause menu page "MOVES": the moves of the character player 1 or 2 is using, names in English or Japanese,
inputs drawn as arrows (frontend/movelist.cpp). From `movelist_sams64_2.ini` next to the game (UTF-8; the
build copies the starter `tools/data/movelist_sams64_2.ini` when there is none): one `[character XX]` section
per character id, `en` / `ja` names, `move = English | Japanese | input | note`, inputs in numpad notation
(236A is drawn ↓↘→ + A). Arrows are all drawn from the Japanese UI font so ↓ and ↘ match.
- Character ids: 0x802FC863 (player 1) and 0x802FC867 (player 2), `GameInfo::char_id_ram`. The select wheel's
  14 slots give 20 21 03 06 05 0A 00 09 02 01 04 07 08 (and 09 again); the computer's opponents also used
  14 and 18. Haohmaru is 00 and Asura 20 (matched by picture); the rest are not named yet. With the USA BIOS
  the HUD shows English names (e.g. ASRA, HANMA), which could be used.
- Starter moves: only Haohmaru's Senpuu Retsuzan (236S) and Ougi Kogetsuzan (623S), marked unverified.

### Character themes in 1-player
In versus mode the game plays the theme of **player 2's** character (checked with the characters swapped
between the sides); in one-player mode a few generic tracks instead (11, 12, 14, 17, 1A seen; stage 4 asks
for none and the previous song carries on). Found by logging the song requests (`[music] song NN`, with
`SAMS_MUSIC_DIR` at an empty folder) in scripted versus fights with each character on player 2. The versus
select screen comes after a "challenger" screen (picks from about frame 1720), and a script step sets every
held control, so the two players' presses can't be interleaved.

| Character id | 00 | 01 | 02 | 04 | 09 | 0A | 20 | 21 |
|---|---|---|---|---|---|---|---|---|
| Versus song | 00 | 02 | 01 | 04 | 05 | 03 | 06 | 07 |
| Character | Haohmaru | Nakoruru | Kibagami Genjuro | Galford | Shiki | Rimururu | Asura | Morozumi Taizan |

(Names from the user's song titles.) They are in the move list's starter file too, with Japanese names
except Taizan's. Versus fights with player
2 as 03, 05, 06, 07, 08 or 13 request no song at all.

Audio page: "Character themes in 1-player" (settings.ini `single_player_themes`, off by default; not online).
`GameInfo::remap_song`, called in sound.cpp for every song request before the arranged soundtrack; Warriors
Rage's (wr_remap_song) swaps the generic tracks for player 2's theme. For the characters without one it plays
the player's own file **80 + id** from `music_sams64_2` (83.mp3 for character 03; files for 85, 86, 87, 88),
if there is one, else the generic track. **Ids 1x are the Rasetsu ("Bust") version of character 0x** (user:
08 is Yagyu Hanma, 18 his Bust version; the computer's opponents used 12 14 16 17 18, and player 2 picked 13
once). `GameInfo::character_of` (wr_character) maps 1x to 0x: both versions share the theme and the file.
The Moves page looks for the id's own section first (`[character 18]`: Bust Hanma's moves), then the
character's. Select-wheel order from Asura going right:
20 21 03 06 05 0A 00 13 02 01 04 07 08 09.
- The first stage's track is requested before the opponent's id is written (it still holds the attract
  mode's), so for 10 seconds after a generic request a per-frame check (wr_themes_frame, from the training
  hook) switches to the right theme if the id changes: the wrong theme sounds for about a quarter second.
- Checked headless through five stages with a stand-in 88.mp3: 1A became the file, 14 became 07, 11 became 01.
- **Fix (2026-11-16, user: the file started on the first title card, then stopped).** In one-player mode the
  game plays little music: 1A is a 13-second jingle on the first stage's chapter card, which the game fades
  (00 81, 00 82) as the fight starts, so the first fight is silent in the arcade too (the board's output is
  the same with and without song requests from then on); later stages' tracks arrive well after their
  fights begin (stage 2's at about frame 10,600). Now, once a theme is swapped in it stays: the game's music
  fades are ignored while it plays (`GameInfo::keep_music`, sound.cpp), it follows the opponent's id when
  that changes (the next stage starts its theme at once), a request whose theme already plays is dropped
  (remap_song returns -2) instead of restarting it, and any other song the game asks for ends it. Checked
  with the user's music folder: Taizan's theme from the start of stage 2, its fight about 2.5 times louder
  than without the option.

- The view setter (culling in widescreen).
- Names for the other character ids, and their moves (the user can supply them, as for tracks.ini).
- Names for 03, 05, 06 and 07 (Yagyu Hanma is 08 / 18), Japanese names for Taizan and Hanma, and how a
  player picks the Bust version (which button at the select screen; not checked).
- Leaving the debug menu with the game's own button.

## Music dynamics, compared with hardware recordings (2026-11-14): in progress

User report: MAME's (and so the recomp's) music plays the right samples at the right pitch, but lacks
the hardware's dynamic range and subtleties. Reference: the user's recordings from the hardware,
`recomp/music/NNo.mp3` (an "o" twin means the plain NN.mp3 is the arranged version).

Tools (game audio stays in `work/`):
- `tools/mp3wav.cpp`: MP3 to WAV with Windows Media Foundation (`work/mp3wav.exe in.mp3 out.wav`).
- `tools/wav_dyn.cpp`: lines two recordings up, matches their level, prints loudness percentiles, spread,
  crest factor, how far notes fall in the 100 ms after a peak, energy per octave, envelope correlation.
- `SAMS_JUKEBOX_PLAY=01NN` with `--jukebox --headless --wav F` records song NN from the recomp
  (`SAMS_MUSIC_DIR` at an empty folder so the arranged files don't play).
- Experiments in `l7a1045.cpp` (env, off by default): `SAMS_L7_VOL=dB` / `SAMS_L7_PAN=dB` (logarithmic
  envelope / pan volume), `SAMS_L7_LPF=Hz` (low-pass on the output), `SAMS_L7_ENVRATE=k`,
  `SAMS_L7_ENVSTATS` (histogram of the envelope targets and pans the game writes).

Results on songs 00, 01, 0A, 0E, 1A (02 didn't line up):
- **Tone: the emulation is too bright.** Against the hardware it has +2-4 dB at 5.6 kHz and +5-8 dB at
  11 kHz. A two-pole low-pass at **7 kHz** on the chip's output brings the 11 kHz band within ~2 dB on all
  five songs, and lowers the hiss in quiet passages (song 0A's quietest 5% move 0.9 dB closer). Likely the
  board's analog output filter.
- **Volume curve: linear is right.** The game's envelope targets are small (almost all below 0x5000), which
  looked like a logarithmic register, but a log curve over the 16-bit range matches far worse (envelope
  correlation 0.65 against 0.90 at 48 dB; wider ranges are silent).
- **Envelope speed: inconclusive.** Twice MAME's rate fits songs 00 and 0A better but song 0E worse.
- **The delay effect is used by every song**: almost every voice is sent to it (register 7 destination F,
  level F6), with tap register A = 0x17FFE. It isn't emulated (MAME doesn't know how it works). Song 0E is
  the clearest case: on hardware its quiet passages are 3 dB louder and its notes fall more slowly than in
  the emulation, which is what a missing echo/reverb would do. Next: fit a delay (time, feedback, level,
  tone) to the hardware recordings.

## Resource export, Warriors Rage (2026-11-15): 2D done, 3D route tested

Goal (user): capture the in-game text (story, endings, win quotes), later models, animations, stages. All
output is ROM-derived and stays in `work/` (git-ignored).

### 2D graphics from the ROMs: `tools/dump_gfx_hng64.py`
Decodes as video.cpp does (ROM_LOAD16_BYTE / ROM_LOAD32_BYTE interleave, hng64_reorder, MAME's layouts),
standard library only, reads the MAME zip. Indexed PNG sheets (grey ramp, index 0 transparent; `--pal` takes
a SAMS_PALDUMP file and `--bank`). In `work/wr_gfx/rom/`: sprite8 (94 sheets of 16 x 128 characters), scroll16x8
(126), scroll16x4 (251), scroll8x4 (251, 64 x 128) and the 16 texture pages (1024x1024). The game uses those
three tilemap layouts (logged by the capture below) and 8 bpp sprites. A picture is (cols x rows) consecutive
characters, so 16-wide pictures read correctly in the sheets and narrower ones come out sheared: for whole
pictures in their colours use the runtime capture.

### Runtime capture (video.cpp / video3d.cpp diagnostics, off by default)
| Variable | What it does |
| --- | --- |
| `SAMS_GFXEXPORT=dir` | Every distinct sprite picture drawn (a chain, unzoomed, unflipped, this frame's colours) once to `dir/spr_<tile>_<pal>_<WxH>_<hash>.bmp`, a brighter copy replacing it (fades); `dir/sprites.txt` logs frame, position, chain, tile, palette, and each tilemap layout the first time it is used |
| `SAMS_GFXEXPORT_LAYER=1` | Also the whole sprite layer (no tilemaps, no 3D) to `dir/layer_NNNNN.bmp` whenever it changes |
| `SAMS_PALDUMP=dir:f,...` | Now also writes `vram_NNNNN.bin`: tilemap RAM (512 KB) + video registers, big-endian |
| `SAMS_OBJDUMP=dir:f,...` | Every polygon the game sends on those frames to `scene_NNNNN.obj` (eye space, as drawn), `.parts` (per block: polygon-ROM offset, flags, object matrix, 3D palette state, model scale, camera) and `.pal`. The game draws 3D on **odd** frames only |

`tools/gfx_capture_png.py DIR [--sheet out.png]` turns a capture folder's BMPs into RGBA PNGs and makes a
contact sheet of the larger pictures. (Layer capture is slow and large: 13 GB of BMP per 45,000 frames before
conversion, ~200 MB as PNG.)

Runs (`work/wr_capture/`, 1P script as before with p1b1 every 100 frames, player 1's health held and **player 2's
held at 0x100** (`8021174C=00000100`) so every round ends at the first hit; Asura reaches the ending by frame
~31,000):
- `ja/`, `ja_frames/` (Japanese BIOS), `us/`, `us_frames/` (`--bios bios_us.bin`): 45,000 frames, a frame every 30.
- `vs/`, `vs_frames/`: versus, player 2 joining every 2,500 frames (`script_vs.txt`); Asura vs Asura each time.
- Sprite sheets: `work/wr_gfx/sprites_ja.png`, `sprites_en.png` (1,650 pictures each: portraits, banners such as
  尋常に勝負 / FAIR AND SQUARE, chapter titles, HUD).

### The text
- **Chapter cards**: sprite pictures (palette 0F), six in a 1P game, at frames 2070, 4200, 7800, 12600, 15000,
  21600: 忍びよる影 / APPROACHING EVIL, 異変 / DAWN OF DISASTER, 紫炎 / SCORCHED EARTH, 死せる森 / WOODS OF
  DEATH, 剣鬼出現 / ENTER THE SWORD DEMON, 反面の御子 / THE DIABOLIC BAMBINO. Saved as
  `work/wr_gfx/text/chapterN_{ja,en}_fNNNNN.png`.
- **Endings**: not images. Font text on **tilemap 1** (16x16, 4 bpp), drawn line by line over the pictures
  (frames ~30,600-34,200; `work/wr_gfx/text/ending_ja/`, `ending_en/`, one PNG every 30 frames).
  - English: plain ASCII in the program image, **13 endings at +0BF848, 0x519 bytes apart**, fixed-width
    padded lines (block 0 Haohmaru, block 11 Asura; the others not matched to characters yet). Extracted to
    `work/wr_gfx/text/wr_endings_en.txt`. The rest of the ASCII (staff roll from +2C30, test and debug menus,
    task names) is in `work/wr_text_en.txt`.
  - Japanese: the tile codes are 0x140000 + glyph * 4, i.e. 16x16 4bpp characters from **0x50000** in the
    tilemap ROM: a font of ~620 glyphs **in order of first use** (迎矢神宿…; `scroll16x4_050000.png`). Not
    found in the program as Shift-JIS, EUC, JIS, ku-ten or as the glyph numbers (searched as 16-bit values
    and as difference patterns, ROM and RAM), so it is stored some other way (maybe packed). Turning it into
    text needs the glyph list transcribed (~620 glyphs) and the storage found; until then the screenshots
    are the Japanese record.
- **Win quotes**: none seen after any 1P or versus win (the winner's name, then the next stage). The program
  has task names "DISP WIN WORD" / "win word" (+0CAD68), so there is code for them; how it is reached isn't
  known (an operator setting, a debug DIP, or another mode). Not checked.
- Each character has an ending; only Asura's was played. Other characters: pick them at the select wheel
  (order from Asura going right: 20 21 03 06 05 0A 00 13 02 01 04 07 08 09) and run the same script.

### Models, animations, stages: assessment
How the hardware draws (video3d.cpp, after MAME): a polygon-block packet names a **mesh** by its offset in the
polygon ROM plus a 3x4 **object matrix**; the mesh header gives four chunk lists of triangles / strip steps with
16-bit fixed-point positions, UVs (0-1 over a 1024 page), normals, texture page, palette offset, 4/8 bpp.
- **Models: feasible from the ROM.** `tools/dump_mesh_hng64.py --rom OFFSETS` or `--parts scene.parts` decodes
  meshes straight from the polygon ROM to OBJ + MTL, with each used texture page written in the palette of the
  frame (`--pal`). Checked: a fight frame's 153 blocks decode to 4,616 triangles (runtime 4,634); posed with the
  logged matrices and rendered in software, the floor and both fighters match the game's picture, with
  palette base 0 (the 3D layer's palbase, tcram 0x4C bit 16, was 0). Gaps: which ROM offsets make up which
  character (the parts logs give them per frame: a fighter is ~70 rigid parts), polygons skipped as MAME skips
  them (0xFF00 chunks), and the sub-page texture mode (texPageSmall bit 15; not used in the frame checked).
  Sample: `work/wr_models/fight_02901_02959/` (meshes, materials, a posed OBJ per frame).
- **Animation: feasible by capture.** The fighters are rigid parts; across 30 consecutive frames the first
  ~142 blocks keep their order and only the matrices change (effects come and go after them). So an
  animation is one matrix per part per frame: capture `.parts` for each odd frame of a move and write glTF
  with one node per part and per-frame node transforms. The GUSO TOOL > MOTION viewer (debug menu) plays any
  animation of any character (CHARA / MAIN), which makes a clean capture source. Reading the motion data from
  the ROM directly is not worked out.
- **Stages: mixed.** The floor is 3D (in the parts lists, same route as models); the backdrops are tilemap layers
  (scroll ROM, 16x16 8 bpp), which come out as 2D pictures: tilemap RAM + palette per stage (`vram_*.bin`)
  and a small tool to draw each layer whole.
- Suggested next step: a glTF writer on top of dump_mesh_hng64.py (meshes from the ROM, parts and matrices
  from SAMS_OBJDUMP), fed by MOTION-viewer captures; then a tilemap-layer renderer for the backdrops.

## Music: the sound driver's song format (2026-11-15): decoded to MIDI

User request: the music as .MID / .SF2. First tried rebuilding it from a log of the sound chip (below); then,
on request, reverse-engineered the driver instead. Result: `tools/hng64_music_to_midi.py` turns every song
into a Standard MIDI File, `work/wr_music/midi/` (named from `recomp/tracks_sams64_2.ini`).

Where things are:
- The sound board's 2 MB RAM is a copy of the program image's last 2 MB (+1E00000; pages 00-02, 0C and the
  driver page compared equal). The V53 starts at 1FFFF0 = `jmp FF6E:0000`; the driver lives in page 1F
  (bank 0 = page 1F, CS 0A82). Config bytes at 1FFFF9: banks 1-9 = pages 3-11 (instrument / patch data),
  bank A = page 0C (the song directory), banks B-D = three pages chosen per song (pages 0-2: the songs).
- Commands from the game: IRQ handler C1E1 reads port 104 into a queue (2A17); the main loop (B747) takes them
  and C09D dispatches on the top nibble through a table at C0BA; `01NN` (play song) is handler BA3F.
- Disassembly: `third_party\mame0289\unidasm.exe page.bin -arch x86_16 -basepc 0xNNNN -skip 0xNNNN`.
  Tools for the hunt: `BURIKI_RAMDUMP` now also writes `snd_NNNNN.bin` (sound RAM); `SAMS_V53_TRACE=file[:frame]`
  tallies the sound CPU's data reads per instruction and per 256-byte block (sound.cpp, off by default).

The format (details in the tool's docstring):
- Directory (page 0C): word 0 = offset of 5-byte song entries (page, 16-bit header offset), a bitmap of the songs
  present at +6. 26 songs: 00-0F, 11-16, 18-1B (03 and 18 were not in the jukebox scan).
- Song header: track count, PPQN / 3 (0xA0: 480), 3-byte big-endian offsets from the header per track.
- Track: delta, event, delta, event... (MIDI variable-length numbers). Events are MIDI with byte shorthands:
  C0-DF expand through a table (driver A97F: C0 = note on 9n, C2 = program, C5 = bank select, C8 = volume,
  C9 = pan, CF = reverb, D3-DB = driver metas...; DF nn: RPN / NRPN / GS-like SysEx with patched parameters,
  table A9EE); E0-FF = the same opcodes, but the next delta repeats the previous one; bytes below C0 =
  running status (opcode included). Notes carry their **duration** (variable length) before the key; key bit 7
  = same velocity as the last note. Metas FF nn: 00 end, 01 tempo in BPM (1 byte), 02 channel, 03 / 04 loop
  (count), 05 / 06 call / return, 07 jump, 08 start another song, 0A-0F effect settings.
- Each song loops by every track jumping back at the same tick with the same period; the tool writes up to that
  tick with `loopStart` / `loopEnd` markers. Passages are shared between tracks (a track may jump into another
  track's data). One track ends with a jump to offset 0 (the header) after the loop point: never reached.
- Checked: song 00's note-on times against the emulated chip's key-ons: median 9 ms, 90% within 32 ms (the
  driver's timer granularity), tempo scale 0.999.
- What the songs use: 16 channels, 85 bank / program pairs (almost all bank 14, the driver's own; plus GS-style
  drums on channel 10), CC 0 / 1 / 7 / 10 / 91, pitch-bend range via RPN. No standard GM instrument map, so the
  MIDI needs the game's instruments: the SoundFont below.

### The instruments: SoundFont
`tools/hng64_instruments.py` reads the driver's instrument tables, `tools/hng64_music_to_sf2.py` writes
`work/wr_music/sams64_2.sf2` (all 201 patches; 33 MB of 16-bit samples).
- Program change (D447 -> DCF4 -> compiled C at F4DA / F530): table at bank-space 10010 (sound RAM 030010), a word
  per bank * 256 + program * 2 (FFFF = none), + 1000 = the patch's segment (bank-space L = sound RAM 030000 + L -
  10000). 15 banks; patches in banks 1-9 (GM-style, one sample per key) and 14 (the songs': 85 programs).
- Patch: 0x50-byte header (not decoded), then 0x80-byte key zones in a linked list (+00 next, +02 / +03 key range,
  +1F transpose in semitones, +1E fine tune (about 1/272 semitone, measured once), +26 / +32 / +3E / +4A up to four
  layers = wave records). Found from song 06: 94 % of its notes played the expected key; the rest were zones
  with a transpose (+2.13 semitones for bank 14 program 45, -12 for program 50).
- Wave record (0x80 bytes): +01 root key, +00 bit 0 (clear: an octave lower), +06 fine tune (1/256 semitone),
  +08 sample base in the sound ROM, +10 first sample, +18 + 12 * (+03): end, loop length. Pitch from the note-on
  code (86F7-8712): step = 4096 * 2 ^ ((key - root + fine / 256 [- 12]) / 12). Checked against every key-on of a
  chip log of song 00: all 388 samples found in the table, 85 % of the implied keys within 0.02 semitone of a whole
  key (the rest: pitch bends).
- Envelopes are not decoded from the tables (zone parameters 0-99 through lookup tables at 8D40-8E40); they are
  measured instead: `tools/hng64_measure_envelopes.py` replays a chip log (`SAMS_L7_LOG=file`, l7a1045.cpp: every
  chip register write and key on / off), pairs each key-on with its note in the decoded MIDI (same key, allowing
  for the zone's transpose, within 50 ms), and records attack, decay, sustain level and release (from the MIDI
  note-off); medians per sample go into the SF2 (`work/wr_music/envelopes.json`). Jukebox runs start every song
  at the same moment: the MIDI's time 0 is **12.825 s** into the log (`LOG=MIDI@12.825`; voting for the offset
  fails on songs with repeated notes, e.g. 06's drone). At that offset all 1,657 chip key-ons of song 06's first
  minute fall within 25 ms of a MIDI note-on (time scale 1.000). All 26 songs measured, one game instance at a
  time (`work/wr_music/jobs.txt`: song, frames, MIDI): 17,013 paired notes, 138 of bank 14's 243 samples;
  the others take their patch's median. Not modelled: filter envelopes, per-zone volume / pan, the velocity curve.
- Check: rendering the MIDI through the SF2 (a small Python player, not kept) against the emulator's WAV of the
  same song, correlation of log loudness: song 00 0.76 (50 ms windows) / 0.84 (250 ms), song 06 0.72 / 0.64.
  Without the envelopes song 00 was 0.48 / 0.68.
- Bank 14 is also offered as bank 128 (players route channel 10 there).
- **Running four game instances at once plus a Python renderer exhausted the user's RAM**: one at a time.

## Next

1. Find SS64's per-model cull test and widen only it in widescreen (see above).
2. Arranged soundtrack: try real files in a window; a list of every song number.
3. Real SS64 artwork for the menu picture. Resource export: Warriors Rage 2D and text done (see "Resource export"); Japanese ending text decoding, other characters' endings, glTF models/animations; SS64 not tried with the tools yet.
4. Warriors Rage: culling; character names and moves for the move list (see "Not done yet for Warriors Rage").
5. Music: output filter (7 kHz) as a setting; fit the delay effect to the hardware recordings (see "Music dynamics").

## Ideas for the end product

- **Warriors Rage debug mode.** Done: see "Debug menu: works".
