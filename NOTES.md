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
- No console window (2026-11-22): `tools/recomp_sams.ps1` links with `-mwindows`, as the installed build does,
  because the console came to the front over the game when the pad's Back + Start opened the menu. Output
  goes to a redirected stderr (tests: `2>&1`, pipes, `Start-Process -RedirectStandardError`), else to the
  terminal it was started from (`main.cpp` attaches to it; the terminal doesn't wait, so the output comes after
  its prompt), else to `buriki.log` next to the exe. All three checked, with SS64's 3,000-frame fingerprint unchanged.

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
  so the picture only goes back to 4:3 after 30 frames at 0 (`video.cpp`). **Not enough alone** (2026-11-24): it
  stays 0 after a fight moves to another area; a frame in which the game draws a stage counts too (see "Black bars
  mid-fight" below).
  (Rejected on the way: 0x800041C2 stays 1 after the first stage, it means "stage system started";
  0x800041C9 is 1 in a player's game, 3 in attract mode.)
- **HUD at the screen edges** ("Widescreen display") is laid out for Buriki's fight display: hidden
  and off for other games.
- The full-size shifted 3D window (see "Floor gap") passes the renderer's full-screen-window test.

## Culling in widescreen (2026-11-13, fixed 2026-11-17)

**Fix (2026-11-17):** the per-piece test is found and only it is widened.
- Stage pieces (ground tiles, rocks, trees: 0x54-byte structs from 0x80032870 on the autumn stage, made from
  a layout in the program ROM, e.g. +0x320A00: count, then {id, model index, x, y, z, box size}) are drawn by
  the loop at `func_800CCEEC` / `func_800CCF70`: `func_800CD1CC` drops a piece further than its +0x2C (615.0)
  from the camera, then `func_800C709C` projects its box corners (x' = [gp+0xF50]+0x14C * x / z) and drops it
  when they all fall outside the screen bounds **[gp+0xF50]+0x154 / +0x158 (y) and +0x15C / +0x160 (x)**;
  `func_800CD2D4` picks the near / far model and sends it.
- Those bounds are recomputed every game frame by `func_800C6F08` (from the view edges 0x8000DF74 / DF5C,
  called by the camera update `func_800CCEA0`), and nothing else reads them: the camera and the projection
  window are separate. A hook before its return ([[patches.hook]] `before_vram = 0x800C6F98` in
  `recomp/sams64.toml`; `game_cull_hook` in `games/sams64.cpp`) multiplies the two x bounds by the last
  frame's widescreen factor (`hd3d_wide_factor()`, 1 in 4:3, so nothing changes there).
- Checked (headless, `SAMS_CULL_WIDEN=1.75` to force the factor): blocks wholly outside the 4:3 area per 250
  frames 1-506 -> 2,100-2,700, blocks inside / across the edge identical, the 4:3 picture pixel-identical at
  three fight frames, attract fingerprint unchanged (AEA96BFD898AFBC4). In a widescreen window the autumn
  stage's ground and trees now reach both edges.
- **Black bars at some moments** (user report): `wide_scene()` (hd3d.cpp) dropped a whole frame to 4:3 when
  any polygon used a window smaller than the screen (effects). An arena scene now stays wide for 30 frames
  after its last fully-wide frame. Not reproduced here (the windowed test runs opened at 640x480, 4:3):
  **check in a widescreen window**.
- **Warriors Rage: no culling fix needed.** It has no `func_800C1014`-style view setter or +0x15C/+0x160
  bounds, and already sends 3,000-4,300 blocks per 250 frames wholly outside the 4:3 area (SS64 sent 1-500
  before its fix). Checked in a 16:9 window (`--set picture_shape=3`, not saved) through a 1P game, 5 stages:
  ground and backdrops reach both edges. (`SAMS_3DSTATS` now reports on the first 3D frame of each 250,
  so it also works for WR, which draws 3D on odd frames.)
- **WR episode cards in widescreen**: the black cover is two sprites of one tile magnified ~14x, exactly
  512 wide, so the stage showed in the margins beside the card. `draw_sprites_buffer` (video.cpp) now treats
  a sprite magnified at least 4x (dx <= 0x4000) that spans the whole 4:3 width as a screen fill and carries
  its edge pixels across the margins (widescreen only). Checked: cards black edge to edge, fights unchanged.
- **Flat 2D screens shown wide** (user request, 2026-11-18): `GameInfo::wide_screens` (game.h) lists tilemap
  pictures by layer and the FNV-1a 64 hash of the layer's 16K tile words. When an enabled layer matches a
  *primary* entry, the screen is wide (`HdLayers::wide2d`, hd3d.cpp `wide_scene`), and each matched layer's
  margin columns sample its map at the column mirrored back and forth inside its outermost `strip` columns
  (`tilemap_draw_roz_core_line`), so the picture's edge continues instead of the map beyond 512. Other layers
  draw their own map in the margins (wrapping panoramas fill in). *Helper* entries (primary = false) only
  mirror on a screen a primary matched: needed for WR's layer 2, whose hash is that of an all-zero layer.
  - SS64 character select: Yuga picture (layer 3, strip 64); the flame / landscape panoramas (layers 1, 2,
    2048 wide, wrapping) scroll across the full width.
  - WR character select: gold frame on purple (layer 3, strip 40: stops before the frame ~43 columns in),
    layer 2 (helper, strip 32: its side ornaments otherwise repeated in the margins), the JA / US logo
    (layer 1, strip 64, during the transition into the screen).
  - Checked in a 16:9 window: both selects fill the width (WR matches the user's mock-up); WR's attract
    screens (title, logos, story) stay 4:3; headless picture and SS64 attract fingerprint unchanged.
  - Adding a screen: `SAMS_PALDUMP=dir:frames` on it, `tools/render_tilemaps_hng64.py` to see the layers,
    `tools/layer_hashes.py dir` for the hashes, then an entry in the game's `k_wide_screens`.
- **Drops to 4:3 while the camera turns** (user, Galford's stage): caused by the stage flag, not by
  small 3D windows. With both fighters sidestepping (D held; P1 D+Up, P2 D+Down in versus turns the camera
  all the way round) 0x8000DF28 goes 0 for ~90-130 frames at a time, and the picture went 4:3 after 30.
  `GameInfo::stage_flag_off` (SS64: 150) sets how long it must be 0 first (`video.cpp`). Checked in a
  widescreen window on Hanma's stage: no drop during the fight (env `SAMS_WIDE_LOG=1` prints why a frame
  goes 4:3, from `wide_scene()` in hd3d.cpp). Rounds still end in 4:3 after 150 frames, as before.
- **Black bars mid-fight after the fight moves to another area, and in later battles** (user, 2026-11-24: Nakoruru vs
  Galford, around an Issen): the stage flag is a camera / director state, not "a stage is on screen". Logged per
  frame (scripted 1P game, `work/flag1.script`: P1 holds Right and presses B / C): after the knock into another area
  (forest -> village, frame 5589) it stayed **0 for the rest of the round** (4:3 from 5738); in the second battle it
  went 2, then 0 within a minute of fighting; in the attract tutorial it is 0 for long stretches. **Fix:** the game's
  stage culling setup `func_800C6F08` (already hooked: `game_cull_hook`) runs exactly when a stage is drawn; it now
  calls `video_stage_drawn()`, and `video.cpp` counts a frame as a stage scene when the flag says so (as before) **or**
  the stage was drawn in the last 10 frames (the KO slow motion draws it every 4th frame). Logged over a game and
  12,000 frames of attract: on through fights, area changes, win poses, the tutorial and the demo; off on the title,
  select, stage map, win-quote card, ranking tables and story pictures. Checked in a 16:9 window: the area-change
  fight wide from its start to the win card (before: 4:3 from 4080 and 5738), the next battle wide from its intro.
  WR never calls it: unchanged. `SAMS_WIDE_LOG` also prints the flag and the stage-drawn state as they change.
- **The "flicker every other frame"** in the same report: not reproduced. Checked in a window, frame by frame (every
  odd and even frame logged, shots every 3 frames): a fight after an area change, forced 4:3, the KO slow motion and
  a whole Issen; the 3D triangle lists and the wide decision stay steady. The grey frames at an Issen's start are the
  game's own (same in the software picture). Most likely it was the picture switching shape (the flag going 1 / 0
  around the Issen while the 4:3 hold ran out), which the fix above removes: **check in a window**.
- **Issen in widescreen: paper across the whole width** (user request). The Issen is three tilemap layers (render
  of `SAMS_PALDUMP` dumps): layer 3 a plain sheet of white paper (hash 0x80A5AA386403B125, the same in every Issen,
  also in the user's live6 one), layer 2 the victim's picture on paper and layer 1 the attacker's (752 wide,
  transparent at the left), each at map x 512, so the margins showed the empty map: black. `k_wide_screens` now lists
  the paper (primary, group 1) and layer 2 as a helper with **hash 0 = any content** (game.h `WideScreen::group`: a
  group's helpers apply only with that group's primary, so the select's layer-2 panorama still wraps). Halfway
  through, the game empties layer 3 (0x9C1BDA7F8C872325 is an empty layer's hash: not usable), so a hash-0 helper
  stays on while its layer is unchanged since the primary last matched. Also `wide_scene()`: a listed screen with 3D
  in a smaller window falls back to the stage rule when a stage is up, instead of going 4:3. Checked in a 16:9 window
  (Haohmaru on Nakoruru, `work/issen.script`, `SAMS_PRACTICE=g1=1`: MAX, A+B+C for the rage explosion at 2700,
  B+C+D at 2870): white then grey paper edge to edge through the Issen. Left as is: for ~30 frames while the
  attacker's picture slides in from the right, the right margin shows the rest of its map (bits of other tiles).
  Character select, stage map: unchanged; Arcade 4:3: unchanged; attract fingerprint unchanged (AEA96BFD898AFBC4).
- **Black triangles where Hanma's floor meets the railing** (user screenshots, 4:3 and wide; texture shimmer
  next to them): **not culling, a texture-coordinate problem**, open. Reproduced in the software picture too
  (versus Ukyo vs Hanma, P1 cursor 4 Right, P2 Down + 2 Right, frame 2160, JA BIOS: black wedge x 0-40,
  y 256-268). A pixel probe showed the only polygon there is the low wood skirting along the railing (meshes
  2A6F2A / 2A6F31 / 2A6F38, page D, 4 bpp, palette 5E0, sub-page word **0x4000**), and its texel coordinates
  reach rows ~418-430 of page D, which hold the railing's dark bands instead of the wood strip (rows 400-414,
  cols 736-863). The renderer (after MAME) only handles sub-page mode bit 15 (0x8000: wrap to the page mask
  plus an offset); bit 14 alone is ignored. Wrapping bit-14 polygons the same way breaks the whole floor, so
  the meaning of 0x4000 is still unknown (maybe a smaller wrap, e.g. 16 rows from the polygon's base). Ruled
  out with test switches: the game's piece culling (bounds x10, distance limits raised), back-face culling,
  the behind-camera test, far-plane clipping, MAME's skipped "weird" chunks, the translucent-depth change.
  Next: compare the same scene in MAME, and look at other polygons using 0x4000 to infer the rule.
- **Missing floor on Hanma's stage** (earlier, from the description alone): not reproduced. Rotation test in a 16:9 window (versus,
  Hanma vs Hanma, P2 cursor Down then 2 Right): the picture with the widened bounds matches a run with the
  bounds x10 and every stage piece's distance limit (+0x2C) raised to 10,000 (a few stray pixels per
  frame). So neither cull test drops anything there. Needs a screenshot or the conditions (mode, window
  shape, which part).

Original notes:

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
(2026-11-28: now "Soundtrack", System Audio / Original (CD) / Arranged, and "Music file volume"; files play
once unless they have loop tags: see "The user's list of 2026-11-28".)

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
(2026-12-03: only `00 8x` with bit 0 set fade the music: on the board (`SAMS_JUKEBOX_PLAY`, both games) `00 81`
and `00 83` silence the song, `00 80`, `00 82`, `00 84` leave it playing. Both games send `00 82` right after the
song request of the versus mode select (SS64 05, Warriors Rage 0B, also when player 2 comes back in after a
match), which had faded the file to silence while the board's music played on. `sound.cpp` `is_music_fade`.)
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
Pause menu, Game page: "Training mode" Off / Dummy on the right / Dummy on the left (offline only, not kept; reworked
2026-11-22: the user's spec is "both health bars stay full, the opponent is an inert dummy, and the player picks the
dummy's character"). `GameInfo::training_frame`, called every frame from hw.cpp, holds both players' health, the
clock and the select screens' timer (0x8026EB30); a knockout is prevented in game_damage_hook (s1, as the practice
health options do). The dummy's side joins as a second player (input.cpp `training_dummy`: a coin, then Start; the
game shows its challenger screen), gets no controls of its own, and in fights (stage flag set) presses nothing.
On the select screen, `GameInfo::training_route` says when the player's controls steer the dummy instead: after the
player has picked, until the dummy has, for the character and then the Slash / Bust style; the switch waits until
the player has let go of every control. Test switch: `SAMS_TRAINING="1@1500"` = mode 1 at frame 1500.
- Health (user, 2026-11-22): the player's stays full; the dummy's goes down as it is hit, never below 1
  (game_damage_hook), and 2.5 s (150 frames) after the last hit fills up again within a second (practice_meter, step
  0x10000 / 60 + 1). Checked: five hits took it to 1, the refill began 151 frames after the last hit and ended 60
  frames later; player 1's health never moved.
- Each player's **select record**: 0x8026EC00 + 0x94 * player (RAM dumps around scripted picks, both orders):
  +0x37 1 choosing on the wheel (2 for a moment as the cursor moves), 3 once picked, reset to 0 / 1 for the style
  step; **+0x3F** 0 -> 1 as the character is picked; **+0x47** 0 -> 1 as the style is picked. Both players choose
  on one shared wheel, then each their style.
- Checked headless, both sides: player 1 alone (coin, Start), training on in the select screen; player 1 picks Asura,
  then (after letting go) moves the dummy's cursor and picks Morozumi Taizan, then both styles; in the fight both
  bars stay full, the clock stays at 59 and the dummy stands still. Mirrored with player 2 (dummy on the left).
- Health: [gp+0x3448 + 4 * player] (gp = 0x802F7FD8) points to each player's state, whose word 0 is the
  health, 65536 = full. The bars at 0x8026D4C8 / 0x8026D52C only display it. Clock: [gp-0x5638] (0x802F29A0) in
  game ticks, 30 a second; 1800 shows 60.
(The write-watch, a temporary `SAMS_WRITEWATCH` check in hw_mem.h's RAM writes, was taken out again: it costs
a compare on every write. Put it back the same way for the next hunt.)

### Focus lost on the pad's Back + Start (2026-11-22)
The user saw the previous window come to the front when Back + Start opened the menu (with the console window: the
console). Not reproduced since: two later tries kept focus. The window logs `window: lost focus ...` with an Alt / Tab
/ Windows / Esc press just before, or `window: has focus`, for the next time.

### SS64: training mode and the mode menu (2026-11-22)
Warriors Rage's mode menu, training mode, credits and fast-forward, carried to SS64 (games/sams64.cpp). Found by RAM
dumps over scripted attract (demo fights too), one- and two-player games, a late join and a game over:
- **Game on** 0x8006A503: 1 from the Start that begins a game (also on the continue screen), 0 in the attract mode.
  **Credits** 0x8006A403, shared by both slots (with the user's save memory too; VS mode untried).
- **Select**: 0x8006A86B / 6F player 1 / 2 picked a character, 0x8006A843 / 47 their Slash / Bust style; words
  0x8006A874 / 78 = 0xFFFFFFFF while that player is on the select screen (versus_select_ready). No challenger screen:
  player 2 joins straight into the select. Then a **stage map**, where player 2 picks in a two-player game:
  with the dummy as player 2, the player's controls pick it (ss_training_route). Its turn is tracked by sequence
  (ss_stage_pick_frame: from both style flags rising until the fight starts, stage flag 2 / 3): the screen id
  0x8006A813 is 6 there, but 9 once the stage's preview card is up (the user's English settings), which locked the map
  for both controllers when the routing keyed on 6 (fixed 2026-11-22).
- **INSERT COIN** sprite 0x18CE8 (13 x 1) hidden; the four credit formats at 0x80291028 / 40 / 58 / 70 blanked (in a
  window only: headless runs keep RAM as it was, so the fingerprint stays AEA96BFD898AFBC4).
- **Lettering**: the prompts' yellow-to-red capitals, 13-tile strips 0x18C9A PRESS 2P BUTTON, 0x18CA7 PRESS 1P OR
  2P BUTTON, 0x18CB4 PLEASE WAIT, 0x18CC1 MORE COIN PLEASE, 0x18CDB PRESS 1P BUTTON, 0x18CE8 INSERT COIN (found
  by rendering the sprite ROM around them, tools/dump_gfx_hng64.py). Touching letters (BUTTON's TT) are split at their
  thinnest column; D, G and V are made from O, C and U (make_d / make_g / make_v).
- **Fight gate** (training and the practice options): the stage flag reads 2 during a two-player fight too (a training
  fight went 3, then 2 two seconds in), so "flag 2 = demo" was wrong there: a fight is now flag 3 or 2 while the game
  is on (0x8006A503), until a select countdown or the game's end.
- Checked headless and in hidden windows: the menu (SS64 lettering), Arcade / Versus / Training from no coin into a
  fight; Training: picks and stage by player 1's controls, clock held at 60, the dummy's health down to the bottom
  then refilled 151 frames after the last hit within 60, player 1's untouched; no INSERT COIN or credit count.

### Title-screen mode menu (2026-11-22)
While no game is being played, Start opens a front-end menu, **ARCADE / VERSUS / TRAINING**, credit or not, steered
by the side that pressed (input.cpp `title_menu`; drawn by menu.cpp `draw_title_menu`). The game gets no input while it
is up; B closes it. Arcade starts that side; Versus then has the other side join (a second human); Training the same
with the other side as the dummy (see "Training mode"). The joins (`join_step`, also used by the pause menu's training
dummy) set both sides' credits to 99 (no coins), press each side's Start, and press again if it took no credit.
**Coins** (user, 2026-11-22): the players' coin buttons do nothing in a game with the mode menu (scripted tests still
can), choosing a mode sets 99 credits, and the credit count is hidden: wr_hide_credits blanks the game's three
formats ("CREDITS  % 1u/ % 1u", "CREDIT   % 1u     ", "CREDITS  % 1u     ", 0x801AFC00 / 18 / 30) in RAM every
frame, so the game prints spaces at the bottom corners. Checked: Versus from no coin (both counts 99, one taken each),
no count in the fight or the attract screen. **INSERT COIN** is hidden too: it is one sprite, tile 0x28C13 (a 9 x 1
chain; the attract screens under the logos, and at the top of the screen over an empty side's bar in a game), left out by
`GameInfo::hide_sprite` (video.cpp, before a sprite is queued; wr_hide_sprite). Checked in hidden-window pictures of
the attract mode and a one-player fight. (The title's own PRESS START, 0x28BE6, stays.)
- **Straight to the select screen** (2026-11-22): after Versus / Training the game runs unseen (video_set_turbo, as
  the start-up skip) from the choice until both players are choosing on the wheel (`GameInfo::versus_select_ready`,
  select records +0x37 == 1 for both; not in the first second, at most 20 s): player 1's start, the second player's
  join and the challenger screen. Checked in a hidden window with the user's settings: chosen at 1480, shown again at
  1743 with both cursors on the wheel. Arcade isn't skipped (its select screen comes up at once).
- **Game in progress**: `GameInfo::game_on_ram`, Warriors Rage 0x802438EF: 0 in the attract mode (title, demo fights,
  after a game over) and on the continue screen, exactly 1 from the Start that begins a game (the board's RAM test
  fills it with 0x55 / 0xAA at start-up: only 1 counts). A game counts as over after 30 s of 0, so Start on the
  continue screen continues as usual. Found by RAM dumps over attract, demo fights, a one-player game and its game over.
- **Credits**: `credits_ram` 0x802F27A3 (copies at 0x80007F27 / 2F); with the operator setting **VS MODE** on
  (`credits_split_ram`, its live copy 0x802423AB) each side has its own, player 2's at 0x802F27A7, and both show on
  screen; off, both slots feed 0x802F27A3. The user's save memory has VS mode on: the first version read only the shared
  count, so player 2's coin seemed not to count and the dummy never joined.
- First try, `players_in_game` = 0x80242C8B / 93: 0 in headless runs, but in a window with the user's settings it goes
  to 9 / 1 at frame 605 (start-up), so the menu never opened for the user. Dropped.
- Checked headless with the user's save memory (VS mode on) and with defaults: credit at 1300, Start at 1400 opens the
  menu; Arcade, Versus and Training each reach the fight, player 2 gets exactly one coin (none left over with VS mode
  on); the pause menu's training join the same. In a live window (key held with keybd_event): the menu opens.
- **The game's lettering** (frontend/game_font.cpp, `GameInfo::font_strips`): the orange capitals of the character
  name strips (sprite tiles 0x28653 GALFORD ... 0x28309 UKYO, 16 px tall; outline index 0x42, fill 0x41) give
  A D E F G H I J K L M N O R S T U Y Z; the C comes from INSERT COIN (0x28C13, the same letters bigger, with a
  gradient fill 0x21-0x2D and a drop shadow 0x2F; scaled to the names' 10-pixel height), the V is made from the U
  (its strokes drawn together towards the foot). Cut out at start-up from the loaded sprite ROMs (nothing ROM-derived
  in the source): per strip, the outline index is the commonest colour next to transparency, the fill's connected
  parts are the letters, left to right. Only the shapes are kept; the outline (1 pixel, 8-neighbour, black) and the
  colours are drawn here: plain = the names' (255, 94, 0), highlighted = INSERT COIN's yellow-to-red rows. Drawn by
  the UI renderer as a third texture with point sampling (mode 3), each source pixel a whole number of screen pixels.
  `SAMS_GFONT_DUMP=file.bmp` saves the atlas.

### Move list
Pause menu page "MOVES": the moves of the character player 1 or 2 is using, names in English or Japanese,
inputs drawn as arrows (frontend/movelist.cpp). From `movelist_sams64_2.ini` next to the game (UTF-8; the
build copies the starter `tools/data/movelist_sams64_2.ini` when there is none): one `[character XX]` section
per character id, `en` / `ja` names, `move = English | Japanese | input | note`, inputs in numpad notation
(236A is drawn ↓↘→ + A). Arrows are all drawn from the Japanese UI font so ↓ and ↘ match.
- Buttons: a run of the capitals A B C D S not touching another letter is drawn as round badges in the Neo Geo
  colours (A red, B yellow, C green, D blue, S = any slash grey; menu.cpp `move_input`); "Close" or "N" stay
  text, and a lower-case letter is always text.
- Follow-ups: a leading `>` on the name (one per level: `move = > Second hit | | 236S`, `>> Third hit`), or
  `followup = ...` for one level, draws the move indented under the one above with a hook line
  (`fe_movelist_depth`, `Item::move_depth`). A follow-up is at most one level deeper than the move above it.
  Leading spaces can't indent (lines are trimmed).
- Character ids: 0x802FC863 (player 1) and 0x802FC867 (player 2), `GameInfo::char_id_ram`. The select wheel's
  14 slots give 20 21 03 06 05 0A 00 09 02 01 04 07 08 (and 09 again); the computer's opponents also used
  14 and 18. Haohmaru is 00 and Asura 20 (matched by picture); the rest are not named yet. With the USA BIOS
  the HUD shows English names (e.g. ASRA, HANMA), which could be used.
- Conditions (2026-11-22): tags in braces in the input, `{air} 236S`, `{close} 6C`, `{max} 236236D`, are drawn as
  coloured chips where written (menu.cpp `move_tag` / `tag_chip`). Known tags (movelist.cpp `k_tags`): air, close,
  far, max, rage, down, crouch, run, back, guard, hit, counter, hold, unarmed, taunt: own colour, a Japanese label
  with "Names in 日本語", and their meaning appended to the row's help line. Any other `{word}` is a grey chip in
  capitals. Documented in the starter `tools/data/movelist_sams64_2.ini` (the copy next to the game isn't rewritten).
  Checked with `--menu-test moves` on a test list (`work/moves.png`).
- Devanagari (2026-11-22; Bust Shiki's Sanskrit names, char 19): the UI atlas draws one character at a time,
  which can't render Devanagari, whose vowel signs reorder and whose conjuncts join. fe_ui_d3d11.cpp `next_glyph` now
  takes each run of it (U+0900-097F, A8E0-A8FF, ZWJ/ZWNJ; spaces end a run) and draws it whole with GDI, which
  shapes it, in Nirmala UI (else Mangal / Aparajita), into a taller cell (`Glyph::yoff`) so marks above and below
  aren't clipped. The GDI bitmap grew to 1024x256 for long words. Checked with `BURIKI_POKE=1-99999:802FC863=19`,
  `--menu-test moves` and test keys switching to 日本語: ि, क्ष, र्त, द्म and the rest render correctly.
- Starter lists (2026-11-24): every character of both games, made by `tools/qrac_movelist.py` from the command lists
  at samuraispirits-command.qrac.jp (pages cached in `work/qrac`; `--fetch` downloads missing ones a second apart):
  kinds from the site's groups (通常技 normal, 固有技 command, 必殺技 special, 秘奥義 super, the rest as groups of their
  own), inputs, follow-ups nested, height and ○/× cancel from the notes, "or 怒時AB" as `&ex;`, G不能 as `&ub;`,
  conditions as tags or `{English|日本語}` chips. English move names aren't on the site: `--names` takes them from
  the hand-made list (matched by Japanese name, and its "GC" marks become `&gc;`); the rest show the Japanese name
  (WR 421 of 1,313, SS64 577 of 1,382). Unnamed normals get made-up names ("Crouching A"). Notes the script's
  tables don't know stay Japanese. The hand-made WR list from before is in
  `work/movelist_sams64_2.user-backup-2026-11-24.ini`. Writes `tools/data/movelist_<game>.ini` with
  `--out tools/data` (header from `tools/data/movelist_header.txt`).
- SS64 (`movelist.ini`): the page is there for its common actions (`fe_movelist_available`: char_id_ram, or a
  `[common]` section). Its characters' ids aren't known (no `char_id_ram`), so the sections use placeholder ids
  (two per character, Slash then Bust, in the site's order) and Player 1 / 2 say the character isn't known yet.

#### Kinds, groups, icons, heights (2026-11-24)
- Groups: the rows are a heading per kind (normal moves, command normals, special moves, super moves; colours
  slate, teal, amber, red, after the site's red super heading) and the kind's moves under it, each row tinted in
  its kind's colour with a stripe on the left (menu.cpp, a pass before the highlight). Enter / A on a heading
  folds or unfolds it, Left / Right fold / unfold; kept for the session for every character (`g_folded`). Rows
  are `fe_movelist_count` of the view, not of the moves: `fe_movelist_heading`, `fe_movelist_kind`,
  `fe_movelist_group_*`, `Item::move_row` (index + 1). `MAX_MOVES` is 96 rows.
- Kinds in the file: `kind = normal | command | special | super` for the moves below it, or one move's own key
  (`special = ...` instead of `move = ...`). Follow-ups take their parent's kind. Unmarked moves are guessed from the
  input (`guess_kind`). `group = English | Japanese` makes a group of the section's own (listed after the four).
- Follow-up trees (`┣ ┃ ┗`, as copied from command lists): the level is the column of the last mark (a stack of
  columns per section), so `┣ A`, `┃  ┗ B`, `┃      ┗ C`, `┗ D` give 1, 2, 3, 1. (Counting marks got C wrong.)
- Height and cancel: fields 5 and 6 (`| high | yes`). Drawn in a 190-unit column at the right, only for a
  character with any: the height as a tag chip (new tags high, mid, low, throw, turned; a list `high,high,mid` or
  `mid/low` as one chip, "H·H·M" / "上・上・中"), cancel as ○ / ×. Their meaning goes on the help line.
- `{English|日本語}` chips: a text per language; `split_bar` keeps a `|` inside braces in its field.
- Icons `&name;` (movelist.cpp `k_icons`: close, air, ex, gc, ub): fe_ui_d3d11.cpp `uip_icon` loads
  `icons\<name>.png` (or .bmp / .jpg) next to the exe the first time a name is drawn, scales it to 96 px tall
  with WIC and packs it into a 1024x1024 texture (shader mode 4, slot t3), drawn 30 units tall; a missing file is
  remembered. No file: a chip with the icon's text (CLOSE / 近, AIR / 空中, EX, GC, UNBLOCKABLE / ガード不能) and a
  light border. Placeholder icons for testing: `work/icons` (made by a script; copy to `recomp\icons`).
- "Moves of: Common actions" shows `[common]` (the site's ボタン説明 and 共通動作, and SS64's S・C・S（共通）), with
  English names from the script's table.
- The help line at the bottom wraps (menu.cpp `text_wrapped`): two lines at most, the second cut with "...".
  Long notes used to run off the panel.
- Checked (WR, windowed, muted, `--menu-test moves` + `--test-keys`, `BURIKI_POKE=1-99999:802FC863=10`): headings,
  tints, folding, Bust Haohmaru's nested follow-ups, the icons and the EX fallback (ex.png removed), 日本語 names,
  Common actions, a long help line; SS64's Common actions; SS64 3,000-frame fingerprint unchanged (AEA96BFD898AFBC4).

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
(2026-11-28: renamed "Use character themes in Arcade Mode", and only with a file soundtrack; the fades at a
fight's end now get through at 60 FPS too: see "The user's list of 2026-11-28".)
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

#### Fatalities end the music (2026-11-18)
User: at a fatality the music should stop, but with MP3s it played on. Cause: with "Character themes in
1-player" on, every fade the game sends while a theme plays was ignored, the fatality's included. Logged with
`SAMS_LOGREQ=1` (every request the game sends the board, with its frame) over scripted fights (player 2's health
held low with `BURIKI_POKE=...:8021174C=00000400`, player 1 walking in with heavy slashes): the killing blow turns
the stage flag 0x802FB9BF off, and ~108 frames later, as the cinematic of the opponent cut through starts, the
game sends `00 81`. (The one-off `88 40` at the killing blow doesn't change the board's music; `88 BC` / `88 00`
come at the continue screen and a fight's intro.) Now `wr_keep_music` lets a fade through within 200 frames of
a fight (the flag on for 120 frames or more) ending, while the opponent is still the one fought; the fades as
the first stage starts and those after the next opponent's theme has begun stay ignored. After a fade the theme
stays silent until a song is asked for or the opponent changes. Checked: both fatalities in a 12,000-frame run
fade the theme (an MP3, silent ~160 frames later); the stage-transition fades are still ignored. Test aid:
`SAMS_JUKEBOX_PLAY` now takes a list (`010A,8840,8800`: one request every 300 frames).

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

## Controllers other than Xbox: DirectInput (2026-11-17)

PlayStation and Switch controllers, arcade sticks and other USB / Bluetooth pads now work alongside Xbox
(XInput) pads, for both players and the pause menu (`frontend/fe_input.cpp`). Plain Win32: DirectInput 8,
linked `-ldinput8 -ldxguid` (both static libraries in llvm-mingw; the exe still needs only Windows' DLLs).
- **Finding pads:** a thread of its own with a hidden top-level window enumerates game controllers at the
  start and again 0.5 s after Windows broadcasts `WM_DEVICECHANGE` (enumerating can be slow on some PCs, so
  it never runs on the game's thread). Up to four DirectInput pads. `pad_poll` reads them on the game's
  thread (`Poll` + `GetDeviceState`, under an SRW lock).
- **No pad twice:** XInput pads also appear in DirectInput. A device whose path has `IG_` is XInput's, and so
  is every other device with the same vendor:product: the GameSir pad here brings three more HID interfaces
  (`mi_01&col03`, `mi_01&col04`, `mi_02`) that DirectInput lists as game controllers. Microsoft's own
  pads (vendor 045E) are also left to XInput, and devices with no buttons, or no stick and no hat, are
  skipped. Steam Input or DS4Windows making a virtual Xbox pad for a PlayStation pad still gives two pads
  (hide the real one with HidHide, or turn the tool off).
- **Players:** XInput pads first (slot order), then DirectInput pads in the order they were found; the first
  connected is player 1, the second player 2, as before.
- **Buttons:** each pad's buttons are put onto the Xbox names by position, so bindings, the ready-made
  scheme, controls.ini and the menu's Controls page (remap by pressing a button) work unchanged for any pad:
  bottom face button = A, right = B, left = X, top = Y. PlayStation pads (vendor 054C) number theirs
  Square Cross Circle Triangle L1 R1 L2 R2 Share Options L3 R3 PS Touchpad; Switch pads (057E) and others
  B A Y X / 1 2 3 4, L R ZL ZR, - +, stick clicks, Home Capture. Buttons 13-18 are new sources EX1-EX6
  (`ex1`... in controls.ini). The hat is the D-pad, X/Y the left stick, Z/Rz (or Rx/Ry when there is no
  Z/Rz) the right stick. The menu and its toasts show the buttons in the player's own pad's names (Cross,
  Circle...; B A Y X ZL ZR on Switch; #1 #2 ... on other pads); the Controls page badges show the pad's name.
- **Not checked with a real non-Xbox pad yet** (none here). Checked: the GameSir XInput pad is no longer
  doubled; read through DirectInput instead (`SAMS_DINPUT_ALL=1`) it opens, is polled, the right stick is
  found on Rx/Ry and the sticks rest at 0. SS64's 3,000-frame fingerprint is still AEA96BFD898AFBC4; both
  games build.
- Switches: `SAMS_NO_DINPUT=1` (XInput only), `SAMS_DINPUT_ALL=1` (every pad through DirectInput, XInput not
  used: for trying the DirectInput path with an Xbox pad), `SAMS_PADLOG=1` (log each pad's buttons and
  sticks when they change: the way to check a new pad's numbering).

## GGPO: assessment (2026-11-17): not worth replacing the netplay with

The runtime has its own rollback netplay from ReBuriki (`netplay.cpp`, `savestate.cpp`, `pagestate.cpp`;
`docs/ReBuriki-NOTES.md`, "Online play"). [GGPO](https://github.com/pond3r/ggpo) (MIT) was looked at as a
replacement or wrapper. Conclusion: it would not gain enough for the work, and it does not touch the part
that stops online play on SS64 and Warriors Rage today.
- **What blocks online play here is not the netcode.** States can only be saved and put back at a frame
  boundary where the game waits in its main loop with the same host stack (savestate.h). `netplay.cpp`
  still has Buriki One's wait point (`WAIT_SP` 0x803FFFC0 in `func_800080B0`); each game needs its own
  found and checked, plus the save-memory and sound-board checks. GGPO needs exactly the same.
- **GGPO's model does not fit a recompiled game.** GGPO drives the frame loop: on a rollback it calls
  `load_game_state` and then the game's `advance_frame` callback, which must run one whole frame and return.
  Here the frame is the recompiled game's own native code running on the thread's stack; the runtime only
  gets control at the frame boundary hook, and a rollback is "put the state back, return into the game,
  and let it reach the next boundaries". Running a frame from inside a callback would need the game moved
  onto a fiber (switch to it for a frame, switch back at the boundary), a large change touching hw_events,
  the save-state rules and the stack checks.
- **GGPO assumes every frame can be saved.** It saves each frame in `ggpo_advance_frame` and may roll back to
  any frame in its window, with a fixed maximum prediction. Start-up and scene changes here are not wait
  points, so the netplay already plays them in lockstep and only guesses where a state is kept. GGPO has
  no "this frame cannot be saved" or "wait for confirmed input now"; it would have to be patched.
- **Sound:** the sound board runs forward only and the netplay drops / delivers late the sound commands of
  replayed frames. GGPO knows nothing of this; that code stays either way.
- **What GGPO has that the netplay lacks:** spectators, more than two players, a well-used time-sync
  (frame advantage) scheme, and a sync-test mode. The netplay already has the rest: UDP link, input delay,
  up to 8 frames guessed, resent unacknowledged inputs, memory fingerprints every 60 frames ("OUT OF STEP"),
  build and ROM checks, the host's save memory sent at the start, a simulated bad connection and
  `tools\netplay_test.py`. Its pacing (`pace`) is marked not tuned; GGPO's frame-advantage averaging could be
  copied into it as an idea without the library. Neither does NAT traversal, and GGPO's protocol does not
  link to anything else (Fightcade uses its own fork inside its own emulators), so no outside network to join.
- **Building it:** MSVC/CMake-first C++; a mingw build needs small patches. Not hard, not the issue.
- **If done anyway**, the smallest sound route is a wrapper that leaves GGPO only the input exchange and
  timing and keeps our own states and rollback; that is most of GGPO thrown away.
- **Recommended instead:** find SS64's and Warriors Rage's main-loop wait points (`WAIT_SP` and the function
  per game in `GameInfo`), run `tools\netplay_test.py` on each, then show the Online page for them; later,
  tune `pace` with frame-advantage averaging and add spectators if wanted.
- **Superseded in part (2026-12-03):** see "Rollback netplay for SS64 and Warriors Rage" below (security, wait
  points measured, GekkoNet, the save memory transfer to remove).

## Rollback netplay for SS64 and Warriors Rage (2026-12-03): research and plan, nothing built

Research only. Question: add GGPO-style rollback to the HNG64 recomp for `sams64` and `sams64_2`, under the
user's security rule: **what a player receives may only carry controls and what keeps play smooth** (input frames,
frame numbers and acknowledgements, timing / frame-advantage hints, desync fingerprints). Nothing received may
lead to code running or remote access: no save state or memory from the peer that the game then runs, no scripts
or paths from the network, no settings or files written from peer data. Every packet is parsed with strict bounds
checks and fixed-size fields; anything unexpected is dropped.

### 1. What is there today

The runtime already has rollback netplay, inherited from ReBuriki: `recomp/runtime/netplay.cpp` (session, 710
lines), `savestate.cpp` (whole-machine state), `pagestate.cpp` (Windows write-watch, only changed 4 KB pages
copied). `main.cpp` parses `--netplay-host PORT`, `--netplay-join ADDR[:PORT]`, `--netplay-delay N`; before
`hw_boot` it calls `netplay_start`, and `hw_events` calls `netplay_frame` at every vblank (where controls are
read). Design and test results: `docs/ReBuriki-NOTES.md`, "Save states", "Sound board and rollback", "Online play".
In short: direct UDP, input delay (default 2), up to 8 frames guessed (`MAX_PRED`), 12 saved states, unacknowledged
inputs resent in every packet, RAM fingerprints compared every 60 frames ("OUT OF STEP"), the sound board outside
the rollback (runs forward only; commands from replayed frames de-duplicated, new ones injected late), lockstep
wherever the frame does not end at the main-loop wait point.

Wire protocol (`RBK1`, `PROTO` 1), all packed structs, 5-byte header {u32 magic, u8 type}:
| Type | Sent by | Contents |
|---|---|---|
| HELLO | joiner | u32 proto, u64 content hash (cart 0x04000000-0x05FFFFFF + BIOS), char build[24] |
| CONFIG | host | u8 ok, delay, unlock (Silber), chunks; i64 clock; char reason[96] |
| NV | host | u16 index, len; u8 data[1024] (16 chunks = the host's 16 KB save memory) |
| READY / START / BYE | either | header only |
| INPUT | either | u32 frame, ack, first, t_send, t_echo; u16 hold; u8 count, pad; 3 x {u32 frame, u64 hash}; u16 in[count <= 64] |

**Not usable on SS64 / Warriors Rage as it stands** (the Online page is hidden for them, `menu.cpp` "online play
is left out until it is checked"; the command-line switches still work):
- `WAIT_SP` is Buriki One's 0x803FFFC0. Measured today (`BURIKI_LOGVBL=1`, 6,000 frames, versus script):
  SS64 ends every vblank from about frame 600 on at stack pointer **0x80003F18** (in func_80000BD4, func_800C3594
  or func_800C3604; the game logic runs at 30), Warriors Rage at **0x80007F68** (func_801003D4, func_80102018,
  func_80102088; func_8010046C only, with 60 FPS fights on). With the Buriki value nothing is ever "saveable", so the session silently degrades to lockstep.
- `BUILD` is still "ReBuriki netplay 1" for every game and every build; the content hash catches a different
  game, but not a different recomp build of the same game.
- Host-side hooks added since ReBuriki write game RAM: practice options, training dummy, character picks, versus
  reselect, Warriors Rage 60 FPS, stage pick, debug menu. Most are switched off when `netplay_active()`, but one
  by one (and `SAMS_PRACTICE` from the environment is not), and the ones with their own `static` state (60 FPS,
  practice meters) are not in a save state, so they could never run inside a rollback anyway.

**Against the security rule** (what the current code takes from the peer):
- **The host's save memory is sent to the joiner and copied into the emulated board** (`T_NV`,
  `memcpy(nv, nvbuf, NVRAM_SIZE)`). That is memory from the peer that the game then reads and acts on: exactly
  what the rule forbids. A crafted 16 KB could drive the game's own code down paths nobody tested (indexes into
  tables, jump tables chosen by stored values). The recompiled code's memory accesses go through the runtime's
  region lookup, so this is not a host-memory exploit by itself, but it is the one input with that reach.
- The host's clock (i64) and Unlock Silber flag are applied from the peer. The clock is only used for the
  operator bookkeeping dates (`rtc_read`), Unlock Silber is Buriki-only.
- `CONFIG.reason` (peer text, 96 bytes, NUL-terminated by the receiver) is shown in a dialog.
- Peer controls are 16 bits; `input_sample_frame` takes bits 0..NUM_BTN-1 (stick, 4 buttons, start, coin) and has
  no Service/Test online. Coin and start from the peer are by design (the arcade flow). Bits above NUM_BTN are
  ignored but not rejected.
- Parsing is mostly sound (length checked against the fixed part, `count <= 64`, inputs accepted only in sequence,
  `ack` clamped to what was sent), but: the peer is identified only by source address and port (any spoofed
  datagram from that address is accepted; no session nonce), the receive loop has no rate limit, HELLO is
  accepted from anyone until a peer is chosen, and the joiner treats an INPUT as "start".

What in the 2026-11-17 assessment is now out of date:
- "the netplay already plays them in lockstep and only guesses where a state is kept" is true for Buriki only;
  on SS64/WR there is no state at all until `WAIT_SP` is per game (measured values below).
- It counted "the host's save memory sent at the start" as a feature. Under the security rule it must go.
- It did not consider security at all; the GGPO protocol, read now, fails the rule's parsing requirements (3).
- Its plan ("find the wait points, run `netplay_test.py`, show the Online page") still stands, now with the
  hardening work in front of it, and the wait points are found (below).
- GekkoNet did not exist in the comparison.

### 2. Is rollback feasible here? Yes; measured today

Headless, muted, `--no-throttle`, versus script (both players coin and start, fights from about frame 2,500),
`BURIKI_SAVETEST=2500,8,400,loop,novideo,...` = 400 cycles of "save, play 8 frames, load, play them again,
compare", over 3,200 frames of fights and screens between them. Exes of 2026-12-01 (commit d2b4bec).

| | SS64 | Warriors Rage, fights at 30 | Warriors Rage, "60 FPS fights" on |
|---|---|---|---|
| Cycles (8 frames each) | 400 identical, 0 different, 0 skipped | 150: 27 identical, **0 different**, 123 skipped | 400: 10 identical, **390 different** |
| Save, full copy, board left out | 1.0-1.1 ms | 1.1 ms | 1.0 ms |
| Load | 0.9-1.0 ms | 1.0 ms | 0.9 ms |
| Replayed frame, no picture, board left out | **0.6 ms** | **0.64 ms** | 0.69 ms |
| Replayed frame, board in the state and run | 1.7-1.8 ms | 2.2 ms | 2.3 ms |
| Ordinary frame, headless (software picture) | 4.0 ms | 4.9 ms | 4.9 ms |
| State size | 19.7 MB (23.8 MB with the sound board) | same | same |

(The savetest copies the whole state; netplay copies only changed pages, 0.14 ms a save in Buriki. Save "worst"
values of 9-11 ms are the first save, when the buffer is allocated.)

**Warriors Rage with "60 FPS fights" is not rollback-safe**: `wr60_frame` keeps `static` state on the host side
(`clear_frames`, `forced`, the clock / rage / life "every other step" trackers) that is not in a save state, so a
replay differs from the first pass. Online it is already switched off (`!netplay_active()`), and the user's
`recomp\settings.ini` has `fights_60fps = 1`, **which headless test runs also load**: that is why the first WR
runs failed. With `--set fights_60fps=0` WR is deterministic. (Test hygiene: headless runs are not independent of
the player's settings.ini; worth a `--set` in every scripted test or a headless default.) If 60 FPS fights online
are ever wanted, those trackers must live in emulated memory or in the saved state.

**Warriors Rage's frame ends in three places**: at 30, the vblank arrives in func_801003D4 (every other frame),
func_80102018 or func_80102088, all at stack pointer 0x80007F68 but at different host return addresses (`site`).
A state can only be loaded at the same site, so 123 of 150 cycles could not be loaded 8 frames later. SS64 has
the same pattern (func_80000BD4 / func_800C3594 / func_800C3604 at 0x80003F18) but the test happened to save in
func_80000BD4, which comes every other frame exactly, so every 8-frame cycle matched. The netplay copes (it keeps
states for each site and rolls back at the next boundary that matches; until then it postpones), but it means
deeper rollbacks and more postponing. The fix is in step 1 of the plan: make the frame boundary that netplay uses
always the same site, e.g. act on a vblank only when the game reaches its idle wait (one function, one site), or
key the states by (site, stack pointer) and save at every boundary.

- **Determinism:** every cycle that could be loaded was identical, frame by frame (RAM fingerprint per frame in
  the `hash` runs) and the whole machine at the end, except WR with 60 FPS fights (above). Repeated plain
  6,000-frame runs gave the same fingerprints (SS64 560CF84A117FF816, WR at 30 3973A5EEB81AE790 with this
  script); SS64's 3,000-frame attract fingerprint is still AEA96BFD898AFBC4.
- **What a state holds** (`hw_state`, `sound_state`, `io_board_state`, `input_state`): every writable region
  (16 MB main RAM, video/sprite/tilemap/palette, framebuffer region, 4 MB sound RAM, save memory, dual-port RAM,
  registers), the R4300 `recomp_context`, TLB, interrupts, DMA and timing; the V53A sound CPU and L7A1045 as raw
  objects plus 128 KB sample RAM; the TLCS-870 I/O board MCU. The 3D renderer and the 2D picture are rebuilt
  every frame and not saved. 19.7 MB without the sound board, about 24 MB with it; netplay copies only the
  changed pages (about 275 KB a frame in a Buriki fight).
- **Sound:** as in Buriki, the sound board can stay out of the rollback (`nosound` cycles identical). In the
  netplay the board runs forward and the commands are reconciled. The arranged soundtrack (`music.cpp`) is also
  forward-only host audio and needs nothing.
- **Cost:** one replayed frame without drawing or sound is about 0.6 ms; an 8-frame rollback is then about
  1 ms load + 8 x 0.65 + the live frame (4-5 ms) + a page save (about 0.15 ms) = roughly 11 ms, inside a 16.7 ms
  frame with room for the graphics card. Keeping the sound board in the rollback (2.2 ms a frame) would make
  8 frames about 23 ms: too much, so it stays out, as in Buriki.
- **The stack rule:** a state can only be loaded where the host stack is the same, i.e. at the main-loop wait.
  Every vblank from about frame 600 on ended at the one stack pointer per game (0x80003F18 / 0x80007F68), so no
  frame is unsaveable for stack reasons; the site issue above is the only limit.
- **30 FPS logic:** both games run their logic every other vblank. Rollback still works per vblank (inputs are
  latched per vblank; a guess on the "off" vblank is often harmless). Nothing to change; just means mispredicts
  cost half as much game logic as they could.

### 3. GGPO, GekkoNet, or our own

**GGPO SDK** (pond3r/ggpo, MIT; read `udp_msg.h`, `udp_proto.cpp`, `udp.cpp`, `bitvector.cpp` today):
- Messages: header {u16 magic, u16 sequence, u8 type}; SyncRequest {u32 random}, SyncReply {u32 random},
  Input {4 x connect status (1-bit disconnected, 31-bit last frame), u32 start_frame, 1-bit disconnect request,
  31-bit ack_frame, u16 num_bits, u8 input_size, u8 bits[4096/8]}, QualityReport {i8 frame advantage, u32 ping},
  QualityReply {u32 pong}, KeepAlive, InputAck {31-bit ack}. No state, no free payload.
- What it would accept from a peer, and why that fails the rule: **the datagram length is never compared with
  the message type's size** (a 5-byte packet is read as a full Input); **`num_bits` (u16, up to 65,535) is not
  checked against the 4,096-bit array or the packet**, and the decoder reads bits until it says stop, so a peer
  makes it read past the buffer; `input_size` is not checked against the session's; `start_frame`, frame numbers
  in the connect status and `ack_frame` are not range-checked, and several `ASSERT`s on them are reachable from
  peer data (a crash in a debug build, undefined behaviour in release); unknown types hit `ASSERT(FALSE)`; before
  sync completes the expected magic is 0; there is no game, version or checksum in the handshake.
- It also drives the frame loop through callbacks (`advance_frame` must run one whole frame and return), which
  does not fit native code that only gives control back at the vblank hook (2026-11-17 assessment, still true).
- Verdict: usable only as a source of ideas (frame-advantage averaging, quality reports). Its parser would have to
  be rewritten to pass the rule; by then it is our own layer.

**GekkoNet** (HeatXD/GekkoNet, BSD-2-Clause, C++20, CMake, no tagged releases; its README lists 3sx and bsnes-netplay as users):
- Event model: `gekko_update_session` returns Save / Load / Advance events and the game carries them out itself.
  That fits our hook better than GGPO's callbacks, but it still assumes any frame can be saved and loaded; it has
  no "not at a wait point, wait for real inputs".
- Messages: header {u8 type, u32 magic} + a `zpp_bits` variant: Inputs / SpectatorInputs {frame, u16 count,
  u16 total_size, bool compressed, vector<u8> inputs}, InputAck {frame, i8 advantage}, SyncRequest/Response
  {u32 random}, SessionHealth {frame, u32 checksum}, NetworkHealth {u64 time, bool}, Disconnect,
  DisconnectClaim {player, frames, vector<u8> inputs}, **SpectatorState {frame, u32 total, u32 offset,
  vector<u8> state}** (the whole game state, in chunks, for late spectators).
- What it accepts: variable-length vectors with a 64 KB allocation cap; inputs checked against
  count x players x input size with 64-bit maths; sequential frames only; magic checked. Gaps found by reading:
  `total_size` unchecked, the RLE decoder's output not capped, per-peer checksum map growth from future frames
  unverified, no source authentication beyond a cleartext u32 magic, echo of health packets with no rate limit.
- **SpectatorState is a save state received from the network and loaded by the game: forbidden by the rule.**
  It would have to be compiled out, and the rest re-audited after every upgrade.
- Verdict: the best of the libraries, but variable-length, library-defined parsing plus a state-transfer
  message means we would be trusting code we do not own on the one surface the rule cares about.

**Our own layer (the existing `netplay.cpp`, hardened):** it already has every piece GGPO would add except
spectators, more than two players and a tuned time sync; it already copes with frames that cannot be saved and
with the sound board; its packets are small, fixed and ours. **Recommended.**

### 4. Threat model and packet design

Assets: the player's PC (no code execution, no file writes, no reads of files or memory sent back), the game's
fairness (secondary: a peer can always play badly or cheat with its own inputs; that is out of scope), and
availability (a peer or an off-path attacker can end a session; that is acceptable, crashing or hanging the
program is not).

Attackers: (a) the other player, fully in control of their packets; (b) anyone on the path (can read and
change packets: no confidentiality is promised; inputs are not secret); (c) off-path senders spoofing the peer's
address and port; (d) anyone scanning the host's open UDP port while it waits.

Rules:
1. **Nothing but this list is ever read from a packet:** controls (u16, only the defined bits), frame numbers,
   acknowledgements, timestamps for the ping, an i8 frame-advantage hint, u64 fingerprints with their frame,
   protocol / build / content identifiers to compare, a session nonce, a goodbye, and (host to joiner, once) the
   session settings of rule 2a as small option numbers. No strings, no paths, no memory, no states, no counts
   that size an allocation.
2. **Session parameters are never taken from the peer**: save memory = a clean default image built locally
   (the game's own factory settings: start both sides with no save memory, `--no-nvram`, so the game initialises
   it itself, identically on both); the clock = fixed (all zeros, as in headless runs; only bookkeeping dates read
   it); operator settings = defaults (or a small fixed list of named presets, each side applying its own copy of
   the preset by number, refusing if the numbers differ); input delay = each side's own choice for its own inputs
   (as GGPO does), sent only as a hint and clamped 0..8. Neither side ever writes anything to disk because of
   the peer.
2a. **Exception agreed with the user (2026-12-03): the host's game-play settings for the session.** The user
   accepts settings from the host for this session of this app, provided they are session-only, do not outlive
   the app being closed or the connection dropping, and touch nothing that is not specifically about playing the
   game. Design:
   - **What is sent:** one fixed-size SETTINGS packet, host to joiner, during the handshake: format version,
     setting count, one u8 per entry of the game's own operator-settings table (`k_settings` in
     `games/sams64.cpp` / `games/sams64_2.cpp`: free play, difficulty, continue, rounds to win 1P / VS, violence,
     VS mode, 1 coin VS, credit display, attract sound), each the *index* of the chosen value, and a u8 of flags
     for host-side play options on a fixed list (bit 0: Warriors Rage 60 FPS fights, only once step 8 makes it
     rollback-safe). Nothing else: no offsets, no raw bytes, no text.
   - **Checks on the joiner:** `len == sizeof`, format version equal, count equal to this build's own table
     size, every value `< count` from the joiner's own table, unknown flag bits zero. Any failure: the session
     does not start (reason code, the joiner's own message). The values are applied by the joiner's own code
     (`fe_setting_set` / `setting_written`, which keep Warriors Rage's second copy and checksum right) to a fresh
     default save memory, at offsets from its own table only.
   - **Session-only:** held in memory, never written: the joiner's save memory file is already not used online
     (`nvram = nullptr` in `main.cpp`); the session settings sit in a separate overlay, not in `g_settings`, so
     `settings.ini` and `nvram.bin` cannot pick them up; the menu rows stay locked while online. When the
     session ends (leave, peer gone, connection lost, error) the program restarts for ordinary play as it does
     now (`fe_relaunch`), so the player's own settings and save memory come back; closing the app leaves nothing
     behind. A test checks that `settings.ini` and `nvram.bin` are byte-identical before and after a session.
   - **Shown to the joiner:** the joining screen lists the host's choices in the joiner's own words
     ("Difficulty: Hard, Rounds to win, versus: 3, ..."), and the joiner can decline.
   - **Not sent:** region / language (needs a restart: compared in HELLO), coin rates, high scores and
     bookkeeping (both start from the default save memory), the clock (fixed), anything about display, audio,
     controls, paths or files. The host also never receives settings from the joiner.
3. **Handshake compares, never loads.** HELLO carries: protocol version, game id (`sams64` / `sams64_2`), a build
   id (hash of the exe's code section, or the git commit baked in at build time), the ROM content hash, a preset
   number (replaced by the SETTINGS packet of rule 2a) and a random 64-bit nonce. Each side computes its own values and compares; a mismatch gives a fixed
   reason code (u8) and both sides show their own message text for that code. The two nonces form the session id
   that every later packet must carry.
4. **Fixed-size datagrams per type**, parsed with `len == sizeof(T)` (not `>=`), magic + protocol + type + session
   id checked first, then every field range-checked: `count <= 32`, `first` within [known - 64, known + 64],
   frames within a window of the local frame, `ack` no greater than what was sent, advantage clamped, input bits
   masked to the defined ones (unknown bits = drop the packet, not just ignore them). No pointer or index into any
   array is ever taken from the packet without a modulo or a range check against a constant.
5. **Whitelist:** HELLO, HELLO_REPLY (accept / reason code), SETTINGS (host to joiner, handshake only), READY,
   INPUT, BYE. Anything else: dropped, counted.
6. **Source pinning and nonce:** after the handshake only datagrams from the peer's address and port with the
   session id are read. This stops off-path injection (they would need the nonce); on-path attackers can still
   change packets. Optional later: a per-session key from an X25519 exchange and a MAC on each packet (libsodium,
   ISC) if that matters; the rule does not need it.
7. **Rate limits:** read at most N (say 64) datagrams per poll; a peer sending more than about 4 x the expected
   rate (60 a second) for several seconds is disconnected; the host while waiting answers each new address at
   most once a second and keeps no state for it beyond a small fixed table (no amplification: the reply is no
   larger than the request).
8. **Bad data:** drop silently and count by reason. After K malformed packets from the pinned peer (say 32 in a
   session), end the session with "The connection was not reliable" and go back to ordinary play. Never assert,
   never abort on peer data.
9. **Desync:** fingerprints only compared, never "corrected" from the peer. A mismatch ends the session with
   "The two games went out of step" (and logs locally).
10. **No address from the network is ever contacted** except the one the user typed (joiner) or the one that
   sent a valid HELLO (host). No relay or lobby lists from peers.
11. **Tests:** a fuzz harness that feeds the parser random and mutated datagrams (truncated, extended, every
   field at its extremes) under AddressSanitizer / UBSan where the toolchain allows, plus the existing
   `netplay_test.py` with `BURIKI_NET_SIM`.

NAT and relays: today it is a direct link; the host forwards a UDP port (the Online page says so). Options, in
rising cost: (a) keep port forwarding; (b) UDP hole punching through a tiny rendezvous server that only swaps
the two public addresses (it sees addresses, nothing else; needs a server we run); (c) a relay (TURN-style, or a
user-run one) that forwards the same packets. With (b) and (c) the relay is just another on-path party: the
packet rules above already assume that, nothing it sends is trusted beyond them, and it adds no new message
types. A VPN overlay the players run themselves (Tailscale, ZeroTier, Radmin) works today with no code. Steam
Networking or similar SDKs bring their own identity and relays but tie the build to them; not recommended here.

### 5. Recommendation and steps

Keep and harden our own layer; do not adopt GGPO or GekkoNet. Borrow GGPO's frame-advantage averaging for `pace`.

1. **Per-game wait point**: move `WAIT_SP` into `GameInfo` (`game.h`): SS64 0x80003F18, Warriors Rage
   0x80007F68; Buriki keeps 0x803FFFC0. Then one frame-boundary site per game (see "three places" above), so
   any saved state can be loaded at any later boundary. `netplay_test.py` needs the exe as a parameter (it already
   has `--exe`), its scripts in these games' control names, and `--set fights_60fps=0`. Done = rollbacks (not only
   waits) on both games, 0 postponed, fingerprints equal to a solo run of the merged scripts.
2. **Session without the peer's memory**: drop `T_NV`, the clock and Unlock Silber from CONFIG; both sides start
   from no save memory (or a built-in default image) and a fixed clock, then apply the host's SETTINGS packet
   (rule 2a; agreed with the user 2026-12-03), so online games still play with the host's operator settings.
   Done = a session with non-default host settings plays them on both sides, no OUT OF STEP, and the joiner's
   `settings.ini` / `nvram.bin` unchanged afterwards.
3. **New protocol `HNG2`**: the whitelist, fixed sizes with `len == sizeof`, session nonce, build id from the
   build, reason codes instead of text, input bits masked, rate limits, malformed-packet counter, no asserts on
   peer data. Bump `BUILD` automatically from the build.
4. **One switch for "sync-safe"**: a single function that every host-side hook writing game RAM consults
   (`netplay_active()` checks today are scattered); include `SAMS_PRACTICE` and any env-driven hook; a test that
   runs a netplay session with every menu option set on one side only and expects no OUT OF STEP.
5. **Fuzz and soak**: a parser fuzz target (standalone, no game) and `netplay_test.py` for both games (perfect
   link, 50 ms + 20 / 5 % loss, 120 ms + 40 / 10 %), checking fingerprints against a merged-script solo run.
6. **Show the Online page** for SS64 and Warriors Rage once 1-5 pass; label it experimental.
7. Later, optional: time sync from GGPO's averaging, a rendezvous server for hole punching, spectators (inputs
   only, never a state: a spectator joins at power-on or not at all), packet MACs.
8. **Warriors Rage 60 FPS fights online** (looks feasible, untested). What breaks it today is only `wr60_frame`'s
   host-side `static` state (`forced`, `clear_frames`, the clock / rage / life "every other step" trackers),
   which a rollback does not put back. Fix: a per-game save-state callback (e.g. `GameInfo::state(StateIO&)`,
   called from `savestate_machine`) holding those few dozen bytes; the hook reads only game memory and that
   state, so replays should then be exact. In its favour: with 60 FPS on, every WR frame ended in one function
   (func_8010046C, stack 0x80007F68), so the "three places" problem goes away, and a replayed frame cost
   0.69 ms against 0.64 at 30. Costs: more frames where a wrong guess changes the game, so more (not deeper)
   rollbacks. Both players must have the setting the same: compared in the handshake as part of the preset,
   never taken from the peer. First check: `BURIKI_SAVETEST=2500,8,400,loop,novideo,nosound` with
   `--set fights_60fps=1` after the change must give 400 of 400 identical (today 10 of 400). SS64 has no 60 FPS
   mode.

### Implementation, first pass (2026-12-04): steps 1-5 done, headless-tested; windowed screens not yet tried

What was built (`recomp/runtime/netplay.cpp` rewritten around the old session logic; `netplay.h`, `main.cpp`,
`hw.cpp`, `fe_menu_host.cpp`; `tools/netplay_test.py` updated, `tools/netplay_fuzz.py` new):
- **Wait points per game** (`wait_sp_for_game`, by `g_game.name`): Buriki 0x803FFFC0, SS64 0x80003F18, WR
  0x80007F68. **Several frame-end places**: states are kept per place (`site`); the ring (16) never drops the
  newest state of each place that a rollback may need; a rollback at a rare place whose newest state is more than
  2 frames older than the newest state of any place waits up to 4 boundaries for a better one (`postpone_since`);
  a guess is allowed only with a state no more than `MAX_PRED` frames old (in long unsaveable stretches the game
  plays in step instead of guessing far ahead).
- **Protocol `HNG2`** (proto 2; 3 since INPUT's padding byte became the pacing `lead`, below), every packet a fixed size checked with `==`, header {magic, type, proto, zero,
  u64 session}: HELLO 72 B (game name, exe-file hash, ROM hash, BIOS hash, region, random nonce), REJECT 24 B
  (reason code, host region: the joiner shows its own text), SETTINGS 72 B (host to joiner: both nonces, version,
  input delay 0..8, count, flags, one option number per entry of the game's own settings table), READY, INPUT
  (76 B + 2 per control frame, count <= 64), BYE. Session id = mix of both nonces; after the handshake only the
  pinned address with that id is read. INPUT checks: control bits only the 10 defined ones; `ack` <= what was
  sent; `first` in 1..received+1; frame numbers no more than 1,000 ahead; controls kept at most ~80 frames ahead.
  At most 64 datagrams read per poll; over 600 a second for 3 seconds, or 64 malformed packets, ends the session
  with a message; the host answers a stranger at most once a second, never with more bytes than it sent.
  No text, memory, state, path or file crosses the link. `stderr` is unbuffered online (logs survive a kill).
- **Session settings (rule 2a)**: online, neither copy loads or saves `nvram.bin` (both start blank; the game sets
  up its defaults identically). The host reads its option numbers from its own `nvram.bin` (read only; an option
  it doesn't have = the game's default); the joiner checks them against its own table and shows them in its own
  words before joining (Esc declines). Both write them at the same frame (`g_game.boot_frames`: SS64 1350, WR
  1200), again inside a replay that crosses it. Nothing is written to `settings.ini` or `nvram.bin`; leaving or
  losing the session restarts for ordinary play. Practice options are off online (not called, `g_practice` cleared
  in memory); the clock is fixed (2000-01-01).
- **Region mismatch**: the host compares the joiner's region with its own; the joiner is told "The host plays the
  X version. Your game is set to Y" and asked "Restart in X to join? (For this online game only)". Enter restarts
  it with `--netplay-join ADDR:PORT --netplay-region N` (the host's BIOS for that run, winning over `--bios`; not
  saved; `fe_relaunch` drops it again when the session ends). If that BIOS file is missing it says so instead.
  The host's waiting screen says a player tried to join with X and has been asked to restart in the host's
  language, plus a toast.
- Still Buriki-capable (Unlock Silber travels as a flag), but Buriki's settings table isn't in `g_game.settings`,
  so a Buriki session uses the game's defaults.

Tests (headless, `tools\netplay_test.py`; pass = host, joiner and an ordinary run of the merged scripts end with
the same RAM and every memory comparison on the way matched; all with `--set fights_60fps=0 versus_reselect=0
single_player_themes=0`, which the script now passes, since headless runs follow `settings.ini`):

| Run (5,000 frames unless noted) | Rollbacks host / joiner | Longest rollback | Result |
|---|---|---|---|
| SS64, 4,000, perfect link, fast | 28 / 13 | 3.2 ms | pass, 56 of 56 |
| WR, 4,000, perfect link, fast | 215 / 52 | 13.8 ms | pass, 56 of 56 |
| SS64, 50 ms +20, 5 % loss | 390 / 282 | 27.6 ms (39 frames) | pass, 73 of 73 |
| WR, 50 ms +20, 5 % loss | 402 / 402 | 29.4 ms (44 frames) | pass, 73 of 73 |
| SS64, 120 ms +40, 10 % loss, fast | 373 / 390 | 53.2 ms (80 frames) | pass, 48 of 48 |
| WR, 120 ms +40, 10 % loss, fast | 382 / 398 | 23.7 ms | pass, 73 of 73 |
| SS64, delay 0, 30 ms +10, 2 % loss | 348 / 412 | 34.3 ms | pass, 73 of 73 |
| SS64, host settings from a save file (Hardest, versus 4 rounds, free play) | | | pass: both apply them at 1350 |

`tools\netplay_fuzz.py` (a proxy between the two copies damaging packets; a stranger sending HELLOs and junk):
`handshake` (strangers turned away: "different versions", "already playing"), `shape` (5 % damaged: each dropped
and counted, the session ended at 64 with "sent data this game does not accept", the other side "left"),
`controls` (well-formed packets with other controls: OUT OF STEP from the first comparison), `mixed`. No crash or
hang in any. Region: a USA joiner against a Japan host is turned away with the region message on both sides; the
same joiner started with `--netplay-region 0` (and even `--bios bios_us.bin`) boots the Japan BIOS and plays.
SS64's 3,000-frame attract fingerprint is still AEA96BFD898AFBC4.

Not done / open:
- ~~Windowed screens not tried~~: checked 2026-12-04, see "Windowed screens" below.
- ~~Deep rollbacks~~: fixed 2026-12-04, see "One frame-end place" below (deepest now 8-10 frames at 300 ms ping).
- ~~`pace` untuned~~: done 2026-12-04, see "Pacing" below.
- ~~Online page hidden for SS64 and WR (step 6)~~: shown since 2026-12-04, after the windowed checks. It is added
  to a game's pages when `netplay_supported()` (a known wait point: SS64, WR), before System. That makes eight
  pages there, so the tab row narrows its gaps (44 down to 20 at most) to keep the E / RB hint inside the panel.
- Offline-only gameplay options that a host might want online: versus reselect (WR, on by default) and 60 FPS
  fights. Both need their host-side `static` state in the save state first (step 8), then a SETTINGS flag bit.

### One frame-end place (2026-12-04): deep rollbacks fixed

Measured with a probe calling hw_events every tick around the vblank (now `SAMS_VBLSITES=1`, which prints where
each frame ended): at 30 fps each game frame spans two vblanks. The first lands in the wait for the vblank interrupt,
always at one place. The second lands in a 6-tick idle loop at the main-loop stack pointer, at any of its 6 places
(SS64: calls of func_800C3594 / func_800C3604 and the loop's own labels; WR: func_80102018 / func_80102088). A
state loads only at the place it was saved, so a rollback from one of those often had no state to load, which
caused the postponing and the deep rollbacks.

Fix (`hw.cpp`, the vblank hold; `netplay_set_vblank_hold` in `netplay.cpp`): online, a vblank that comes due while
the game is at its main-loop stack pointer (not in an interrupt) waits until the game next enters one function of
that loop (SS64 func_800C3604, WR func_80102088: leaves called once a pass), at most 64 ticks. Then frames end at
two places, alternating, so the state a rollback needs is at most one frame older. Both copies do the same, so
it is deterministic. The vblank moves by at most a few ticks of about 45,000 a frame, and only online. With
`SAMS_VBLHOLD=1` an ordinary run does the same; `netplay_test.py` sets it for the solo run it compares with.
Offline nothing changes: SS64's 3,000-frame attract fingerprint is still AEA96BFD898AFBC4. In a 5,000-frame run,
the frames that ended at the wait point ended at 2 places (SS64 2,225 / 2,161, plus 44 rare ones; WR 2,197 / 2,193).

| Run (as in the table above) | Rollbacks host / joiner | Deepest | Longest rollback | Result |
|---|---|---|---|---|
| SS64, 4,000, perfect link, fast | 35 / 5 | 2 | 2.1 ms | pass, 56 of 56 |
| WR, 4,000, perfect link, fast | 221 / 61 | 8 | 8.1 ms | pass, 56 of 56 |
| SS64, 50 ms +20, 5 % loss | 404 / 154 | 8 | 6.8 ms | pass, 73 of 73 |
| WR, 50 ms +20, 5 % loss | 166 / 415 | 8 | 6.6 ms | pass, 73 of 73 |
| SS64, 120 ms +40, 10 % loss, fast | 387 / 400 | 8 | 8.6 ms (was 53 ms / 80 frames) | pass, 73 of 73 |
| WR, 120 ms +40, 10 % loss, fast | 381 / 404 | 10 | 8.5 ms | pass, 73 of 73 |
| SS64, delay 0, 30 ms +10, 2 % loss | 392 / 417 | 7 | 6.8 ms | pass, 73 of 73 |

(The delay-0 run's first try had one 498 ms rollback of at most 8 frames: a stall on the PC, gone on the rerun.)
Postponements are now rare (0-18 a run, from frames that end elsewhere, e.g. busy frames or the rare places).
WR's perfect-link run rolls back more than SS64's because its "theirs" frames come in bursts.

### Pacing (2026-12-04): GGPO-style, and it now actually slows the copy that is ahead

The first `pace()` slept 1-8 ms in any frame where this copy seemed ahead. **It did nothing**, because both frame
timers keep a fixed schedule and make lost time up: the headless one (`n.next_tick`) only resyncs after 100 ms
behind, and the window's `timer_pace` only after 4 frames. With vsync, a frame has enough slack that a short sleep
still makes the same vblank. So one side stayed ahead for a whole session: in the tests the host replayed 727
frames and the joiner 1,762 (SS64, 140 ms ping), or 2,354 against 208 (WR).

Now (`pace()` in `netplay.cpp`, `fe_pace_skipped_frame` in `fe_window.cpp`): every frame, this copy's lead =
its frame number minus the other's estimated now (the newest packet's frame + (time since + half the ping) /
frame time). No new packet field: each side works it out for itself. It is averaged over 60 frames (1 s), and if
the average is 1 frame or more, the copy stands still for one whole frame. It keeps polling and the window keeps
answering, and the frame timer is moved on a frame so it doesn't hurry to make up the time. At most 1 frame in 60. A
PC that can't keep up makes the other wait rather than slow down for good. Tried first: 15 frames and 0.75, which
balanced the sides but stood still ~85 times a run on both sides from noise (a repeated frame about once a second
in a window); then skipping windows that contained a wait, which never corrected at 300 ms ping (the side ahead
waits nearly every window). `SAMS_NETPACE=old` brings back the first version for comparisons (`netplay_test.py`
passes it through). The end-of-run log has a `pace:` line (average lead, either way, frames stood still), and
the progress lines show "stood still".

| Run (5,000 frames, throttled) | Frames replayed host / joiner, old → new | Waited host + joiner, old → new | Stood still (new) |
|---|---|---|---|
| SS64, 50 ms +20, 5 % loss | 727 / 1,762 → 1,251 / 1,179 | 25.7 s → 25.5 s | 1 / 1 |
| WR, 50 ms +20, 5 % loss | 2,354 / 208 → 1,100 / 1,282 | 28.7 s → 27.8 s | 2 / 0 |
| SS64, 120 ms +40, 10 % loss | 2,714 / 3,132 → 2,982 / 3,036 | 78.8 s → 67.3 s | 0 / 2 |
| WR, 120 ms +40, 10 % loss | 2,766 / 3,016 → 2,978 / 3,078 | 85.7 s → 71.0 s | 1 / 0 |
| SS64, delay 0, 30 ms +10, 2 % | 1,278 / 1,717 → 1,241 / 1,597 | 56.5 s → 57.3 s | 14 / 12 |
| SS64, uneven (host 20 ms, joiner 120 ms) | 1,268 / 2,012 → 1,506 / 1,748 | 31.3 s → 30.5 s | 7 / 1 |

All pass (same RAM as the solo run, every memory comparison matched). Delay 0 stands still most (14 / 12 in
5,000 frames, about one every 6 s): with no delay every packet's jitter shows in the estimate. The waiting is mostly the boot, which
plays in step (no frame there can be saved, so no guesses): about 12 s at 140 ms ping and 27 s at 300 ms before
frame 600, against little after it. Making the boot frames saveable, or starting online play from a later frame,
would remove most of it. (Done the same day: next section.)

### Boot without waiting, and a lead hint (2026-12-04)

**Boot**: until frames can be saved steadily, a guess there could never be undone, so the copies played the boot
in step, a round trip a frame. Now (`netplay.cpp`, `n.booting`) both sides' controls are nothing by agreement
until `BOOT_SAVEABLE` (60) saveable frames in a row. Each copy samples nothing, the other side's controls count as
nothing whatever arrives, and nobody waits. Each copy plays the boot at its own pace, and they meet at the end.
The end frame is the same on both, since the boot is deterministic: SS64 667, WR 668. Not "the first saveable
frame": SS64 can be saved at 123-165 inside its boot, then not until ~603 (measured with `SAMS_VBLSITES`). Once a
copy knows where the boot ended, non-zero controls the other sends for those frames are malformed. Before that,
they can't count as a wrong guess: the fuzz run had found an endless postponement from damaged boot controls,
since no state exists to undo them from. Effect for players: buttons do nothing for the first ~11 s online (the
boot screens). A game with no known wait point never boots (`n.booting = false`) and plays in step as before.

**Lead hint (PROTO 3)**: with the boot no longer lining the copies up, both sides read themselves as ahead by
~0.3-1 frame in every run. That is a bias both estimates share: each reads packets once a frame, so each sees the
other about half a frame late. So the INPUT packet's padding byte is now `int8_t lead`: the sender's own lead,
smoothed (an EMA over 30 frames), in quarter frames. `pace()` uses half the difference of the two figures, which
cancels the shared part (GGPO does this too), and stands still at 0.75 frames or more. The peer's figure is only a
hint: any value is accepted, clamped to +-8 frames, and at worst makes this copy stand still once a second.

| Run (5,000 frames) | Waited host + joiner: before boot change → now | Stood still host / joiner |
|---|---|---|
| SS64, 50 ms +20, 5 % loss | 25.5 s → 1.7 s | 5 / 0 |
| WR, 50 ms +20, 5 % loss | 27.8 s → 1.5 s | 7 / 0 |
| SS64, 120 ms +40, 10 % loss | 67.3 s → 13.9 s | 9 / 0 |
| WR, 120 ms +40, 10 % loss | 71.0 s → 12.2 s | 12 / 0 |
| SS64, delay 0, 30 ms +10, 2 % | 57.3 s → 2.8 s | 4 / 0 |
| SS64, uneven (host 20 ms, joiner 120 ms) | 30.5 s → 2.0 s | 7 / 0 |

All pass (same RAM as the solo run, every memory comparison the same), including both perfect-link fast runs.
Fuzz (`shape`, `mixed`, `controls`): no crash or hang; damaged sessions end at 64 malformed packets as before,
and `controls` (well-formed, other buttons) is caught as OUT OF STEP (frame 840, just after the boot). The
host still keeps a lead just under the 0.75 threshold (its raw figure ~+1, the joiner's ~-0.5), so it replays
somewhat more than the joiner on some links (SS64 at 140 ms: 1,415 against 924 frames).

`PACE_LEAD` 0.5 tried (same six runs) and dropped: the replay gap just changed sides (SS64 140 ms 1,020 / 1,376;
WR 140 ms 1,030 / 1,352; delay 0 1,246 / 1,624), while stand-stills rose in four of six runs (WR 140 ms 12 / 6,
delay 0 8 / 4). Waits were the same (0.7-1.7 s per side at 140 ms, 4-9 s at 300 ms). So the gap is not a pacing
lead: a copy rolls back when the *other* player's controls change, so the two test scripts' button changes
decide it. 0.75 stays.

### Windowed screens (2026-12-04)

Checked with two SS64 windows on one PC (`--no-sound --set display_mode=0 --set window_size=1`, host
`--netplay-host 7683`, joiner `--netplay-join 127.0.0.1:7683`): the region question and the restart in the host's
region, the host's waiting screen with its address note, the joiner's settings screen, connecting, both copies in
step, the host's end screen when the joiner closes, and "The two games went out of step" (made on purpose with
`BURIKI_POKE=1800-1800:80300000=5A` on the joiner only: both sides OUT OF STEP at the frame-1860 comparison, both
show the end screen, Enter restarts into ordinary play). Fixed on the way:
- The dialogs' key hints show Esc too: a `fe_dialog_frame` label may hold a second key, `"Join\tEsc\tDon't join"`.
- **Closing the window online crashed** (C0000005 in `hw_report`) and the other side said "lost", not "left". The
  end-of-run summary online has ~2,200 more lines (a `1F804xxx` UNMAPPED entry per word the session's save memory
  setup touches) and, written a line at a time, took 3-8 s. The stuck-game watchdog fired meanwhile, its
  `hw_fatal` called `exit` on its own thread, and that exit freed the table the main thread was still printing
  (the crash then ended the process before the goodbye went out). Now `fe_quit` says goodbye first
  (`netplay_finish`, also before a restart lets go of the log), marks the exit as meant (`hw_note_exiting`, which
  the watchdog checks), and `hw_report` builds the summary in memory and writes it once: the close takes ~0.1 s.
- **"Connected" toast never seen**: it was given before the start-up ran unseen to frame 1350, and had faded by
  then. `netplay_frame` now shows it on the first frame shown (`n.connect_toast`, once `video_turbo_active()` is
  false).

## SS64 win quotes and 2D pictures (2026-11-17): extracted

Output (ROM-derived, git-ignored): `work/ss_winquotes/out/quotes/` (46 PNGs, Japanese left and English right
at their screen positions, in-game colours; `quotes.txt` transcribes both languages; `index.txt` gives layout
addresses and picture ids) and `work/ss_winquotes/out/pictures/` (every sprite picture, see below). Scripts are
in `work/ss_winquotes/` (`frames.py`, `quotes.py`, `final_quotes.py`, `export_all.py`, `runchar.sh`).

### When a quote shows
After the KO, instead of the win pose, the camera spirals in on the winner, the picture fades to an ink
portrait on paper and the quote is written over it. The game decides at the KO (around 0x800D749C): the
winner's +0x2A4 (character struct, halfword) is set to 1 only when
- the winner's health (+0x204, 0x10000 = full) is **at most 0x8000** (half) and the loser's is 0;
- the loser is not character 0x0B or 0x0D-0x0F, and the winner is not 0x0D;
- func_80158EFC returns 0 and [gp-0x2640], [gp-0x2200] are 0; the winner's +0x52 bit 1 is clear.
FUN_800D76E8 then calls FUN_80141894(+0x2A4 - 1): 0 starts task 0x8A (the quote portrait,
func_80140CE0), 1 task 0x59 (0x5A when debug DIP 4 bit 0x02 is set), 2 task 0x5A. **Any button press skips the
portrait** (scripted runs that kept attacking never saw one). Tasks: table of functions at 0x8006BDE0, slots
at 0x8005C080 (0x68 bytes, id at +4), FUN_80119ACC allocates one.
- Character structs: player 1 at 0x8003DBD0, player 2 at 0x8003DEA8 (stride 0x2D8); +0x2 character id,
  +0x204 health. (0x8005E208 / 20C are only the health-bar copies.)
- Reproduce: `BURIKI_POKE=0-99999:1F80204B=00;3100-3100:8003E0AC=00000100;2400-99999:8003DDD4=00008000`
  (1-round matches, player 2 one hit from death once, player 1 held at half health), attack until just before
  the KO, then no input (`work/ss_winquotes/runchar.sh`, with each character's KO frame).

### Which quote
FUN_80140204(character, variant, opponent's character) picks the layout: Japan region (settings +0x60 = 0)
uses the table at **0x802C00D8**, others at **0x802C0258** (program +1E3F38 / +1E40B8); entry =
table + character*24 + variant*12 + random(0-2)*4 (a few character/opponent pairs force a pick). 16 rows:
0 Haohmaru, 1 Nakoruru, 2 Genjuro, 3 Ukyo, 4 Galford, 5 Hanzo, 6 Kazuki, 7 Sogetsu, 8 Hanma, 9 Shiki,
10 Rimururu, 11-15 filler (Rimururu's Japanese layouts). Each row holds 4 distinct quotes (Shiki 6, Ukyo 2),
and the Japanese and English entries at the same position are the same quote. A layout is a list of
{x, y, picture id} (32-bit each) ending with {0, 0} and 0xFFFFFFFF; the text task is 0x91 (0x90 for Galford
in Japan). Colours: the text uses 8 bpp sprite palette bank 0x0A, loaded per quote.

### Both languages are pictures
The quotes are not text: the English and the Japanese lines are brush-lettered sprite pictures (that is why
searching the ROM for the English line finds nothing at any encoding).
- **Picture records**: index at program **+0x3C0000** (2,366 32-bit offsets from 0x3C0000); a record is
  `01 05 w-1 h-1`, the high 16 bits of the tile number, then w*h low 16-bit words (0 = empty cell), or
  `02 05 w-1 h-1 hi lo` for w*h consecutive tiles. Tile numbers step by 2 (8 bpp); the sprite8 character is
  tile >> 1, cells are 16x16, row-major. The same bank holds the HUD, names, endings (English and Japanese
  text pages), the ink portraits and the quote lines.
- The whole bank, coloured where captured, is in the 2D asset export below (`work/ss_assets_out/pictures/`).

## 2D assets and textures of both games, in the game's colours (2026-11-17)

User request: every 2D picture and texture, in the palettes the game uses. All output is ROM-derived and
git-ignored: `work/ss_assets_out/` (SS64) and `work/wr_assets_out/` (Warriors Rage), each with an `index.txt`
per folder. Palettes are the raw palette RAM (fades are written into it by the game, so faded copies exist).

| Folder | SS64 | Warriors Rage |
| --- | --- | --- |
| `pictures/` (sprite picture records, whole) | 2,366: 838 in captured colours (`colour/`), 1,528 grey (`grey/`) | not decoded (see below) |
| `sprites/` (as drawn, `SAMS_GFXEXPORT`) | - | 2,062 (one per tile / palette / chain size, brightest copy) |
| `backgrounds/` (tilemap layers, whole map) | 1,183 + 1,456 colour variants (`variants/`) | 193 + 1,702 variants |
| `textures/` (3D, drawn texels only; indexed PNG + JASC `.pal`) | 245 (page / palette / captured palette) | 123 |
| quotes | `work/ss_winquotes/out/quotes/` (46, Japanese + English) | WR session's `work/wr_winquotes/` |

How they were captured: per game, a full one-player game with every character (SS64: 11, WR: 13, both
BIOSes; P1 held at full health, P2 one hit from death, 1-round matches) plus the attract mode, logging every
30 frames the sprite list (`BURIKI_SPRITES`), palette RAM + tilemap RAM (`SAMS_PALDUMP`), and the texture log.
Scripts: `work/ss_assets/charrun2.sh`, `endrun.sh`, `work/wr_assets/wrrun.sh`; merging:
`work/ss_winquotes/export_all.py` (pictures), `merge_tilemaps.py`, `merge_gfxexport.py`.
- **Tools** (`tools/`): `render_tilemaps_hng64.py` draws each enabled tilemap layer whole from `vram_*.bin` +
  `pal_*.bin` (decoding as video.cpp's `tilemap_pixel`), dedupes, and counts how many dumps each picture was
  on screen; `merge_tilemaps.py` groups pictures with the same tile words and keeps the most-seen colours as
  the main one. `export_textures_hng64.py` writes each (page, palette offset, bpp) seen in `SAMS_TEXLOG`
  captures, only the texels drawn (holes up to 6 texels closed), cropped.
- **`SAMS_TEXLOG=dir`** (video3d.cpp, off by default): per texture page / palette offset / depth, a bitmap of
  the texels the rasteriser read and the 256 palette colours at first use, written at exit.
- **Backgrounds**: SS64 draws 3D on even frames, WR on odd (OBJDUMP frames must match). Fade and flash
  variants (red KO flash, white-outs) are in `variants/`; the main picture is the one on screen longest.
- **Textures as indexed PNGs (2026-11-22, user request)**: 8-bit (256 colours) or 4-bit (16) PNGs holding the
  game's own colour indices and palette, index 0 transparent (tRNS), plus a JASC-PAL `.pal` of the same palette
  beside each (Paint Shop Pro's text format, CRLF; matched the user's sample byte for byte). Characters share
  palette offsets, so one page / offset captured with different palettes gives `_a`, `_b`... files (most-seen
  first); runs that only captured an all-black palette (fades) give a grey-ramp variant (noted in index.txt).
  The earlier 32-bit RGBA sets are kept in `textures_rgba_old/` of both output folders.
- **Where sprite palettes live (SS64)**: in the program ROM as 32-bit 00RRGGBB words, 16-colour blocks, mostly
  +0xF7C000-0xFFFFFF; e.g. the select-screen portraits use +0xF81800. The game keeps 256 slots of 16 colours
  at 0x80013190 (stride 0x5C; +0x14 = ROM source pointer, +0x1C working copy); func_800C59D4(slot, number,
  desc) points a slot at base [0x8001CDBC] + number * 0x40; func_800C52C4 writes palette RAM.
  `SAMS_TRACE_PALCART=1` counts cart reads per 64 KB block and function (readers: func_800C6160/64C4/6924/69EC).
  Character intro full-body pictures 0x00C2-0x00D7 use one 256-colour palette per character, in order,
  +0xF84C00 + 0x400 * n (pairs C2/C3, C4/C5 ... D6/D7; checked by eye for the grey ones).
- **Portrait palettes (2026-11-23, from the user's MAME rips)**: the portraits 0x00B7-0x00BF and 0x0583-0x0588
  (the weapon-clash / win faces; rips of Haohmaru and Ukyo match exactly, mirrored) share four ROM blocks, one per
  colour button: +0xFD6000, +0xFD6400, +0xFD6800, +0xFD6C00; each character has its own 16-colour slots in them
  (Haohmaru 1-14, Ukyo 49-62, ...). Confirmed against 24 rips (matched automatically: picture, mirror, offset):
  0x00B7, 0x00BB, 0x00BC, 0x00BD, 0x00BE, 0x00BF, 0x0583, 0x0584, 0x0588, each colour in one of the four blocks;
  a few entries per rip are slightly off from the ROM (e.g. D79A56 vs DA9856), the ROM values are used. Exception: 0x00B8 and 0x00B9 both use indices 17-31, so one of them must take
  its colours from elsewhere (+0xFDB000-FDBC00 is a second set with different slots 1-2; not confirmed). Three
  entries (54, 61, 62) of the user's Ukyo colours 2-4 differ slightly from the ROM blocks; the ROM values are used.
- **Super cut-ins, victory portraits, Issen art are tilemap pictures** (layer 1, palette bank D), not sprites, so
  they aren't in the picture table and only a capture of tilemap RAM gets them (the user's rips are scaled, so
  tile matching on them doesn't work). Palettes, from the user's rips (`work/refs/`, colour-set matching,
  `work/refs_tools/slots.py`):
  - supers: +0xFD8000 / 9000 / 8800 / 9800 (Haohmaru 0, Nakoruru 2-3, Genjuro 5, Ukyo 6-7, Galford 8-9, Hanzo
    10-11, Kazuki 12-13, Sogetsu 14-15: slot numbers) and +0xFD8400 / 9400 / 8C00 / 9C00 (Hanma 0-1, Shiki 2-3,
    Rimururu 4-5, Kuroko 10, Deku 12-13, Dekuina 14). Nakoruru, Genjuro, Rimururu, Galford, Hanzo and Shiki have a
    Slash and a Bust picture (user), two colours each: the +0x000 / +0x1000 pair or the +0x800 / +0x1800 pair;
    the others have one picture in all four.
  - victory portraits: 16 colours, the character's slot of +0xFDB000 / B800 / B400 / BC00 copied to slot 0
    (Nakoruru 1, Ukyo 3, Galford 4, Kazuki 6, Sogetsu 7, Hanma 8, Rimururu 10).
  - Issen art and the ink win quotes: +0xF84800 / +0xF84400 (one palette).
- Capture: `SAMS_PALDUMP_TRIGGER=FD8000-FDA000,F84800-F84C00,FDB000-FDC000,FD6000-FD7000:240:4` (hw.cpp: a palette
  read from those cart ranges starts palette + tilemap dumps every 4 frames for 240 frames, into SAMS_PALDUMP's
  folder). `work/refs_tools/tmart.py DUMPDIR OUT label=f0-f1@group ...` takes per event the dump whose layer
  has the most tiles in a bank matching the group (exact colours, so not mid-fade) and writes it as indexed PNG +
  .pal in each variant. Done (2026-11-23, user played): supers of Nakoruru (Slash or Bust A/B), Hanzo, Sogetsu,
  Galford (C/D), Rimururu (C/D) and Sogetsu's victory portrait -> `work/ss_assets_out/tilemap_art/` (16 files).
  Issen (Galford on Rimururu, live5): two layers in the ink palette +0xF84800, the attacker's success art (layer 1,
  752x448) and the victim's get-hit art on paper (layer 2, 512x448); `@issen*` writes every matching layer.
  live6 (user, practice timer frozen + P1 POW Recover via `SAMS_PRACTICE=timer=1,g1=2`, periodic dumps `*6` too):
  supers of Haohmaru, Ukyo, Kazuki (all four colours), Galford A/B, Nakoruru C/D; four more Issen pairs
  (success art sits at the right of a 752-wide layer: the empty left part is the picture's own).
  The fatality's sepia colours are in no ROM palette (checked all 16-colour slots against the user's rip of
  Ukyo's lower half): the game tints a palette at run time; not captured yet.
  Still to capture: Genjuro, Hanma, Shiki, Kuroko, bosses' supers, the other styles, victory portraits, fatalities.
- **Tilemap picture table (2026-11-30): no captures needed.** SS64's tilemap pictures are records like the sprite
  pictures': index at program **+0x420000** (335 32-bit offsets from there), record `01 kk w-1 h-1`, hi16, w*h lo16
  tile numbers (0 empty) or `02 kk w-1 h-1 hi lo` consecutive; kind 3 = 16x16 8 bpp, kind 2 = 16x16 4 bpp; the game
  draws tile + 0x10000 (every captured picture matched its record exactly that way: `work/refs_tools/tmrec.py`).
  34 records have type 0 (not decoded). Contents: title / logo / stage backgrounds, character intros, victory
  portraits (126-137, 4 bpp), fatality lower bodies (kind 2, around 84-101: their sepia colours are made at run
  time), Issen success art 244-259 and get-hit art 260-276, supers 293-313 (+ mirrored copies 314-334, the other side).
  `work/refs_tools/tmexport.py OUT` writes supers, victory portraits and Issen art from the ROM in every colour ->
  `work/ss_assets_out/tilemap_pictures/{supers,victory,issen}` (138 pictures, index.txt):
  - supers: per record the character and the A/B, C/D or all-four blocks (matched to the user's rips by size and
    colours); Hanzo's two pictures take the pairs the other way round from the rips' letters (noted in the script).
    Yuga's super colours are in no ROM palette: taken from the user's rip (`refs_tools/yuga_super_pal.txt`).
  - victory portraits: slot = character number (0 Haohmaru .. 10 Rimururu) of +0xFDB000 / B800 / B400 / BC00;
    the rips of Haohmaru and Hanzo were mid-fade (x0.91). Nakoruru has two (134, 136: Slash and Bust, user), as she
    has two clash portraits (0x00B8 / 0x00B9 share her slot 1: not a conflict) and two supers.
  - Issen: ink palette +0xF84800; names from the rips (record 268, get-hit with no rip, probably Rimururu).
  The capture-based `tilemap_art/` folder is superseded by this.
- Picture export (`work/ss_winquotes/export_all.py`) now writes indexed PNGs + `.pal` like the textures:
  captured palettes, then `ROMPAL` (the portraits' four variants as `_a`-`_d`, the six grey intro pictures), else a
  grey ramp. `PICS_OUT` overrides the output folder. The old RGBA set is in `pictures_rgba_old/`.
- Capture switches added: `SAMS_PALDUMP` / `BURIKI_SPRITES` accept `*N` (every Nth frame) for sessions played by
  hand; `SAMS_PALDUMP_NOVRAM=1` skips the 512 KB tilemap dumps; `SAMS_PALSRC=1` (hw.cpp) logs each cart 64-byte
  block the palette code (func_800C6xxx) copies from, with the frame. Palette slots: 16 colours each at 0x80013190
  (stride 0x5C, +0x14 the source pointer); func_800C59D4(slot, number) points one at [0x8001CDBC] + number * 0x40.
  A reset restarts the frame numbers, so a second session's dumps overwrite the first's at the same frames.
- **SS64 pictures still grey**: mostly the endings, staff roll, GAME OVER / draw screens. No story ending was
  reached: after Yuga the runs go to the ranking / name entry and back to the attract mode, whatever frame the
  input stops (cut points every 300 frames tried); probably the 1-round setting or the health pokes. Not
  pursued.
- **WR picture records**: the same `01 05 w h` format, index at program **+0x800000** (3,251 entries), but
  type-2 records are 12 bytes (an extra word, e.g. 0x0010ED5C) and their tile numbers (0x400E0) are not the
  ones drawn (0x276AE for the same picture, a different offset per picture): WR maps them through something
  not decoded. So WR's sprites are the captured ones, in hardware chains (at most 16 tiles wide: wide
  pictures come in pieces).

## Warriors Rage: dark band between the ground and the backdrop (fixed 2026-11-18)

**Symptom** (user): a dark strip where the 3D floor meets the 2D backdrop (the bridge stage's wall, in HD and
software, 4:3 and wide). Hardware footage (user) shows no darkening on any stage: the colours match at the join.
**Cause:** the stage draws a translucent (chunk bit 0x4000) black shadow mesh (models 0x71BF-0x72FA, palette
0x410 = all black, 4 bpp) before the ground. It reaches past the ground's far edge. MAME's rule blends a
translucent 3D pixel with the *final picture*, so where no ground is drawn the mesh darkened the 2D backdrop.
Found with a pixel probe (`SAMS_PROBE=x,y,frame`, 3D-buffer coordinates: buffer row = screen row x 512/448,
column = screen x + 256 + scroll): at the band's rows only the two shadow polygons reach the pixel, no ground.
(The first attempt, 2026-11-17, only stopped translucent pixels writing depth; the band stayed.)
**Fix:** translucent 3D pixels blend into the 3D already drawn there and draw nothing over empty 3D.
- Software: `g_blend_buffer_3d` holds the translucent colour over each 3D pixel; the composite (`video.cpp`)
  shows the 3D pixel, then 50% of the translucent colour over it. An opaque pixel drawn later clears it.
- HD (`hd3d.cpp`): the shader outputs half the colour; blend state `g_bs_3dblend` adds it times the target's
  alpha to half of what's there, keeping alpha, so an empty target stays empty.
- Translucent pixels didn't write depth either until 2026-12-04; they do again (see "rounded floor edge" below).
  Env `BURIKI_MAME_BLEND_DEPTH=1` restores MAME's rule (both).
- `SAMS_BLENDSTATS=1` prints, every 600 frames, translucent pixels by palette and model, shown (over 3D) and
  dropped (over nothing). WR fight and attract: only palette 0x410, all dropped (it's always drawn before the
  ground). SS64 attract and fight: no translucent 3D at all, so SS64 is unchanged. Not yet checked: WR's other
  stages and effects; a translucent effect drawn over plain backdrop would now be hidden.
- Checked: software frame 3600 and an HD 4:3 window (same frame) against `BURIKI_MAME_BLEND_DEPTH=1`: the band
  under the wall is gone and the ground meets the wall in its own colour.

## Warriors Rage: rounded floor edge (fixed 2026-12-04)

**Symptom** (user, from capture-card video of real hardware, `H:\_archive reboot\Video\Asura Zanmaden - ... 2020-07-11
*.mp4`: 17-01-11 and 17-25-21 the bridge stage, 17-09-57 forest, 17-11-33 field (town, torii), 17-19-56 the field at
night): on hardware the 3D floor's far edge is an arc, curving down toward the screen's sides, with the 2D backdrop's
own painted ground showing beyond it (clearest on the bridge stage's right side, and as the camera moves in depth). The
recomp drew the floor as a rectangle up to a straight line across the screen. Every WR stage; not SS64 (its stages are
whole 3D models).
**Cause:** the camera-centred black translucent mesh drawn before the ground (palette 0x410, chunk bit 0x4000; see the
dark band above) includes curved pieces, models 0x71CD-0x71FE, that aren't flat: they rise from just below the floor
plane to above it (eye y -0.00488..-0.00333, floor -0.00458) along an arc that is furthest at the centre (eye z 0.0695
on the field) and nearer at the sides (0.0682, 0.0646, 0.0588). Writing depth, they hide the ground behind them. The
2026-11-17 attempt at the dark band stopped translucent pixels writing depth, which lost the arc. Found by logging
every polygon's eye-space vertices for one frame (a temporary diagnostic, removed) and by rendering with
`BURIKI_MAME_BLEND_DEPTH=1`, which shows the arc (and the dark band).
**Fix** (`video3d.cpp`, `hd3d.cpp` `g_dss_3d_blend`): translucent pixels write depth again; their colour rule is
unchanged (blended into 3D already drawn, nothing over empty 3D), so the arc pieces leave no colour and no dark band.
Test switch `SAMS_BLEND_NODEPTH=1` brings back the old rule (both renderers).
- Checked against the hardware frames (hidden 1280x960 windows, Enhanced and Original graphics, and 16:9): bridge
  stage (1P arcade script, Asra vs Hanma, frame 3000) and field stage (versus script, frame 3000): the floor now ends
  in the arc, with the backdrop's ground beyond it, and no darkening; fighters' shadows unchanged. Pictures in
  `work/floor_edge/` (`cmp_bridge_hw_before_after.png`, `cmp_field_hw_before_after.png`: hardware, before, after);
  hardware stills in `work/hwvideo/` (extracted with `C:\dev\asura\thirdparty\ffmpeg\bin\ffmpeg.exe`; the captures
  are dark, `colorlevels=rimax=0.6:gimax=0.6:bimax=0.6` brightens them).
- SS64: 3,000-frame fingerprint unchanged (AEA96BFD898AFBC4); SS64 draws no translucent 3D (`SAMS_BLENDSTATS=1`
  prints nothing over 4,000 attract frames). Attract shots new vs old rule differ in a few pixels in 3 frames, the
  same as two runs of the old rule differ from each other.
- Testing tip: while other sessions were testing, hidden-window runs of `recomp\sams64_2.exe` ended early with an
  empty log (cause not found); a copy of the exe under another name ran through every time.

## Warriors Rage: Yuga's second form half missing (fixed 2026-12-09)

**Symptom** (user, screenshots): Yuga's second (female) form showed only the parts in front of the 3D floor; everything
over the 2D backdrop was missing (the fight on the torii field, and her stage's "PLEASE WAIT" intro).
**Cause:** not the arc (same with `SAMS_BLEND_NODEPTH=1`) but the dark-band rule of 2026-11-18: translucent pixels
drew nothing over empty 3D. Her body is translucent (palette 000, models 0x16B625-0x16B687; `SAMS_BLENDSTATS=1` with
her as player 1: hundreds of thousands of pixels "dropped"). The rule's own note warned of exactly this.
**Fix:** a translucent pixel is mixed 50% over whatever ends up below it, the 3D drawn there or else the 2D picture
(MAME's rule), and a **black** translucent pixel adds no colour at all (it still writes depth). WR's shadow mesh is
palette 0x410, all black, so it still leaves no dark band past the floor and still cuts the floor's arc.
- Software: `video3d.cpp` stores every translucent pixel in `g_blend_buffer_3d` (not only over 3D); `video.cpp`'s
  composite mixes it over the 3D pixel or the 2D picture, skipping black.
- HD: `g_bs_3dblend` is a premultiplied "over" (ONE, INV_SRC_ALPHA for colour and alpha): over 3D, half of each; over
  an empty target, half the colour at alpha 0.5, which the composite mixes with the 2D picture. The shader sends a
  black translucent pixel as 0, 0, 0, 0 (target unchanged, depth written). Translucent over opaque 3D comes out as
  before.
- Checked headless (1P script, `BURIKI_POKE=1-99999:802FC863=1B` for Yuga 2, `=0B` for Yuga 1): Yuga 2 now whole,
  as with `BURIKI_MAME_BLEND_DEPTH=1` (frames 2500 / 2800); the Yuga 1 run (bridge stage, arc and floor edge) is
  pixel-identical to before at frames 1800-2900. HD hidden windows 1280x960 and 1280x720 (16:9): Yuga 2 whole, floor
  edge with the backdrop's ground beyond it, no dark band. SS64 fingerprint unchanged (AEA96BFD898AFBC4). Pictures in
  `work/yuga2_after/`, `work/yuga2_hd_43/`, `work/yuga2_hd_wide/`.
- Earlier text above ("draw nothing over empty 3D", "an empty target stays empty") describes the rule before this.

## Dark outline round 3D shapes in Enhanced graphics (fixed 2026-11-30)

**Symptom** (user): SS64's start-up logo has a dark outline before it turns into the 2D picture (it's the edge of a
big white 3D plane behind the flying letters, drawn over the white 2D screen: a grey rectangle, frames ~690-770
headless), and the same outline runs along Warriors Rage's floor where it meets the backdrop. Not on hardware.
**HD renderer only**: the software picture has no outline (the logo frames hold only the five grey levels of the
art; WR's floor edge is a clean step), and the software code is unchanged.
**Cause** (`hd3d.cpp`): the 3D target is 4x multisampled and cleared to (0, 0, 0, 0), so the resolve makes an edge
pixel the polygon's colour *times its coverage*, with alpha = coverage (premultiplied). The composite mixed it as
straight alpha, `lerp(below, c.rgb, c.a)`, so the colour was scaled by the coverage twice: half-covered pixels
came out at 50% background + 25% polygon, a dark line round every 3D shape (also round the fighters).
**Fix:** the 3D target is premultiplied throughout. The 3D shader returns `premul(colour)` (rgb x alpha; opaque
pixels unchanged, translucent ones half their colour at alpha 0.5, which is what `g_bs_3dblend` already
expected), and the composite adds it: `below x (1 - a) + c.rgb`. The bilinear sampling of the 3D target in the
composite is right for premultiplied colour too. MAME's blend rule (`BURIKI_MAME_BLEND_DEPTH=1`) gives the same
result as before (50% of the colour over 50% of the picture).
- Checked (hidden windows 1196x896 4:3 and 1280x720 widescreen, the new exe against a copy with the old mixing
  patched back into its shader text, so everything else was the same): SS64 logo frames 744 / 760 and WR's bridge
  stage in a scripted fight (frames 2200 / 2400) differ only at 3D edges, and every changed pixel but one or two is
  brighter: the rectangle round the logo is gone, WR's floor edge row (4:3 640x480 shot, x 200-320) goes from 74 to
  90 between backdrop 65 and floor 96. Frames without 3D are identical. SS64 3,000-frame fingerprint unchanged
  (AEA96BFD898AFBC4); software frames identical to the build before. Pictures in `work/outline_ab/`.
- Testing tip: a minimised window gets a 640x480 swap chain (a widescreen picture is squeezed into it); for
  window-sized shots start it hidden (`Start-Process -WindowStyle Hidden`, `BURIKI_WINDOW=WxH`).

## Capture and pause keys (2026-11-21)

Front end (`fe_window.cpp`, `fe_menu_host.cpp` keyboard, `fe_input.cpp` bindings, `fe_d3d11.cpp`). Keyboard keys, set in
controls.ini (`screenshot_key`, `clean_screenshot_key`, `pause_key`, `frame_advance_key`; `none` turns one off) and kept
for the front end like the menu keys (a player's control can't use them; one already on a player's control is taken off
with a log line). Not on the controller.
- **F12 screenshot**: the picture area as shown (menu, toasts and all), PNG through Windows' WIC (`fe_save_png`,
  `-lwindowscodecs`), in `screenshots\` next to the exe: `<game>_YYYYMMDD_HHMMSS_mmm[_clean][_N].png`. A toast after it.
- **F8 clean screenshot**: the picture before the menu's backdrop, the menu, toasts and the frame counter are drawn
  (`d3d_present` draws it once without them, saves, then draws the frame as usual), and without the developers' text:
  `GameInfo::dev_text_layers` gives the tilemap layers to leave out (SS64: tilemap 0 while the debug menu or the
  viewer is up; WR: tilemap 0 while the debug menu word is 02 — found by `BURIKI_HIDE_TM=1` on the viewer). With
  Enhanced graphics the frame's 2D layers are composed again without them (`video_recompose`; the 3D comes from the
  frame's snapshot), saved, and composed back; with Original graphics they're left out of the next frame the game
  draws (`video_hide_layers_next`), or kept when the game is paused. The viewer's model, shadow and the 3D stay.
- **F5 clean pause**: the game stops with nothing drawn over it (sound paused); F5 again goes on. Opening the menu
  ends it (the menu has its own pause).
- **F6 frame advance**: pauses, then each press runs one board frame (1/60 s; the games move every other frame, so
  every second press changes the picture). Held, it repeats. The log says `paused at frame N`.
- Pause and frame advance are off online and in the jukebox. Checked in a window (`--test-keys`): shots as shown and
  clean (including with the menu open), pause, advance. SS64 fingerprint unchanged.

## Practice options (2026-11-21): both games

Pause menu, Game page, after Training mode (offline, not kept): **Freeze the timer** (fight clock and the select
screens' timer), **1P / 2P health** and **1P / 2P rage gauge**: Normal / Infinite / Recover. `game.h` Practice
(`g_practice`), `GameInfo::practice_frame` (every frame, after the frame hook), helpers in `sams_common.h`
(`practice_hold`: a countdown's small steps down are put back, jumps let through so new rounds and screens still set
their own; `practice_meter`: Recover climbs by a step a frame to full after 60 frames in which the game hasn't changed
the value). Test switch `SAMS_PRACTICE="timer=1,h1=2,h2=1,g1=1,g2=2,hb=3,ro=31"`.
- **No knockout in Recover**: both games decide the knockout in the same game frame as the hit, so writing the health
  back afterwards is too late (checked: SS64 KO'd with the health poked to 1 every frame). Each game gets a hook in its
  damage code (`game_damage_hook`, `[[patches.hook]]` in the tomls): SS64 func_800E3618 (character a0, change a1;
  `hp += a1`, `hp <= 0` knocks out) before its branch at 0x800E3620: v1 (the new health) becomes 1 for a protected
  player. WR func_80175514 (damage `hp -= s3` at 0x8017557C; it has its own "can't die" flag in s1, set by debug DIP 2
  LIFE MODE among others, which keeps the health at 1) at 0x801755FC: s1 = 1 for a protected player (v1 = its state).
  Found with a write-watch (temporary `SAMS_WRITEWATCH`, in `mem_w32`, removed again). Checked headless: SS64 player 2
  held at 1, then refilled; WR player 2 hit from 0x100 stays at 1 (without the option the same hit ends the round).
- **SS64** addresses (RAM dumps over scripted fights; `clock.py`-style searches for steady countdowns):
  fight clock word 0x8006A48C (seconds, 60 at a round's start; 0x8006A7F8 a copy); select screens' timer word
  0x8006A87C (frames, ~600 a screen, reused by the next screens and the continue countdown); character structs
  0x8003DBD0 / 0x8003DEA8: +0x204 health (0x10000), POW gauge +0x224 (0..0x10000 = MAX; the real value),
  +0x228 what the bar shows (0..0xAC, follows it), +0x22C 1 while MAX, +0x234 MAX time (0x167 ticks from when it
  fills; the gauge empties when it runs out). The game starts MAX only from the hit that fills the gauge, so a gauge
  filled by the option never went MAX (user report, fixed 2026-11-23): Infinite sets +0x22C = 1 and the MAX time at
  once and holds them; Recover does the same when the gauge is back to full, then lets MAX run out. Checked headless
  (P1 Infinite, P2 Recover, no hits): both show the MAX icon from the round's start. The options apply only in a player's fight: from the stage flag (0x8000DF28) showing 3 until the
  demo (2) or a select / continue countdown runs — **the stage flag stays 0 after the fight moves to another area**
  (the flag alone isn't usable for "in a fight").
- **WR**: clock [gp-0x5638] (30 ticks a second), select timer word 0x8026EB30 (ticks, 600 a screen; 0x80007D04 a
  stack copy); player state [gp+0x3448 + 4p]: +0 health, +8 rage gauge (0x10000 full; the hit that fills it starts
  rage, func_8016387C returns 1), +0xC / +0x28 rage on. Only while the stage flag 0x802FB9BF is set.
- WR also: **Hit spheres** (Off / Player 1 attacking / Player 2 attacking / All) and five readout toggles, all the
  developers' own debug switches (below). Checked headless with screenshots.

### Warriors Rage's debug switches (DEBUG DIP 1-16)
The bytes 0x80242390 + n - 1 for DEBUG DIP n, all 0 normally (the debug menu edits them; its pages were captured in
`work/dips.png`). Useful ones, checked in fights by poking:
- DIP 4 (0x80242393) bits 0x06 **HIT BALL**: func_8017E2BC draws the players' collision spheres (white circles) through
  func_8017E3F8(player object [0x801C0160 / 164], mode): 2 = player 1's attack spheres and player 2's body, 4 = the other
  way round, 6 = all. Attack and body spheres are separate sets: [model+0x1D3C] byte +2 non-zero = attack spheres live,
  +3 = body spheres live (model = [player object + 4]). Bit 0x01 PL SHADOW (read at 0x8016D794, not the viewer).
- DIP 6 (0x80242395) bit 0x02 **BOX HIT**: per-player readout at the bottom, decoded (2026-11-22): func_8018C348
  prints the table at 0x802AC1B0 + 0x24 * player that func_8018C6E8 fills each tick, reaches (centre distance +
  radius of the farthest sphere of a set, func_8017E70C) x 0.005: D body, G guard, A attack; AA / AD the attack /
  body reach of the player's helper ([obj+0x88], type 5: GUARD TIME's A1 / A2); TA a live projectile's attack reach
  and TD its distance to the opponent ([obj+0x1A4] list, func_80189CE4). With the object in state 5 it also prints
  func_8018995C, the distance to a point of the current move (----- with none). The "Reach readout" option rewrites
  the game's format strings in RAM while on (Body, Guard, Attack, Ally atk, Ally bdy, Shot atk, Shot to, Pt; blocks
  at columns 19 and 33, Pt on row 55) and puts them back when off (`wr_boxhit_text`). The game's `%W.Pf` takes W
  as the digits before the point (`%6.2f` printed 9 characters). Checked in a fight.
- DIP 10 (0x80242399) 0x01 PRACTICE: "GUARD TIME nn.nn"; 0x02 DISTANCE "DIST nn.nnnn"; 0x04 SCORE "SCORE 1 / 2".
  (0x08 COMB HELP and 0x10 SUKI showed nothing in a short test.)
- DIP 12 (0x8024239B) 0x10 **DAMAGE**: "RANGE / SET / GET" numbers.
- DIP 2 (0x80242391) 0x04 / 0x08 LIFE MODE (0x04 = can't be knocked out, read by func_80175514).
- The game's text stays on screen after a switch is turned off until the game clears that layer.
The options only touch their own bits: kept set while on (the game clears these bytes as it starts up, so a
one-time write was lost), cleared once when turned off, so the debug menu still works.

### SS64's debug switches: hit spheres and readouts (2026-11-22)
SS64's DEBUG DIPs are save-memory bytes +0x2010 + n - 1 (pages in `work/ssdips.png`). Poked in a fight:
- DIP 4 (+0x2013) bits 0x18 **HIT AREA**: the players' collision spheres (0x10 player 1, 0x08 player 2, 0x18 both).
- DIP 5 (+0x2014) 0x04 **ATTACK DATA**: in red at the bottom, ATTACK CODE, LFL, SDS DAMAGE, DAMAGE, MAX HITRANGE,
  ATTACK RANGE, HIT DISTANCE (per player).
- DIP 2 (+0x2011) 0x40 **DISTANCE**: 3D / 2D DISTANCE and Y POSITION. 0x04 DEBUG INFO is the computer's AI panel
  (STRATEGY / TACTICS); 0x18 LIFE is the game's own "can't die" (func_800E3618).
- DIP 6 (+0x2015) 0x08 PRACTICE drew a broken white band over the stage: left out.
- Others on the pages: DIP 4 ALL / BACK / FACE SPR, KUROKO, ISSEN; DIP 5 STAMINA, LFL DISP, HIT STOP, IKARI EXP;
  DIP 6 IKARI MAX, PRACTICE1 / 2; DIP 7 RANGE MODE, VS JUMP; DIP 8 FREE BATTLE, CPU LEVEL. Not tried.
Options (Game page, like WR's; per-game names in `GameInfo::hitbox_names` / `readouts`): "Hit spheres" Off / Player 1
/ Player 2 / Both, "Attack data", "Distance". Being save memory, the bits are cleared when an option goes off and at
exit (atexit, before the save memory is written): checked with `--nvram`, +2010..2017 all 0 after a run with them on.
The attack data gives each hit's damage: a start for frame data in SS64.

## Frame data (2026-11-22): Warriors Rage, implemented

Game page, practice option **"Frame data"** (offline only, not kept): a panel per player at the sides of the screen
(in the black bar beside a 4:3 picture when it fits) with that player's last move: Startup (the first active frame),
Active, Recovery, Total, then once it connects On hit / On block (the attacker's advantage), Hit / Block stun, Hit
stop, Damage and Base damage (% of the life bar). `GameInfo::frame_data` gives the rows; `menu.cpp draw_frame_data`
draws them; the tracker is `wr_fd_frame` in `games/sams64_2.cpp`. Read-only: nothing it does changes the game.
Found with a temporary per-frame RAM diff of the player objects over scripted versus fights (both players human, so
player 2 stands still; script in this section's test below). Player object = [0x801C0160 + 4p]:
- **+0xAC state**: 0 standing, 2 walking, 5 attacking, 6 hit stun, 7 block stun (0x11 / 8: the round intro). +0xA8:
  1 while attacking, 2 while reeling. **+0x210** the attack's phase (0x10 until contact, 0x30 after a contact, 0x20
  the last tick; 0 the last tick of a whiff; 0xFFFFFF3B otherwise). **+0x194** the hit stop in ticks (2 on a slash's
  hit, 1 on block; +0x198 runs one longer), both players. **+0x1E4** the current move's contact (1 at rest, cleared as
  a move starts, then 1 hit / 2 blocked; set by func_8017D824 / func_8017D9F8 with +0xB4 and +0x210 |= 0x30).
- **Active frames**: the move scripts switch the attack on and off through **func_8017E204** (model a0, a1 = 1 / 0),
  the collision set's ([model+0x1D3C]) byte +2, which the hit test reads and a contact clears; hooked
  (`game_attack_hook`, sams64_2.toml). (Reading byte +2 at the end of a frame never showed it set; the per-sphere
  "live" bytes, +0x1F of each 0x20-byte entry, +0x1E its kind (1 body, 5 the weapon), are set for the whole move, and
  the reach readout's A is too: neither marks the active frames.)
- **Damage**: game_damage_hook (func_80175514 at 0x801755FC): s3 the damage dealt, s0 the hit player's object, whose
  hit record (+0x128.., copied from the attacker's +0xEC.. on contact) holds the attack's base damage at **+0x138**.
  func_80175784 adjusts it (by the defender's remaining health, >> 11, and the rage state); full health is 0x10000.
- Counting: per displayed frame, two per game update; frames in hit stop are left out (so startup / active /
  recovery are the same on whiff, hit and block). Startup counts the first active frame. Advantage = the frame the
  defender is standing or walking again minus the attacker's. Not handled: projectiles that hit after the move has
  ended, throws, knockdowns' "can act" (the defender's state 0 / 2 is taken as free), multi-hit moves' gaps (Active
  adds up the live frames).
- Checked (Asura vs Asura, player 2 standing; `SAMS_FDLOG=1` prints each finished move): 2-button slash: startup 13,
  active 4, recovery 10 (26 total) on whiff, hit and block; on hit +6, hit stun 18, hit stop 4, damage 0xF00 (5.9%);
  on block +2, block stun 14, hit stop 2. The stronger slash: 23 / 4 / 26, +8 on hit, stun 36, hit stop 8, 17.6%.
  Panel pictures in a hidden 2390×1344 window (`--menu-test toast` at the frame after the move).
- Test script (versus, both join; P1 walks back so the first slash whiffs, then walks in):
  `1300=coin1;1306=;1310=coin2;1316=;1400=p1start;1406=;1450=p2start;1456=;1700=p1b1,p2b1;1706=;` (and p1b1,p2b1 every
  100 frames to 2400) `;2800=p1left,p2right;2990=;3000=p1b1;3006=;3100=p1right;3200=;3300=p1b1;3306=;3400=p1b2;3406=;
  3500=p1b1,p2right;3506=p2right;3600=` with `SAMS_PRACTICE="fd=1"`.
- **SS64**: not done. Its HIT AREA / ATTACK DATA debug switches are options (above); its damage function is
  func_800E3618; its state and attack-on code are still to find the same way.
- Headless runs read real controllers (`fe_input.cpp` polls them when there is no window), so a connected pad that is
  touched or drifts changes a run: SS64's 3,000-frame fingerprint came out different twice in a row and then
  AEA96BFD898AFBC4 again with the same exe.

## Warriors Rage: the animation viewer (2026-11-21)

GUSO TOOL > MOTION. Rows (words at 0x80200AF0): +0 DISP, +4 CHARA, +8 DOUBLE, +0xC MAIN, +0x10 SECOND, +0x14 OVERLAP,
+0x18 ?, +0x1C MODE (0 LOOP, 1 STOP), +0x20 FRAME, +0x24 RATE (%). The model object is [0x80200B18] (0x802221E0;
the next slots, stride 0x48, hold other objects): +0x4 the animation frame (16.16), +0x20 / 24 / 28 POS X / Y / Z
(floats; the row shows /100), +0x34 / 38 / 3C ROT X / Y / Z (0x10000 = a turn; the row shows degrees; Right steps
0x800). Found by changing each row with scripted input and diffing RAM (`work/vw_rows*`).
- **Viewer: hold ROT at 0** (Game page while the debug menu is open; settings.ini `viewer_rot_zero`): func_8010CA60
  sets ROT from the animation as it starts (once, on MAIN / CHARA changes: Haohmaru's MAIN 22 turns 60° about Y);
  `game_anim_hook` at its end (0x8010CB98, sams64_2.toml) zeroes them for the viewer's model before the frame is
  drawn. ROT can't be changed by hand while on. Checked: MAIN 22 faces the front from its first frame.
- **Viewer: no shadow** (`viewer_no_shadow`): the shadow is ten flat blob blocks per character from the polygon ROM's
  0x25Bxxx range (texture page 8, palette 0x400, flags 0; Haohmaru 25B8B8-25B913, Nakoruru 25B921-25B97C; the same in
  fights), found with `SAMS_OBJDUMP`. `GameInfo::skip_3d_block` leaves them out (video3d.cpp) while the viewer is up.
  Picture only. The DIP shadow switches (DIP 1 MAIN/GP/TASK SHADOW, DIP 4 PL SHADOW) don't reach the viewer.
- HIT BALL is also a viewer row; HIT BALL in fights: see the debug switches above.

## Warriors Rage at 60 FPS (2026-11-21): findings, an experiment only

- GUSO TOOL > DISPLAY > FRAME RATE ("2 / 60" → "1 / 60") calls func_8011A6C4(1): **0x80201260 = vblanks per game
  update** (2 normally; func_801022D4 sets it and 0x80201264 = twice it; the main loop waits for it, 0x80103000) and
  **0x80242298 = the time step** (0x10000 normally, 0x8000 at 60). The game calls func_8011A6C4 itself (1 at
  0x8013B9D0 and 0x80151390, 2 at 0x80137AA4 / 0x801398E8 / 0x8013BF30): some of its own scenes run at 60.
  [gp-0x580C] (0x802F27CC) is the vblanks since the last update (func_8014E2CC), not the setting.
- **Animations scale**: at 60 the model's frame (+0x4) steps 0x8000 an update instead of 0x10000 every other vblank,
  so they play at the same speed, smoother.
- **Per-update counters don't**: the fight clock went down 1 a vblank (twice as fast). Others (hit stun, guard
  time, rage time, AI, input windows, physics) are unchecked; side-by-side runs diverge at once (the computer's
  choices depend on timing), so speed can't be compared by script. A true 60 FPS fight needs every such counter found
  and halved (or the code that steps them hooked): large, with gameplay risk.
- Sound: unaffected in principle (the sound board runs on its own clock; the game sends the same requests).
- Piloted (2026-11-22): turned on from the debug menu in a fight (frame 3043), it stayed on for the rest of the run
  (the game didn't set it back) and held 59-60 FPS. Feel: the user's verdict.
- Experiment: env **`SAMS_WR60=1`** forces interval 1 and step 0x8000 from the first frame and puts the clock back
  every other update (`wr60_frame`). Not in the menu, off by default: for the user to judge the feel (recorded input
  of a fight at 30 and at 60 would show which moves run fast).

### 60 FPS measured (2026-11-22)
Scripted versus fights, the same inputs at 30 and with `SAMS_WR60=1` (Asura vs Asura, player 2 still):
- **Same real time at 60** (driven by the animation clock / time step): moves' startup, active, recovery (slash 13 / 4
  / 10, strong slash 23 / 4 / 26 in both), hit and block stun (18, 36, 14 in both), hit stop and advantage (within one
  frame: the 30 Hz rounding), walking speed (~160 units per 50 frames in both, position = the vector at
  [player obj+0x24]: x, height, depth), the jump's arc and landing, and the special-move input window (236C: 10
  frames per direction works, 12 fails, in both).
- **Twice as fast at 60** (counted per game update): the fight clock (put back by `wr60_frame`), the select screens'
  timer (0x8026EB30: 256 ticks took 512 frames at 30, 256 at 60; the screen timed out before the scripted picks),
  and rage (POW) mode (player state +0x28 on: 900 frames at 30, 450 at 60). Not measured yet: the continue countdown,
  round intro / outro lengths, the computer's reactions, guard / stun gauges.
- So fights mostly scale. To ship: run 60 only in fights (stage flag), correct the per-update counters that matter
  there (clock: done; rage's drain; any others found), then a hands-on check.

### 60 FPS fights: the option (2026-11-22)
Game page "60 FPS fights (experimental)" (settings.ini `fights_60fps`; `SAMS_WR60=1` for tests; not online).
- **Only while a round is live**: the fight clock was stepped by the game within the last 12 frames (wr_round_live;
  looked for at the start of the frame's hooks, before training / the practice timer put the clock back). The user saw
  the select-to-fight panels, title cards, round calls and win messages run double; measured with the same inputs in a
  full versus match: the round call 108 frames at 30, 57 at 60; a match's end to the next fight 1546 vs 1101. With 60
  only in live rounds the gaps match (345 / 352, 108 / 108, 990 / 1001, 545 / 545).
  The stage flag 0x802FB9BF is set and cleared every other frame at 60 (so it's latched for half a second).
- **Rage**: its time is player state +0xC (about 448, 1 off per update while +0x28 is on); every other step undone,
  as for the clock: 900 frames at 30, 899 at 60. (An earlier fix halved the gauge, which doesn't drain in rage.)
- Careful when testing: headless runs read settings.ini; the user's has fights_60fps = 1, so tests pass
  `--set fights_60fps=0/1`.
- **The fight display** (live rounds): its per-update handler is **func_8012901C** (from func_8012AD9C, the stage's
  update, which also calls func_801280F8 and func_8012AFE4: large and mixed, left alone). Found with a temporary
  write-watch on 0x8026D518 (taken out again: a compare on every RAM write; put it back the same way for the next hunt:
  a check in hw_mem.h mem_w32 calling a function that prints g_func_ring's last entries). Its sub-updates step the HUD's
  animations, e.g. func_801294E4: the HUD's shake after a hit (entries of 0x64 bytes from 0x8026D4C0: +0x50 amplitude,
  +0x54 its decay, +0x58 phase, +0x5C rate; set up by func_8012A814). A hook at its entry (sams64_2.toml,
  game_hud_hook) skips it on odd frames at 60, so it runs 30 times a second: the shake's steps then fall every 2 frames
  as at 30 (finished at 2954 vs 2955), and the HUD is drawn on both frames (checked in consecutive frame dumps). (A
  toggle per call didn't work: it is entered more than once in an update.)
- POW gauge: the user confirmed its animations look right at 60 with the display hook.
- **Keyframes at loops** (the user saw Bust Sogetsu's stance turn into another pose, crouched with the arms out, for
  one frame each loop at 60): func_8010D900 decodes an animation's keyframes as its own position passes them (struct:
  +0x8 position 16.16, advanced by the time step, +0x6 length; func_8010E468 resets the stream at a loop, func_8010E630
  steps to the next keyframe, func_8010E8BC decodes). After a loop only keyframe 0 is decoded; the next one only when
  the position reaches 1. The poses blend the two with the position's fraction, always 0 at 30; at 60 the update at 0.5
  blended keyframe 0 half way to data left from the end of the previous pass. Fix: hooks at the decoder's entry and
  exit (sams64_2.toml, game_keyframe_hold / restore): at 0 + 0.5 and at length - 1 + 0.5 the fraction is taken away
  when the decoder returns (the poses come from the whole keyframe, as at 30) and put back when it is next entered, so
  the timing is the game's. Found by dumping every frame of his stance (wheel position 11 = id 0x17, Bust) at 30 and
  60 and looking for jumps in the picture: one at 60 each loop, none at 30; none at 60 after the fix; frame data at 60
  unchanged. (First tries on the object's own counter, func_8010D708's +0x4, changed nothing: the poses come from the
  decoder.)
- The same scripted match played differently at 60 after the first round (live rounds 494 vs 1387 frames): not looked
  into.



## Sprites and backgrounds in Enhanced graphics (2026-11-21)

Display page, "Sprites and backgrounds" (settings.ini `layers_2d`, shown with Enhanced graphics): **As the screen
filter** (default: unchanged), Sharp pixels, Bilinear, **Smooth scaling**, **Smoothed edges** (`hd3d.cpp`).
- Bilinear / Smooth scaling / Smoothed edges take the four texels around each output pixel and mix the front layer
  **per texel** over what is behind it, so sprite edges fade into the 3D / backdrop instead of into the see-through
  pixels' colour (the old Smooth filter sampled the front layer's colour bilinearly but its alpha sharply: dark fringes).
- Smooth scaling = sharp bilinear: each texel a flat square, blended only across the last output pixel at its edge.
- Smoothed edges: both layers through **Scale2x (EPX) twice** on the GPU (render targets at 2x and 4x, made when first
  needed; exact colour matches, alpha included), then smooth scaling. Rounds off stair-steps on text and outlines;
  anti-aliased sprite art is left mostly as it was (EPX only acts on exact matches). Falls back to Smooth scaling if
  the 4x targets can't be made.
- Checked in a hidden 2389×1344 window: the four modes on WR's fight HUD (name kanji, timer): `work/l2d_cmp.png`.

## The Akai S3000 and the L7A1045 (2026-11-21): research only

- The L7A1045 is the L6028 "DSP-A" of Akai's S3000 / S3000XL / S2000 / S3200 / MPC3000 family; MAME's
  `l7a1045_l6028_dsp_a.cpp` (R. Belmont, O. Galibert) now covers both HNG64 and the MPC3000, and our `l7a1045.cpp`
  follows it: 8-tap windowed-sinc interpolation ("textbook; they may differ on the L6028"), a Chamberlin state-variable
  low-pass with the cutoff used directly as the coefficient and a 4-bit resonance, linear volume and filter envelopes
  (rate 8.8), individual-output sends, 44.1 kHz (clock / 768).
- **The delay effect**: MAME still says "How does the delay effect work?". Its header names Akai's companion chips:
  L6029 DFL (a second digital filter) and **L6038 DFX (effects: on the S3200, optional on S2000 / S3000 as the EB16
  board)**. A send to destination 0xF and register 0x0A are the delay path on the L6028 itself, per S3000 editor notes
  quoted in MAME (stages at voices 1-2, feedback 5, 12-16, 18-22) — i.e. the HNG64's delay may use spare voices /
  the chip's own delay line, not the EB16. Where to look next: the S3000XL / S3200 owner's manuals (the effect
  types, delay times, feedback, the EB16's programs), the S3000 and S3200 service manuals' block diagrams (whether
  the L6028 has delay RAM of its own), and the Akai S-series MIDI SysEx documents (parameter ranges for filter
  cutoff 0-99, resonance, envelope rates: a way to fit our cutoff and rate scaling).
- **Filter**: the S3000's spec is a "-12 dB/octave moving low-pass with resonance" (two-pole), matching the Chamberlin
  design; the cutoff→coefficient mapping and the resonance scale are unverified on hardware.
- **Tuth/S3000XL-VST** (GPLv3; MAME 0.288 inside a VST) reports fixes to MAME's L7A1045: a stereo sample is keyed as a
  voice pair (channel and channel ^ 2) with one key-on, and MAME started only one voice; the sample DMA request timer
  ran 12× too fast (64 ticks instead of 768); the DMA write pointer didn't wrap. The DMA ones are sampling only; the
  stereo-pair keying could matter if the HNG64 driver ever keys pairs (not seen: worth a `BURIKI_LOGFX`-style check).
  No hardware recordings were used there.
- No public S3000 service manual or chip datasheet was found. Our own hardware-recording comparison ("Music
  dynamics") remains the best reference for the delay and the output filter.
- Sources: github.com/mamedev/mame src/devices/sound/l7a1045_l6028_dsp_a.cpp and src/mame/akai/mpc3000.cpp;
  github.com/Tuth/S3000XL-VST; synth-db.com (S3000 specs); Wikipedia "Akai S3000XL".

## The user's list of 2026-11-28: menus, soundtrack, loops, scanlines, 60 FPS life recovery

- **Pause menu.** "Training mode" is gone from the Game page (the title-screen mode menu has it; `fe_training_*` still
  serve it). Warriors Rage's readout toggles (Reach readout, Guard time, Distance, Score, Damage readout) are gone too
  (GameInfo readouts nullptr, 0; the bits still work through `SAMS_PRACTICE ro=`); Frame data covers them. SS64 lost
  Distance and keeps Attack data (it has no Frame data). Checked by screenshots of both games' Game pages.
- **Help line.** The explanation under the rows was cut to two lines with "...". Now a page whose longest help needs
  more lines (up to 7) shows that many, with as many rows fewer on the page (menu.cpp draw_menu: `help_need`, `FITROWS`;
  `text_wrapped` counts lines with draw = false). Careful: `MAXROWS` (2048) is the rows array size; the first version
  reused the name and every window run crashed in ui_update.
- **Soundtrack** (Audio page; settings.ini `arranged_soundtrack` 0 / 1 / 2, the old on / off keep their meaning):
  System Audio (the board's music), Original (CD) (music/NN.* as before), Arranged (music/NNa.* in place of NN.* where
  it exists, e.g. 00a.mp3 for 00.mp3; NN.* otherwise). music.cpp `resolve`: an arranged file is its own g_tracks entry
  (key + 0x1000). "Arranged music volume" is now "Music file volume". Checked with a test harness that compiles
  music.cpp alone (scratch): 12a picked in Arranged, 13 falls back to 13, System Audio plays no file.
- **Loops** (music.cpp): LOOPSTART / LOOPLENGTH (samples, the file's rate; ID3v2.3 / 2.4 TXXX frames, Latin-1 or
  UTF-16, or "LOOPSTART=" comments as in FLAC / Ogg). With them: play to LOOPSTART + LOOPLENGTH, then from LOOPSTART;
  without them (or with unusable ones) the **whole file loops**, end back to start (2026-12-01, user request; for a
  while it played once). MP3s with a LAME header are cut to their gapless
  length first: Windows' decoder gives frames x 1152 - 528 samples (measured on the user's LAME 3.97 files), the music
  starts at the encoder delay + 1 of that, and lasts frames x 1152 - delay - padding (11.mp3: 352,800, as the header
  says). Loop points are scaled to 44.1 kHz for files at other rates. Checked in the harness with LOOPSTART 100000 /
  LOOPLENGTH 150000 on a copy of 11.mp3: the output from sample 250,000 on equals the output from 100,000, sample for
  sample. Not checked by ear; the one-sample question (does Windows drop 528 or 529 at the start?) can't be settled
  without a reference decoder.
- **Music into the cutscenes** (Warriors Rage, "Use character themes in Arcade Mode"): wr_keep_music let a fade through
  only within 200 frames of the stage flag 0x802FB9BF having been on for 120 frames in a row. At 60 FPS the flag is set
  and cleared every other frame, so in a live round the count started over each frame, and a round of more than about
  200 frames had its end-of-fight fade ignored: the theme played on through the win and the story scene. Now the flag
  is latched for 30 frames (as wr60_frame does), and any fade passes once a fight against the theme's opponent has
  been fought (`s_fought`, cleared when the opponent changes). Checked headless (SAMS_LOGREQ, which now also logs
  `[music N] song NN: the file plays / faded out / played to the end / another song asked for`), player 1's health
  held, real-length fights at 30 and 60: the KO fade of stage 3 (frame ~26,900 at 60) stops the theme; the fades as
  each theme starts are still ignored. Also: untagged files now end where the arcade's short songs would.
  Left as it is: the next opponent's theme starts as soon as the opponent's id changes, which can be during the story
  scene before that stage.
- **Character themes** only with Original (CD) or Arranged (`wr_themes_on`); menu name "Use character themes in
  Arcade Mode" (greyed out with System Audio). `tools/data/tracks_sams64_2.ini` (and the user's copy) explain the
  Soundtrack modes, the loop tags, and the theme files: 8X for characters without one, 83 Ukyo, 85 Hanzo,
  86 Kazuki, 87 Sogetsu, 88 Hanma (85a / 88a for Arranged), with commented [song 8X] sections for the jukebox.
- **Scanlines** (fe_d3d11.cpp k_shader): one scanline per line of the 448-line picture (it was one per two, a sine at
  the pixel's centre, which shows nothing at 2x). Each line is lit for its first half and dark (x0.45) for the second;
  each screen pixel averages over the part of the picture it covers, so 2x gives lit / dark rows and 3x lit / half /
  dark. "Scanlines (boosted)" (filter 3) divides by the average (0.725), so the picture is as bright as without (lit
  rows clip on the brightest colours). Measured in hidden-window pictures of the SNK logo: 2x 248 / 112 (boosted
  255 / 154), 3x 248 / 180 / 112. (A test run whose hidden window was resized from 3x to 2x drew a blurred picture
  and no lines: the HD picture after a resize, not looked into.)
- **60 FPS life recovery**: after some hits the yellow part of the life bar comes back: player state +0 (health)
  climbs 17 an update until it reaches +4 (the top of the yellow part). Found by logging every changed word of the
  player states over a scripted fight (temporary, removed). wr60_frame undoes every other step, as for the clock and
  rage. Checked headless: at 60 the steps come every 2 frames, as at 30.
- **Versus: both pick again** (2026-11-29, Warriors Rage; Game page, settings.ini `versus_reselect`, **on by default**
  at the user's request; offline only). In the arcade, when a challenger joins, the player already in the game keeps
  their character and style; only the challenger picks. Now both pick again, and in a Versus from the mode menu the loser
  rejoins by itself after each match, so every match starts at the select wheel. The game's own records (win counts and
  the rest) are left alone.
  - **The reselect** (sams64_2.cpp `wr_versus_reselect`): when a challenger's select screen opens, the game sets the
    challenger's select record to choosing (+0x37 = 1, picks +0x3F / +0x47 cleared) and the player in the game's straight
    to picked (+0x37 = 3, picks kept), both in the same frame (logged byte by byte over scripted challenges). On that
    transition the player in the game is put back to choosing with its picks cleared: its cursor comes back on the wheel,
    then it gets the style step too. Checked: Asura's winner moved the cursor and picked Morozumi Taizan, the next fight
    had player 1 = 0x21; with the option off the winner is locked as before.
  - **Who is in the game**: 0x802438EF (GameInfo::game_on_ram, thought to be "a game is on") is **player 1's** "in the
    game" byte, and **0x8024390B player 2's** (GameInfo::game_on2_ram): mirrored versus runs with RAM dumps, either side
    winning: the loser's drops to 0 at the end of the match while the winner fights the computer. The mode menu's "game
    on" now reads either (title_game_active), which also fixes Start opening the mode menu instead of rejoining when
    player 1 had lost a versus match more than 30 s earlier.
  - **The rejoin** (input.cpp `versus_rejoin_step`, only in a Versus chosen from the mode menu, `g_vs_session`, until
    that game ends): after both sides have played, when one side's byte drops (the loser), it waits for the stage flag to
    go off (the match's end, the win banner) and on again (the winner's next stage: "PLEASE WAIT", then the computer's
    fight), then joins the loser's side (join_step: credits and Start; again after 5 s if not taken) and runs the
    challenger screen unseen up to the wheel (skip_to_select_step). Scripted run (SAMS_TITLEMENU, Versus from the menu,
    player 2's health held low): match lost at 7,438, win banner shown, joined at 7,508, challenger screen 7,600, both
    choosing at 7,708, both styles picked, next versus fight at ~8,300; the same again at 13,708. Off
    (`--set versus_reselect=0`): no rejoin, no reselect.
  - Not done for SS64 (its select has no challenger screen; whether its winner keeps the character is unchecked). The
    "PLEASE WAIT" of the winner's next stage shows for a few frames before the skip starts.

## Mirrored player 2 side (Warriors Rage, 2026-12-26)

Setting `mirror_left` (Game page, "Mirror the 2P side (experimental)", off by default, `--set mirror_left=1`; not online).
A fighter facing left is a mirror image of one facing right, as in 2D fighting games, instead of the same figure turned
180 degrees. It follows the facing, not the player. City of the Wolves was the example, but its game files are encrypted and
were not read: this is built from how such games look.

**How:** fights run along world X. Yaw 0 faces right, 0x8000 left. `func_80109624` makes a matrix from the angles; for a
fighter's own angles (model +0x34) with a yaw past a quarter turn, `game_mirror_hook` negates its Z row. Bones, hit spheres,
trails and held weapons are built on that matrix, so they follow. A victim copies the thrower's angles, so both are mirrored.

**What had to follow** (all in `games/sams64_2.cpp`, hooks in `sams64_2.toml`):
- the facing test `func_801062E8`, which reads the same Z row;
- the stick: in / out of the screen is no longer swapped for a fighter facing left (`func_8016D970` and its users);
- the sidestep (`func_8016BE70`, direction at +0xDC), the roll after a knockdown (`func_80176604`, +0x214), and what the
  computer and the effects make of a sidestep (`func_80191270`, `80191380`, `80192A74`, `80197164`);
- the scripted close-up cameras (`func_801157CC`, `80115F48`, `80116230`): yaw = the fighter's minus the script's. Some
  scripts are already turned round for a performer facing left (0x802335E0); that is skipped so it isn't done twice.

**Tested (2026-12-26), scripted, never by hand:** all 14 characters x 5 attacks x 2 distances: with it on, player 1 and
player 2 always do the same damage. Against the arcade, 12 of 140 differ, by 2 points of health at most (the depth offset between
the two fighters changes a little). An earlier test had one forward+C of Asura miss at one distance. When two blades meet,
the result can differ from the arcade. Sidesteps and rolls go the same way as with it off. Player 1 and player 2 against the
computer, rounds and win poses: fine, also with 60 FPS fights. Off: 15,000 and 12,000 frames of play give the same RAM as the
build before the change.

## SS64: Yuga, Gandara and Kuroko as characters (2026-12-24)

**Picking them:** as Deku (below), with Start held on the highlighted character: **Shiki: A = Yuga, B = Gandara. Hanzo: A or
B = Kuroko** (there is only one: 0C style 1). Either side, one-player or versus. Kuroko's own code (two-player game, D on
the character, C on the style) still works.

**How:** the Deku hooks, now driven by a table (`k_ss_picks` in `games/sams64.cpp`: code in the hidden word, character, style, the
grid's character, buttons, move list). In the fight Yuga is 0B style 0, Gandara 0C style 0. What these two needed besides:
- **Select screen:** their 3D figures are too big for the spot, so ss_deku_place_hook (func_801176C4) and place2 (func_80117854, as
  the stage map comes up) put them further back; Gandara has no pose there, so he stands in his fighting stance. The
  portrait and big name before that stay Shiki's / Hanzo's: we have no pictures of these three.
- **Boss rules off for a picked one**, on top of Deku's: func_800DA340 (a match's start) does not reset Yuga's rounds won, nor his
  opponent's MAX; func_800D8AC8 gives Gandara's opponent the draws (by the second id, 0C at +2). Yuga's change to his
  second form (func_800D65FC) looks at the computer's side only (flag bit 1), so a picked Yuga stays in the first.
- **Left as they are, being how these characters work:** Yuga's rage never builds (func_800DD064), neither can be thrown
  (func_800DC284 / 800DD140), Gandara doesn't flinch and can't guard. No clear achievement for these three; the
  no-damage and time events don't count for Yuga and Gandara.

**Moves.** Codes and damage as in Deku's table below (thousandths of a bar, idle opponent, close). Most entries of their attack
tables are placeholders: Yuga's all give the wheel 77C, Gandara's animation 05A, with no real attack behind them.

| Yuga (0B style 0) | Code | Damage | What it does | Name |
|---|---|---|---|---|
| A | 000 | 91 | claw | |
| B | 001 | 121 | claw, launches | |
| 6+A | 008 | 91 | long claw | |
| 25+A, or 2+D then A | 00D | 60 | low claw | |
| 6+AB | 03D | 152 | a hand strike | |
| C close | 03B > 02B | 243 | throw, the wheel | |
| 6+B | 009 | 121 | sends out a wheel, launches | 金剛 (guess) |
| 214+A | 043 | 137 | purple flame, burns and launches | 魔障 |
| AB, BC, AD, CD, other directions | 003 ... | 0 | wheel around the opponent; hit only one already in the air | 波旬 (guess) |

| Gandara (0C style 0) | Code | Damage | What it does | Name |
|---|---|---|---|---|
| A | 000 | 213 | back of the hand | こづき |
| B | 001 | 274 | upswing, launches | 振り上げ |
| BC | 002 | 213 | wound-up blow, knocks back | 溜め打ち |
| AB, 6+AB, AD | 003 / 03D / 021 > 02B | 0 | spinning swing; never hit at any distance tried | |
| 3+A | 004 | 219 | stomp | 踏みつけ |
| 3+B | 005 | 0 (58 on a retreating one) | smashes the ground | 地面叩き付け |
| 6+A | 008 | 213 | shoulder charge, launches | 肩当り |
| 6+B | 009 | 335 | falls forward, unblockable | 前倒れ |
| 4+B | 00C | 0 from the front | falls backward, unblockable | 後ろ倒れ |
| 2+A, 4+A | 00F / 019 > 032 | 182 (second hit) | low sweep, then a blow | 下打ち |
| 2+B, 3+AB | 010 / 01C > 034 | 182 + 157 / 121 + 157 | up, then down | 上げ下ろし |
| 1+A | 01A | 255 | kick | 蹴り上げ |
| 66+A | 00A > 031 | 121 + 157 | two swings | |
| 66+B | 00B > 033 | 213 + 243 | two lunging bites | 荒れ狂い |
| 236+A / B / AB | 040 / 041 / 042 | 312 / 373 / 396 | rocks fall on the opponent | 瓦礫投げ |
| 623+C close | 043 | 274 | grabs and bites | 噛み付き |

- Second hits come by themselves. Neither has any chain that needs another press (tried after every real move).
- Gandara's list also has AC (03E) and AB (03F), animations 814 / 815: they never came out, standing, at MAX, after other moves, or
  while being hit. AB is always 003.
- **Names** from kakuge.com/wiki (pages 壊帝ユガ and 巖陀羅), which give descriptions but no inputs. Gandara's are from 侍魂 完全攻略マニュアル,
  whose own note says he has no named moves. Matched by eye with the descriptions. Not matched: 降り下ろし, 跳ね突進. Yuga's first form
  has three: 魔障 is the only one the second form lacks, as animation 81C is; the other two are guesses.
- The Moves page: sections 1E Yuga, 1F Gandara; Kuroko's say how to pick him.

**Tests** (`work/bosspick/`, headless): each pick on both sides, the pairs and mirrors, versus wins and losses with the winner staying
on, draws, one-player wins (up to four opponents), losing and continuing, Deku then the computer's Yuga (both forms, boss rules intact)
to the ending as Yuga, Gandara and Kuroko; Kuroko's own code; Deku and Dekuina on both sides; the Moves page in a
hidden window. 3,000-frame fingerprints unchanged: SS64 AEA96BFD898AFBC4, WR 168F515C436099C3. Not checked: netplay, savestates
made with these picks, a real gamepad. A trap: jumping straight to stage 9 by a RAM poke gives a black screen with any character.

## SS64: Deku and Dekuina as characters (2026-12-22)

**Picking them:** on the character select, highlight Haohmaru, hold Start and press **A for Deku** (shown as Slash,
修羅) or **B for Dekuina** (shown as Bust, 羅刹). Either player, one-player or versus. There is no style or colour step:
each takes the side's own colour, so in a mirror match both look the same. The announcer still calls Haohmaru, and
his face stays lit on the grid.

**How (all in the game's RAM and from its own controls, so savestates, replays and netplay see the same thing):**
- The game has a hidden pick of its own, Kuroko (0C style 1): D held on the character, C on the style, in a two-player
  game. It sets the player's words 0x8005DC80 and 0x8005DC88 (4 apart per player); func_80122D10, state C7, then
  keeps the real pick at +4 / +A / +E of the character struct and puts Kuroko in. We use the same route with 0D / 0E in
  the first word instead of 1. The original code still works.
- Structs: P1 0x8003DBD0, P2 0x8003DEA8: +0 character, +2 a sub id (0B Yuga, 0C Gandara, 0D Kuroko, 0E Deku, 0F Dekuina), +8 style, +C colour,
  +12 rounds won, +50 flags (bit 0 human, bit 1 computer), +204 health (0x10000 full), +22C MAX. In the game both are
  **style 1** (0D style 1 Deku, 0E style 1 Dekuina); their style 0 is Kuroko with an animal's model.
- Hooks in `recomp/sams64.toml`, code in `games/sams64.cpp` ("Deku and Dekuina as picks").
- **After a fight** the kept pick (+4) has been overwritten with 0D / 0E, which has no portrait. ss_deku_keep_hook /
  ss_deku_kept_hook put Haohmaru back there and set the words again, so whoever stays on stays Deku; choosing again
  clears them.
- **Boss rules off for a picked one** (ss_deku_plain). The game knows 0D / 0E by number: func_800D78F8 never lets them
  lose a match by rounds (only in the 一閃の極み duel), func_800E65C0 gives them MAX at low health in any round,
  func_800D8AC8 gives their opponent the draws, func_8012053C / 801206DC draw a third win box. A picked Deku gets the
  ordinary rules; the computer's keeps the boss ones.

**Portraits and names.** `GameInfo::sprite_picture` lets a game replace a sprite's picture as it is drawn (zoom, white
flashes and fades still apply). Portraits: `recomp/portraits/deku.png` and `dekuina.png`, 256x304, cut from SNK artwork
the user supplied: **git-ignored, never commit**. Without them Haohmaru's portrait shows. The names are the game's own
victory-card lettering, 5x12 tiles (`k_deku_name`), read from the ROM.

**Commands in the data.** The game data's command list is at record +0x40 (ids), with pointers from [0x80180008]; a
command is steps of {mask, value, window, result}; attack code = result + 0x3C. Parser func_800E1FF8; the developers'
printer func_800F0680. Reassigning a move means pointing a list entry at another command or giving a command new steps.

### Move tables
Numpad notation, facing right. Code = attack code at struct +5A. Damage = health lost in thousandths of a full bar,
measured on an idle opponent at the start distance (so range and juggles matter; not a frame-data table). "x > y" = the
first code runs into the second. Motions 46 and 4..6 need only 4 and then 6 with the button.

**Deku, special moves**

| Input | Code | Damage | What it does |
|---|---|---|---|
| 236+B | 03F | 182 | throws a hand forward; a whirlwind rises at the opponent and launches |
| 623+B | 03E | 182 | bent-over close body strike |
| 421+A | 040 | 229 | leaps up, lands with a fiery ground strike |
| 421+B | 041 | 253 | leaping somersault slam with the weapon |
| 46+AB | 042 | 253 (329 at MAX) | weapon thrust, then a heavy swing that launches |
| 236+AB, MAX only | 043 | about 698 | super: energy, screen cut-in, explosion. Without MAX: the 2+AB normal |
| ABC, MAX only | 032 | - | rage explosion. Otherwise AB comes out |
| BCD | - | - | Issen; only when the game allows it, otherwise BC |

**Deku, normal moves:** A 000 (152), B or BD 001 (213), BC 002 (213), AB 003 (152), 3A 004, 3B 005 (274), 1B 006 (304),
6A 008, 6B 009 > 02E (182 + 183), 4B / 4AB 00C (304), 4A 019, 1A 01A, 3AB 01C, 1AB 01D, 6AB 03D (121), AD 021,
CD 01F > 035 (109), throw C 03B > 039 (109), C, C 03B > 03A. Dash: A 00A (91), B / AB 00B > 02E (182 + 183). Crouching:
2A 00F (152), 2B 010 (231), 2BC 011 (243), 2AB 012 (243). Side-step (2+D): A 00D, AB 00E, B 01B (243). Air: A 014,
B 015 (268), AB 017 (268), 2A 018 (121). Rising (double-tap up, or 8+D): A 07E (73), B 07F (146), AB 080 (73).
**Chains:** A, A 000 > 02B (257); A, B 000 > 02C (298); CD, A 01F > 035 > 087 > 044 (> 045); CD, B 01F > 035 > 05E > 05F.

**Dekuina, special moves**

| Input | Code | Damage | What it does |
|---|---|---|---|
| 236+A | 03E | 97 | crouching sweep that launches |
| > A before it hits | 04B | 394 | leaping long-blade slash |
| 236+C | 043 | 0 | leaps and lands standing on the opponent's shoulders |
| > A or B | - | 182 | slash from there |
| > 8 | 04E | 0 | jumps off |
| 623+B | 03F | 182 | rising slash with ice |
| > 4+B | 038 | 287 in all | follow-up slash |
| 623+C | 041 | 182 | leg-scissor throw |
| 4+C (also 421+C) | 040 | 182 (340 at MAX) | grabs and stabs |
| 214+A | 046 > 04A | 306 | low long blade swing |
| 214+B | 047 > 04B | 394 | leaping blade swing |
| 421+A | 048 | 457 | jumping spin blade; hold the last 1 a moment, or 2A comes out |
| 46+B | 042 | 142 on a floored opponent | drops and stabs the ground, twice |
| 421+B, MAX only | 049 | not measured | super: sinks into the ground, screen cut-in, blade strike. Without MAX: 2B |
| ABC, MAX only | 032 | - | rage explosion |
| BCD | - | - | Issen, when the game allows it |

**Dekuina, normal moves:** A 000 (60), B 001 (134), BC 002 (243), AB 003 (134), 3A 004 (48), 3B 005 (73), 1B 006 (97),
6A 008 (73), 6B 009 > 064 (85 + 84), 4B 00C (97), 4A 019 (60), 1A 01A, 3AB 01C (109), 1AB 01D (121), 6AB 03D (134),
AD 021, CD 01F > 06B (109), throw C 03B > 039 (109). Dash: A 00A (73), B 00B > 045 (97 + 84). Crouching: 2A 00F (48),
2B 010 > 065 (36 + 32), 2BC 011 > 065, 2AB 012 (134). Side-step (2+D): B 01B (73). Air: AB 017 (219).
**Chains:** A, A 02B; A, B 02C; A, A, B 02D > 060 (226); A, A, 6B 02E; the same after 4A, 1A and AD; BC, B 002 > 026;
1AB, B 01D > 05C; 2D B, 6B 01B > 05F (167); CD, A 08C > 09B > 08C ...; CD, B 090 > 097 > 090 ...

### Deku's and Dekuina's move names (2026-12-22)
Names from kakuge.com/wiki (page 木偶♂, which covers both); it gives no inputs. Matched by trying the same inputs as Deku /
Haohmaru and as Dekuina / Slash Shiki, comparing the attack code (struct +5A) and animation number (+5E), and by the page
listing Dekuina's specials in the order of Shiki's published list.
- **Certain** (same numbers as the model's named move): Dekuina's combinations, except those listed as not seen below; 623+B 天咆輪・陽 052/02A at MAX, 4+B
  after it, 4+C 首刀 040/023, 623+C 黄泉落とし 041/024, 46+B after it 奈落落とし 042/683, 236+C 蓮華舞 043/025 with A 04C/676,
  B 04D/677 and a direction 04E/68E, 236+A 露祓 03E/029, 9+A 空華・阿 081/0C0 with A, B, C, 7+A 空華・吽 083/68C; Deku's 421+A / B
  烈震斬 (040/0DC, 041/01C) and 炎界地獄 (his only super, and the user's own name for it).
- **Inferred**: Deku's dash B, 236+B and 46+AB have animations of his own numbered 7F8, 7F9, 7FA, in the page's order 二連地獄斬,
  旋風裂斬, 暗黒割砕刃; 623+B is then 剛破, a body blow. Dekuina's 214+A / 214+B / 421+A (7F4-7F6) take the last three names, the
  gods, in order. 236+A's follow-up A (the same attack as 214+B) is アーカーシュ ニカルナー ワーユ, the partner of 236+A's name.
  Her super is ニシュムバ rather than パーピーヤス: the latter is 波旬, Shiki's 天魔波旬 (623+AB), whose input gives Dekuina an ordinary
  AB, as Haohmaru's 4632+AB gives Deku 暗黒割砕刃 instead of 天覇封神斬.
- **No input found**: 木偶式天覇封神斬, パーピーヤス, ウルナー パイル (Shiki's 影踏み, AB after 奈落落とし: 027/667, Shiki only).
- Not seen: 9+A's D follow-up and all of 7+A's (B, C, D), for Shiki too, at any delay tried against a standing opponent: the inputs
  are Shiki's published ones. 1+AB (01D) needs 1 held 6 frames or less before AB; at 12 the crouching AB (012) comes out.
- 9+A and 7+A need the direction 1-2 frames before A: 3 or more gives a jump attack, exactly together an ordinary A.
- The page gives the 7+A follow-ups as クハプシュパーア again; written as フーム here, as Shiki's are 空華・吽.

**The words.** Dekuina's combinations are Hindu holy places (as Shiki's). Each note in the list starts with a literal
translation. The specials are mostly Hindi rather than Sanskrit,
some of it Persian (gardan, naraz) or Turkic (chaku) by origin; the grammar is word-for-word from a dictionary.

| Katakana | Devanagari | Reading | Meaning |
|---|---|---|---|
| スリーヨーダイ / スーリヤースト ワーユ | सूर्योदय / सूर्यास्त वायु | sūryoday / sūryāst vāyu | sunrise / sunset wind (Sanskrit) |
| ナーラーズ ホーナー | नाराज़ होना | nārāz honā | to be angry (Hindi) |
| クハプシュパー ア / フーム | खपुष्प अ / हूँ | khapuṣpa a / hūṃ | sky-flower, something that doesn't exist; first and last sounds (Sanskrit, 空華・阿 / 吽) |
| ガルダン カトナー | गर्दन काटना | gardan kāṭnā | to cut the neck (Hindi) |
| ブーミ ギラナー | भूमि गिराना | bhūmi girānā | to throw to the ground |
| チャーク ギラナー | चाकू गिराना | cākū girānā | to drop the knife (or चाक, wheel) |
| ウルナー パイル | उड़ना पैर | uṛnā pair | flying foot |
| カンダー チャルナー パイル | कंधा चढ़ना पैर | kandhā caṛhnā pair | foot that climbs the shoulder |
| ニカルナー / バーグナー チャークー | निकलना / भागना चाकू | nikalnā / bhāgnā cākū | emerging / fleeing knife |
| アート パトクラム | आठ पत्रकम् | āṭh patrakam | eight leaves (八葉); the second word is a guess |
| ブーミ チャルナー ワーユ | भूमि चलना वायु | bhūmi calnā vāyu | wind that goes along the ground |
| アーカーシュ ニカルナー ワーユ | आकाश निकलना वायु | ākāś nikalnā vāyu | wind that comes out into the sky |
| ヴリトラ, メーガナーダ, ルドラ | वृत्र, मेघनाद, रुद्र | Vṛtra, Meghanāda, Rudra | Indra's serpent foe; "cloud roar", Ravana's son; the storm god (Sanskrit) |
| ニシュムバ, パーピーヤス | निशुम्भ, पापीयस् | Niśumbha, Pāpīyas | demon slain by Durga; "the more evil one", Mara (Sanskrit) |

### The Moves page knows SS64's characters (2026-12-22)
`GameInfo::movelist_id` (ss_movelist_id) gives the list's section for each player: id x 2 + style (0 Slash, 1 Bust) for
00-0A, 1A / 1B Kuroko (0C style 1), 1C Deku, 1D Dekuina, 1E Yuga, 1F Gandara. Ids: 00 Haohmaru, 01 Nakoruru,
02 Genjuro, 03 Ukyo, 04 Galford, 05 Hanzo, 06 Kazuki, 07 Sogetsu, 08 Hanma, 09 Shiki, 0A Rimururu, checked by picking each and
reading its name in the fight (09 by elimination); 0B on the select grid is the random slot. Checked in hidden windows: Deku
(at the select screen and in a fight), Dekuina, Bust Hanma.

### Tests
- `SAMS_MOVETEST=N,K,file` (savestate.cpp): saves the moment at frame N, tries each line of the file from it for K frames
  and logs what the watched RAM did. Line 1: addresses to watch; then "name|steps[|picture folder]" (no "|" in names).
- Checked headless: both sides, mirror matches, one-player wins (three opponents), a versus win staying on, a lost
  versus match and then choosing plain Haohmaru, a one-player loss and continue, the story's Deku fight against
  Haohmaru and against a picked Deku (boss rules intact), the Kuroko code. Hidden 1280x720 window, Enhanced: pictures
  right. 3,000-frame fingerprints unchanged: SS64 AEA96BFD898AFBC4, WR 168F515C436099C3.
- Not checked: netplay, loading a savestate made as Deku, the training dummy, an ending as Deku.
- A trap: rewriting health while the 一閃の極み duel runs freezes the duel. That is the test, not the game.

## Music loops, downloads, the launcher and achievements (2026-12-22)

### Loop tags
- `tools/set_loop_tags.py LIST.txt FOLDER` writes ID3v2 TXXX LOOPSTART / LOOPLENGTH (samples at the file's rate, from the
  gapless start) without touching the audio or the other tags; the list for SS64 is `tools/data/music_loops_sams64.txt`.
  **LOOPLENGTH 0 = plays once** (jingles, endings); no tags = the whole file loops.
- Songs that are the arcade recording have the board's own loop length, measured by recording the emulated board
  (`SAMS_JUKEBOX_PLAY=01NN --jukebox --headless --wav`) and comparing. Two of them loop later than the file is long (03o,
  0Do): there the loop is the best one inside the file. Arrangements have a loop chosen by similarity, marked "similar" in
  the list; 0D, 0E and Jet Black are the weakest matches. Not checked by ear.
- `music.cpp` blends the 10 ms before the loop's end into the 10 ms before its start, so the seam can't click.

- Warriors Rage's list is `tools/data/music_loops_sams64_2.txt`. The board's loop lengths come from the song data; the 15
  recordings long enough to hold them repeat at those lengths. 0A, 14 and 15 are shorter than the arcade's loop: a repeat inside the file.
  Arrangements 05, 06, 07 and 09 (Puppet Master) have no close repeat, so they start again from the top.
- Warriors Rage's Victory jingle is no song but the sound request `81 B9`, asked for about 1 s after a match is won, whoever
  wins (the board's recording matches the album track at .98). `music_effect_request` plays a file named after such a
  request (`81B9.mp3`) once, beside the song; not in online play or the jukebox.

- `tools/trim_lead.py LIST FOLDER` cuts the silence album tracks start with (about 0.4 s) without re-encoding and moves
  the list's loop points. Used on both games' files (2026-12-22), Warriors Rage's with `11.mp3=0.380 12.mp3=0.384` (those start with the end of the
  track before). `music_effect_request` also skips silence at a sound file's start.

- Downloads from MEGA (2026-12-22): the ini files have mega.nz links. MEGA has no direct links, so `launcher.cpp` (`Mega`) asks
  its API for the file's temporary address, decrypts it (AES-128-CTR, key after the #) and checks MEGA's checksum. One-file
  links only. Tested with the real links: 50 + 2 + 33 files, identical to the originals. MEGA limits free downloads per
  connection (error 509, reported as such). A new pack needs a new link in `tools/data/sams64*.ini`.

### Achievements (`achievements.cpp`; the list is `docs/ACHIEVEMENTS.md`)
- They only read RAM, once a frame. The game's file fills in `AchMatch`; the rules are shared.
- SS64: struct flags +0x50 bit 0 human / bit 1 computer, +0x12 rounds won, +0x204 health; 0x8006A4C0 = fights won, up by
  one in the frame the last round is won (10 = Yuga beaten). His fight's round marks run on from Deku's one round, so
  rounds are counted per match, not read. The opponent is Gandara (0C) once he has stepped in (func_800D6C0C).
- WR: [gp+0x3448 + 4p] player state: +0 health, +0x14 rounds won, +0x18 fights won (10 = Yuga). 0x802438EC / 0x80243908
  = that side is played by a person. Gandara: func_8015F124, limits 36 / 32 / 28 s for matches 3 / 4 / 5, match 6 always,
  only at 1-1 and once a game (+0x40). Yuga's id turns from 0B to 1B after his first lost round.
- `SAMS_ACH_LOG=1` prints rounds and matches as they are judged and lets scripted, headless runs count.
  `RL_ACH_TEST=1` is the library's own test log.

### The launcher (`tools/install/launcher.cpp`) and RecompLauncher
- Its header lists the command line. The games are found next to it (Setup's install, or `recomp/`) or in
  `recompdata/game`. `python tools/install/make_package.py --launcher recomp` builds only the launcher.
- `build_from_rom.py --update` keeps a stamp per game (`roms/<game>/.built`, a hash of the source), says "Already built"
  when it matches, and rebuilds after an update from the ROM data already unpacked.
- RecompLauncher can't show a button of our own (its `actions` only open or clear folders), so its settings page has "Show
  the games' own launcher", which brings up ours with the download button.
- Under RecompLauncher (`RECOMPLAUNCHER`) errors are not shown in message boxes, and Big Picture starts full screen.

- **Checked against RecompLauncher's guide (2026-12-22)** (its docs\DEVELOPERS.md and ADD-SUPPORT.md): one download per system, never
  an installer alone. So there is one zip, `-Windows-x64`, with Setup.exe, the launcher and `recomplauncher.json`. Each game
  has `"console": "arcade"`. The store lists us as `sixty-foursamurai`; the games' ids `ss64` and `wr` must never change.
  The file passes their schema. Not tried in the real RecompLauncher (Developers > Add a build).
- `--update` skips the "other files in this folder" check: RecompLauncher may put saves back before the first build.

### Against false virus alarms (2026-12-22)
- Every exe we make (Setup, launcher, N64Recomp, the built games) has version details, a manifest without administrator rights
  and a PE checksum (`set_checksum`; the linker leaves 0). Nothing is packed or stripped. There is no code-signing certificate.
- What can still look suspicious: the launcher downloads and decrypts (MEGA), and Setup compiles programs. Report false alarms
  at https://www.microsoft.com/wdsi/filesubmission (sign-in needed) and to the antivirus maker.

## Cel shading (2026-12-26): done, off by default

Setting `cel_shading` (0 / 1), Display page (`cel_outlines` removed 2026-12-31: always thin); needs Enhanced graphics.
- **Fighters only** (user's wish: no stages, no boot logo; no outline on WR's floor or on sword swings). A fighter's polygons
  are lit (packet[1] & 8) and use 256-colour textures; stages, swing trails and sparks are unlit; the boot logo is the only lit
  4bpp model. Checked over 14,000 frames of each game (env `SAMS_CELLOG=1` prints each kind of lit polygon once).
- video3d.cpp carries smoothed normals (averaged over a model's vertices at the same place) and the light; hd3d.cpp's
  `kShaderCel` flattens the texture (Kuwahara, strong fine detail kept) and draws two tones and a highlight; `kShaderInk` draws
  the outlines from the second difference of 1/distance and of the normals, only where the nearest thing is a fighter, and not on
  thin things such as blades. Everything else goes through its own shader (`psrest`) with the plain look.
- **Each fighter's own light** (2026-12-27, user's design after Guilty Gear Xrd: every character has a light that touches nothing
  else in the scene). `fighter_light` (video3d.cpp), once per picture and player (packet flag 0x100 = player 2, his weapon and
  companions included): two feet ahead and two feet to the side, at head height (the height is our choice), measured from his
  model's own axes, so it turns with him on every axis and a pose, throw or spin doesn't move it. 1 foot = 52/32768 eye units.
  The side is the one towards the camera; it changes after 5 pictures facing the other way and slides over in 3.
  - Axes (`GameInfo::fighter_axes`): SS64 the 3x4 matrix 0x3C before the position that [0x8003DBD0 / 0x8003DEA8 + 0xAC] points
    at, seen through the hardware camera; WR model + 0x4C (model = [fighter object + 4]), view matrix at [0x802FB328]; it includes
    the mirror option. Rows: ahead, up, side. The select screens have only leftovers there: the hips' heading is used
    instead (first lit block of the fighter; X ahead, Y up). On a stage (the stage flag is set) the model's own axes are always used.
  - `soften_normal` bends the normals halfway to a plain ellipsoid round each body part, against small stray shadows: a stand-in
    for Xrd's hand-edited and transferred normals. The outlines use the unbent ones. Real per-face edits are not attempted.
  - Bug found on the way: the first version (2026-12-26) reused the plain shader's input layout, which leaves out what that
    shader doesn't read, so normals and light arrived as nothing: no shadow side was ever drawn. The cel shader has its own now.
  - Diagnostics: `SAMS_CELLIGHT=1` (now and then) or `2` (every picture) logs axes, side and light; `SAMS_CELVIEW=1` shows light and
    shade only, `2` the normals, `3` the way to the light.
  - Sources: slideshare.net/slideshow/guilty-gear-xrdtips-124324946, gdcvault.com/play/1022031.
- Off: identical to the build before it (a few pixels by 1 level, which two runs of one build also differ by).
  On: 60 fps at quality 5 in 1920x1080 here.

## Sprites past the right edge in widescreen (2026-12-26): fixed

WR's big flag by the torii gates (user report) vanished the moment it was wholly past the 4:3 screen's right edge, and earlier jumped
about at the left. The game doesn't drop it: sprite positions have 10 bits (-512..511), so at column 512 it comes back at -512.
`draw_sprites_buffer` now adds 1024 to a sprite that lies wholly left of the left margin when that puts it in the right margin.
Checked walking the stage both ways; 4:3 unaffected.

## Full-screen pictures in widescreen (2026-12-26)

User request: carry full-screen pictures (such as WR's card that splits before a match) on into the sides, not by mirroring, with
the paper's round spotlight kept and the texture darkening towards the screen's edge. The art ends at the 4:3 edge in the ROMs.
- **How** (extend2d.cpp): image quilting. Patches (52x52, 12 overlapping, cut along the least visible seam) from the outer 110
  columns are laid outwards; only patches with even light are used. They are then relit: when the picture gets darker with the
  distance from its middle, by that same curve (measured round the circle), else by its edge's light, falling away (a plain colour doesn't fall away). Patches much darker than
  the place they go to, or of another colour, are avoided and relighting is limited (2.5x): it brought out coloured speckles. The result
  is a map: margin pixel -> source pixel and light. It is drawn through the current palette, modifiers and fade registers, so
  fades, flashes, slides and splits need nothing more. No picture data is stored or shipped. 30-50 ms per picture on another
  thread, waited for (up to 60 ms) so the sides are there from the first frame; not during fast animations.
- **Which** (video.cpp): `layer_picture` / `find_layer_pictures` find them by themselves: a tilemap page that fills the screen
  (400+ rows) and whose edge columns are drawn, up to where the map stops carrying it on (WR's red warrior is 560 wide). A map that
  goes on is a panorama and is its own margin. With a stage up only plain covers and lone backdrops count (SS64's cherry
  trees). `sprite_pictures_extend` does the same for pictures made of unmagnified sprites side by side (WR's red card: 4 sprites,
  the two halves part). Layers that don't belong in the margins are hidden there.
- `k_wide_screens` (mirrored strips) still handles the select screens and SS64's Issen; WR's two entries for the paper are gone.
- A flash that brightens the whole palette is told apart by its darkest colour (`lift`) and added after the relighting.
- Seen in 16:9: both intros, titles, selects, WR's challenger / versus cards, one-player games of both. **Not seen: the endings**
  (same rules apply) and 21:9. WR's continue screen (a dimmed stage) is 4:3 as before, as are the intro's narrow picture strips.
- Env `SAMS_PICLOG=1` prints each picture found and how long it took.

## Next

1. Check the widescreen fixes in a window: SS64 stage culling and the black-bar hold; apply the culling
   fix to Warriors Rage (see "Culling in widescreen").
2. Arranged soundtrack: try real files in a window; a list of every song number.
3. Real SS64 artwork for the menu picture. Resource export: Warriors Rage 2D and text done (see "Resource export"); Japanese ending text decoding, other characters' endings, glTF models/animations; SS64 not tried with the tools yet.
4. Warriors Rage: culling; character names and moves for the move list (see "Not done yet for Warriors Rage").
5. Music: output filter (7 kHz) as a setting; fit the delay effect to the hardware recordings (see "Music dynamics",
   and "The Akai S3000 and the L7A1045" for where to look).
6. Frame data for Warriors Rage (see "Frame data"); decode WR's BOX HIT and SS64's ATTACK DATA readouts.
7. Warriors Rage at 60 FPS: the user's verdict on `SAMS_WR60`; then the per-update counters (see "at 60 FPS").

## Ideas for the end product

- **Warriors Rage debug mode.** Done: see "Debug menu: works".

## Samurai Shodown (2019) models in place of the fighters (2026-12-29): Haohmaru works in both games

User request, with the clothing's physics kept or baked. Verdict: feasible as a picture-only option, fed by files each user exports.
- **Source.** Steam build, UE 4.21, two paks (29 + 13 GB, version 7) with an encrypted index; not opened. Others have exported its
  models with UModel (gildor.org topic 6910); animations (SNK's `_OTRA`) need a special build. Texture export is unconfirmed.
  Polygon and bone counts, and which clothes are cloth, are unknown until a model is exported.
- **Clothing.** The program's symbols have NvCloth and `UBattleSkeletalMeshComponent` with `SkipClothSimulation` / `InvalidateCloth`, so
  cloth is simulated live and restarted by hand; its motion isn't in the animations.
- **Our side.** A fighter is 15-35 rigid lit parts, each with its own matrix per 3D picture. `skel.py` (in work/cel, git-ignored)
  finds the skeleton from those matrices alone: parts joined at a point that stays put in both. Asura, Haohmaru, Nakoruru and Hanma: 13-31
  moving bones, joints fit within 1 unit (a fighter is about 300 tall). Not joined: one part of Hanma, and Nakoruru's hawk (rightly).
- **Overlap.** WR's Haohmaru, Nakoruru, Genjuro, Ukyo, Galford, Hanzo, Kazuki, Sogetsu, Shiki, Rimururu are in the 2019 game (some as
  DLC); Hanma, Asura, Taizan are not, nor Yuga, Gandara, Deku / Dekuina.
- **Drawing.** `models3d.cpp` loads `recomp/models/*.hnm` (git-ignored; format in `models3d.h`). `video3d.cpp` collects the matrices of
  the replaced parts into a pose; `hd3d.cpp` skins the model with them, in place of those triangles, cel shading and ink included.
  Enhanced picture only: the original-graphics picture keeps the game's fighter. Setting: Display > Replacement models, shown only when a
  model is loaded.
- **What stays the game's.** Blood and shadows. The sword, scabbard and gourd are the 2019 ones, on the game's own parts.
- **Skeleton.** With every part's rotation at zero the figure stands upright, X ahead, Y up, Z to his left. Haohmaru's joints are the same
  within a unit in both games. Parts: SS64 130BA0 (Slash and Bust), WR 22E111 (Slash), WR 1A0042 (Bust), 7 apart; tables in
  `tools/models/characters.json`. Other fighters need their own table: the part order differs.
- **Converter.** `tools/models/import_model.py` (Python 3, numpy, Pillow) reads PSK or glTF, finds the facing and the 15 bones, turns the
  limbs to the upright pose and stretches each to the original's length (so a squat model gets the game's proportions). `--list` prints a
  skeleton, `--bone` names one, `--width --head --hands --feet` scale the rest.
- **Tested** with a made-up mannequin (Unreal-style names, A pose), as PSK and glTF: all four Haohmarus, cel on and off, WR widescreen,
  fire and hit tints. 160,000 triangles: 59 fps at 1080p, quality 5. No model installed: same fingerprints, same pictures.
- **The real model.** UModel export of `Character/001HAO` (PSK + TGA), converted with `--folder DIR` and the recipe in `characters.json`:
  94,000 triangles, 59 fps at 1080p. The colour texture's alpha is shading data, not holes. Body pieces 13, 14, 17 are the coarse meshes
  its cloth simulation moves (coat, trousers, sash): not drawn, but what live cloth needs; piece 7 is a cut face.
- **Proportions.** With equal joint heights he was still stockier than the original, measured part by part: hips and feet 35-45%, torso and
  legs 15-35%, head 13%. The recipe narrows those (`build`, `head`, `feet`), raises the belt (`raise_hips`), lengthens coat and trouser
  legs (`stretch`; the coat follows the thighs, as the original's does), closes the hands into a grip and tints the skin.
- **Torso.** The game's chest joint is at the waist, the 2019 one is higher: matching them stretched the upper torso by a third. `fit()`
  now scales the whole torso evenly, by the height of the head.
- **Faces.** The game swaps head parts; each head part picks one of ten expressions made from the 2019 face bones.
- **Colours.** A fighter's 256 colours have the same layout in every outfit and both games (ranges under "palette" in `characters.json`:
  skin, light and dark cloth, wraps, sash, gold, hilt, gourd, scabbard, cord). The converter writes masks of those areas (HNM4) and each
  part set's home colours; per picture `palette_tint` compares the live palette with them, and the shader scales an area that keeps
  its hue and recolours one that doesn't. Burning and flashes go through the same path. "home" must be the colour the TEXTURE has, not the first
  outfit's: with the latter the scabbard stayed 2019 navy in outfit 1.
- **Bust.** SS64's Bust uses Slash's parts and differs by palette only. WR's has his own (1A0042), so `variants` makes a second file,
  `haohmaru_bust.hnm`: scars, harder faces, torn hems (`cuts`), and `wings`, the ragged cloth over the shoulders. The 2019 coat has
  nothing like it, so `wing()` builds a sheet out of the coat round each arm hole.
- **Trousers and tail.** The 2019 trousers are one piece with a low seam: between spread legs they made an arch, where the original's
  thighs are closed cones that overlap past the middle. `trousers()` (recipe "legs") cuts them along the middle, gives each leg an inner
  side with a small picture of its own, and adds a gusset held by both thighs that rounds the point. The coat's tail stays in one
  piece, its middle with the hips, cut to a point. `stance.py` (work/cel) draws model and original in the same made-up stances.
- **Checked.** All eight outfits against the originals, cel off; four with cel on or in moves (hit, knocked down, burning, crouching). HNM3 files
  load; fingerprints as before (AEA96BFD898AFBC4, 168F515C436099C3).
- **Moving clothes** (2026-12-29, setting `moving_clothes`, on). Live, not baked: `cloth3d.cpp`, on the processor, once per picture.
  - The converter (`tools/models/cloth.py`, recipe "cloth") lays a net of points over each loose piece (coat or Bust's torn top and
    shoulders, sash ends, trouser legs, hair, the scabbard's cords: about 1,000 to 1,400 points) and gives every vertex four of them
    (HNM5; HNM1-4 still load, without cloth). The 2019 simulation meshes (13, 14, 17) aren't used: they don't fit the cut and reshaped clothes.
  - Each point swings round the place the body takes it to, in the game's world, in steps of 1/240 s: weight (only what differs from
    how it hangs on an upright figure, so at rest nothing changes), a pull back, ties that don't stretch, a farthest distance, and
    layers (trousers 1, coat 2, sash 3) that stay outside those below. The renderer adds the drift and the normal's turn.
  - The world comes from `GameInfo::view_camera`: SS64 the hardware's rotation and the camera's place at 0x8001CE00, WR the matrix at
    [0x802FB328]. Both read when the hips are drawn: a picture earlier or later makes the fighter jitter.
  - Against cloth showing through cloth: linings go by the points of their outside, the drift is smoothed over the net, the trousers'
    lining is moved in 2 units, and each layer counts as 2.5 units nearer in depth.
  - A jump of more than 160 units, or 12 pictures without him, starts over; after-images each get a state, copied from the nearest.
  - 0.7 to 1.2 ms a fighter usually (`SAMS_CLOTHLOG=1` logs it and how far each layer is out). 1080p, quality 5, cel: 3,400 frames in 59 s
    with, 62 s without: no measurable cost. Checked: both games, Slash and Bust, cel on and off, WR's 2P mirrored; fingerprints as before.
  - Leftovers: a few dots at the back of a sharply bent knee; clothes don't touch arms, the sword, the other fighter or the ground.
- **Drawn models** (2026-12-29): an own Slash Haohmaru after Senri Kita's artwork, `tools/models/make_haohmaru.py` (shapes by code: `sculpt.py`; ink:
  `brush.py`; seat, cloth: `haohmaru.json`; parts, joints, palette ranges: `characters.json`). Needs nothing of the 2019 game.
  - First try, everything drawn by smooth strokes and flat patches: looked like a TV cartoon. What carries the style is the ink itself, so
    it now comes from the games' own pictures (`work/refs`, written from the player's ROM by `tmexport.py`): the victory portrait is
    warped onto the front of the face (`MARKS`: place on the head <-> pixel), the clash's profile onto temples, cheeks and ears, and six
    brush strokes (`STROKES`) are pulled straight and laid along every line, fold and lock of hair. The model file thus holds SNK's art:
    it stays in `recomp/models/` (ignored). The scripts hold none.
  - Section flags: 2 = drawn, a chart of flat colours; 2+4 = a painted picture; 2+1 = ink strokes (alpha: coverage). In the first two alpha
    is how much lighter or darker than the light has it. Shader `drawn()`: three hard tones and black; outlines thin (once thicker, most underneath).
  - `replacement_models`: 0 off, 1 drawn first, 2 imported first; a fighter with one kind only has that one.
  - Work tools in work/cel: `face.py` (artwork beside the model), `kita.py` (preview), `run2.sh`. 334,000 triangles; 3,400 frames in 61 s, 60 s
    without a model. Fingerprints as before.
  - Second round, for depth. Two painted faces, victory portrait from ahead and the clash's from the side (mouth closed by `shut()`), as
    one picture can't serve both; section flag bits 16-17 (1 ahead, 2 side), chosen per picture by how far the head is turned (hd3d.cpp).
    The profile picture is stretched row by row to the model's outline. Neck and chest from the victory portrait (`CHEST`), one half mirrored.
  - Shadows are painted, not left to the light: `hollow()` darkens where a shape closes in, `deepen()` lays a two-step wedge along each ink
    line. The light counts 0.8 on those, 0.4 on pictures: at full strength it washed the mid tones out. Grey dry-brush sheen on black.
  - The forelock's crescents are traced from the clash (`CRESCENTS`); the ponytail is ten big blades, tapered to points.
  - Third round, after measuring him against the art (`versus.py`): where they differ, the art wins. Replaces parts of the above:
    - Hair: the drawings themselves as cut-out sheets (`TAILBOX` Issen, `LOCKBOX` clash) that wave across him; the forelock leans away from
      whoever looks at him, so the face stays free. Cap: the clash's hair with its grey.
    - Cloth: pieces of the pictures pulled straight between two traced lines (`PANELS`, `ruled()`): two coat panels and a trouser leg from the
      super's picture, the upper garment's front from the victory portrait (its yellows read as white and greys).
    - The victory portrait shows his left; seen from his right it is mirrored. Section flag bits 16-18: 1 ahead from his left, 3 ahead from
      his right, 2 side, 4 / 5 anywhere on his left / right. The clash's face from about 45 degrees on.
    - Skin tones: mid f6a24e (art f6a25a), dark c6722a (art d2722a); before: c67e4e, 8a4e2a.
  - Fourth round:
    - Arms: his raised arm in the super's picture (`PANELS['ARM']`), laid round the arm; the side turned away repeats the side seen.
    - Mouth from the side: closed by default, his own from the victory portrait (`calm()`, `CALM`); the clash's bared teeth (`bare_teeth()`,
      `SIDE`) only on the head parts listed under `faces` in haohmaru.json (pain, snarl, teeth), as section expressions 1 and 2. From ahead
      he has one expression; the cheeks there are the clash's without a mouth (`CHEEK`, `shut()`).
    - From the side, past the nose, the far half of the head shows the victory portrait: section codes 6 (his left) and 7 (his right).
    - Coat flares wider, inside black; hems in long brush points; ponytail in two sheets.
    - Clothes loosened to the games' own and the 2019 model's measure (units, 2019 / before / now): upper garment front to back at the chest
      75 / 54 / 67, trouser leg at the shin 81 / 68 / 87; short drooping sleeves; coat open ahead, so that it parts over the legs.
    - Build: every part as broad as the original's, measured on its meshes at equal heights (`tools/models/native.py`; checked with
      `work/cel/slices.py`). His arms had been 20-30% thinner. `proportions()` widens arms, hands, feet and head; neck, shoulders and the
      upper garment's taper (broad above, narrow at the waist) are in the shapes themselves. The importer uses the same table (recipe "girth").
    - Still by code: hands, feet, sash, wraps, hem shapes.
- **Remastered models (2026-12-29; these replace the drawn Haohmaru as "Drawn").** `tools/models/remaster.py` makes a fighter from the
  original's own parts, one file for each game (their meshes and textures differ): `models/haohmaru_drawn_wr.hnm`, `haohmaru_drawn_ss.hnm`.
  The original textures are the guide; Kita's art only says which way to refine them. Built by `work/cel/rem.sh` from the ripped parts
  (`work/cel/haw`, `hao`) and a palette dump. Holds game textures: never committed or shipped, only the script.
    - Shapes: Loop subdivision solved to keep the original's size; edges stay at hems, folds, lids, sword and scabbard. Head, chest, arms,
      hands and feet move only along the normal, or the painted face slides (mouth bent, nose pinched). Layers under another stay under it.
    - Textures: x6, each palette ramp by itself (borders between ramps, then steps of tone inside each); colour 0 is a hole. Ramps give the
      palette areas exactly, so other outfits follow. The scabbard's reds (A2-A5) are a ramp of their own.
    - Every head part is an expression and every hand part a hand: section flag bits 8-15 = 1-63 head, 64+ left hand, 160+ right hand
      (`ModelPose::hand`). Flag 32: counts as the drawn kind though shaded like the painted ones. Bones 20-22: the three hair parts.
    - Shaded by evened-out normals (`broad`), so that shadows have one clean edge.
    - **One-sided, as the games' own (2026-12-30).** The games cull by polygon normal (packet flag 0x10): through a tear there is nothing of the
      cloth's far side to see, nor of the black funnel inside a trouser leg. Section flag 64 does the same (`g_rs_side`; the side turns round with
      a mirrored figure). `"both sides"` in characters.json lists the parts sent without the flag (hair; SS64's hips): look it up in a scene's
      `.parts` dump for every new fighter.
    - **Fingers.** SNK painted them in full on a mitten of 44 or 86 triangles. `fingers()` finds the thin dark lines and sinks them as grooves,
      round between two lines; none where the shape has a gap or a fold already. Hands alike but for what they hold are stored once.
      `work/cel/sheetg.py wr|ss` draws every hand part, original beside remastered, with what it holds. Known faults: from straight ahead the forelock crosses the face; heavy black
      patch inside the arm; small notch at the nostril and specks on the neck in profile.
    - **One body (2026-12-30).** `join()` finds skin near the neighbouring part, evens the normals across the seam and marks it by a shorter
      normal (1 down to 0.3): no outline there, and at elbow and wrist the skin fades to one common tone (`Model::skin`). Under 0.83 = marked.
    - Per fighter options in `haohmaru.json`: `slimmer` (forearms at 78-86%, the user found the original's bulky), `fuller` (SS64's left trouser
      top, against a scrap in the coat's tear), `scabbard` (cloth pressed in under it, SS64 only: in WR it opens a gap at the hip).
      Lining behind torn cloth is pushed in, not deleted (deleting it left holes).
    - **Bust** (`haohmaru_drawn_bust.hnm`): chest and torn top are two parts in one frame (`"worn"`), trousers join at the knee (`"bare legs"`).
      Hair is a palette area of its own, so the red hit tint reaches it.
    - A flash to white goes through the shading (`add3d` is added before the bands), as on the games' own fighters.
    - **Shiki (2026-12-30).** `shiki.json`; files `shiki_drawn_wr.hnm` (Slash), `_bust.hnm`, `_ss.hnm` (SS64, both styles); built by `work/cel/kr.sh`.
      Smooth silhouette and rounded corners on the games' own shapes. The 2019 model was looked at only: proportions are the games' own.
      Bones 20 and up are her loose parts. Same rules as for Haohmaru: joins without outlines (also bare thighs, knees, hips), native sizes.
    - **Nakoruru (2026-12-30).** `nakoruru.json`; `nakoruru_drawn_wr.hnm` and `_ss.hnm`, built by `work/cel/nr.sh`. Slash and Bust share every body
      part in both games, so one model per game does both and the head part says which it is.
      - **Second look** (HNM7: the file gives its own joint count). `--palette slash.pal,bust.pal`: the pictures and measured colours are kept once per look
        (`Model::looks`); `second look` in `characters.json` lists the Bust heads. The outfit tint is measured again when a Bust head turns up (video3d.cpp).
      - **Hair the game moves itself**: up to 10 pieces (`hidden`, `moved at`; bones 20-29 of 30); `chains` bends two pieces into each other where they meet.
      - **Skirt**: cloth by `with` (whole pieces of the hips that wear the trim colour), let out over the trousers by `clear`.
      - **Knees**: thigh and shin each end in a dome about the joint. They turn whole; blended, the knee fell in when she knelt.
      - **Fan of blades** (WR hands 70-78): `holds more`, drawn as the game's own polygons over the new hand. recoverPolygonBlock runs again once the
        keep-mask is there, or the first draw of such a block is lost.
      - Checked beside the original (`work/cel/nd.py`): 12 fights, both games, Slash, Bust and other colours, every hand (`sheetn.py`). 1080p, quality 5,
        cel: 3,400 frames in 57 s, also with two of her. Fingerprints unchanged; Haohmaru and Shiki fine (their files are still HNM6).
      - Later the same day: skirt with `yield` 0 and `follow` (it goes with the thighs when she crouches); face and bow with `clear face`, `crisp`.
      - **Hawk and wolf**: `remaster_beast.py` + `beasts.json`, built by `work/cel/bst.sh`; section flag 128 = a beast (own bones, its parents where a
        fighter's file has his grips). Thin parts are `flat`, small ones `solid`. SS64 leaves a wolf paw unlit: part kind 5. Hock joints still pinch a little.
    - **Rounded joints (2026-12-30).** Both games send every joint's place in whole units, each rounded by itself (1 unit = 3 dots at 1080p), and
      aim the arms anew from rounded places each picture (1 degree of twitch, the upper arm up to 4% too long): PS1-like jitter, in the original look too.
      `models3d_steady()` fits one rigid figure (bone offsets learned as it runs) through all joints, then evens root, elbow and wrist out within
      the size of the rounding, so nothing lags. Shake at rest 5-10 times less. `SAMS_NOSTEADY=1` turns it off; `work/cel/who.py` measures.
      Tunic points also jumped between two valid places when grazing a thigh: `result()` in cloth3d.cpp limits their speed to the body's own,
      unless that leaves them in a limb (`SAMS_NOEASE=1` off, `work/cel/pop.py` counts). `--shot-from N` starts `--shot-every` later.
    - **SS64's shadows** sample one corner texel of a black swatch: light neighbours leaked in as grey triangles. A triangle whose three UVs are one
      point now samples the texel's middle (video3d.cpp, both renderers).
    - **Input scripts**: buttons held together are joined by commas (`p1down,p1b1`), not `+`, which was silently ignored: no special move ran in tests
      before this. In WR the button comes one step after the last direction. `work/cel/mv.py`, `mv4.py` write scripts with every move of hers.
    - **Skirts in a fast crouch (2026-12-30).** Bust Shiki's seat showed through as she knelt (`kb1` frame 2820). Cause: the skirt lagged 5-6
      pictures behind her. Now its `stiff` is 1500 (was 420), and in `cloth3d.cpp` the threads of strict cloth take their length from the pose
      (0.4-1.5 of their own) and no strict point is drawn further from its place than 1.4 x its limit + 4.
    - **Other choices of colours, tone by tone (2026-12-30).** One factor for an area made SS64 Bust Rimururu's skin pink and her white shorts lavender:
      only the dark tones of those ramps change hue. Model files now end with "RAMP" and the 256 colours of each palette they were made with, and
      `palette_tint` puts a line through what every tone of an area has become. Files without it work as before. `remaster.py` writes it;
      `work/cel/rampall.py go` added it to the files that existed (it checks that the palette is the right one). Seen beside the original for
      alternate colours of Rimururu (SS64), Shiki and Nakoruru; not for Haohmaru, and not burning or shocked.
    - **Haohmaru's hair (2026-12-31).** The games go from one pose to another in one picture and jolt whoever is hit to and fro; his hair was thrown to its
      limits and bounced there. `cloth3d.cpp`: what is not strict cloth is taken along beyond 11 units a game picture, and is evened out over
      pictures like the strict kind. Shake while the game's pose stands still (`work/cel/gs.py`): 0.50 -> 0.13 (SS64), 0.07 WR, 0.11 WR Bust.
    - **Sogetsu (2026-12-31).** `tools/models/sogetsu.json` (written by `work/cel/ocfg.py`), built by `work/cel/so.sh`: `sogetsu_drawn_wr.hnm`, `_bust.hnm`,
      `_ss.hnm` (SS64's two styles share it). Move scripts owx, obx, osx, osy (`mvo.py`); ow2 has him as player 2 (`mvp2.py`).
      - His Bust has joints of his own (`joints` inside `parts`). `held`: how far from the grip's line a blade may curve.
      - The games draw the ball on his sash with Kazuki's parts (05441B, 054422; SS64 1315BE, 1315C5; given as ROM places in `hidden`), so two models hold
        them: `models3d_find` gives a part to whoever the player was last seen as.
      - What doesn't shine (`own_effects`, video.cpp; user's wish): his water, and Genjuro's flower cards. Each player's own effects have sprite palettes 1 / 3 and
        polygon palettes from 100 / 300 (190, 1D0, 3A0 and the like are the sparks of a hit); SS64 has a hit's flash there too, from tile 1C000.
    - **Genjuro and Kazuki again (2026-12-31).** Trouser legs of one piece as Ukyo's (`hakama` with `seat` 0: the seat stays under the coat), and their faces have
      their shades back. `pscel` smooths SNK's textures (squares of five texels, then a spline), where the cel look had left them in steps.
    - **Ukyo (2026-12-31).** `tools/models/ukyo.json` (written by `work/cel/ucfg.py`), built by `work/cel/uk.sh`: `ukyo_drawn_wr.hnm`, `_ss.hnm`; Slash and Bust
      share every part and differ in colours only. Move scripts uwx, ubx, usx, usy (`mv9.py`).
      - `tools/models/hakama.py`: each leg is one tube from the hip to the hem, the games' two pictures (thigh, shin) laid round it, stripes shifted to go on over
        the knee and out of the seat. The knee goes by a bone turned half as far (chunk `BETW` at the end of the .hnm, `Model::between`). The seat stays a part of
        its own with the legs turning in it as in the games: made one with the legs, the hip caved in when a leg went far back (user: "collapsed").
        `tuck` in remaster.py flattens SNK's rounded lobe between the legs (user: "bulbous"). `inside`: plain dark lining.
      - Face: `clear face` (made for the girls: even light) took away the shade at nose, cheek and jaw. `face form` [n, much] lights a face by its own forms,
        `soft` draws edges sharper. `chin above`: where the chin may be looked for (else no jaw line).
        `head hair`: loose locks count as head (no line at the crown); `ears`, `hair over`: skin showing between his locks; `sheathed`: blade inside its scabbard.
      - A sword bare in one hand and sheathed in the other (WR's win pose; the games draw it twice): the bare one counts (`model_part`, video3d.cpp).
      - His apple is not fire: left out of `glow_build()` by its place in the textures (WR bank E, 909,0; SS64 bank 6, 781,0).
    - **Thin outlines only (2026-12-31, user's wish).** Setting `cel_outlines` and its menu item are gone, and so is the brush effect on drawn models:
      a quarter of an arcade line to each side, one pixel at least (`ink_px`).
    - **Kazuki (2026-12-31).** `tools/models/kazuki.json` (written by `work/cel/zcfg.py`), built by `work/cel/ka.sh`: `kazuki_drawn_wr.hnm`, `_bust.hnm`, `_ss.hnm`.
      New settings: `hem`, `straight` (a rounded shape blended back towards SNK's flat one), `hand plate`, `hair points`/`spikes`, `whole`, `leg below`; cloth
      `pin` (cloth sewn to something still is held there and freer further off: a gap opened at the ankle) and `each` (each leg's net by itself: SS64's hems reach
      16 units past the middle, and what lay there went by the other leg's cloth: a stair-step hem). Move scripts zwx, zbx, zsx, zsy. Bust's swollen upper body
      (parts 53-60) is in the model as its second shape, but no recorded move shows it: the user thinks it is left from a cut move (SS4: his upper body bursts,
      the legs drop, he reappears elsewhere).
    - **Heads against chests (2026-12-31).** A head gets a line where it stands before (or behind) skin that isn't head, at a step in depth of .0015-.0035 or a
      turn of the surface. The G buffer's fourth value: + .6 / + .125 = head (`HEAD` in the ink shader), + .75 = skin going on. `remaster.py` marks the throat, up to
      a slanting line from under the chin to the ear, as not head; a head without a throat (`throat` 0) is all head. No line at the collarbones.
    - **Feet on the ground (2026-12-31).** SS64's toes lie level with the grass or just under it, so the step in depth found no line. Stage polygons (palette
      0x400 up) now write 1.25, effects 1.0: a fighter next to the stage always gets its line, unless the stage is over 3% nearer. Swings still get none.
    - **Kazuki's fireballs (2026-12-31).** Two triangles, palette 0x100: 256 colours in WR, which `glow_build()` had left out; 16 in SS64. Small warm
      polygons are fire (`g_fire`): red counts too, up to 2.5 times as bright, and hardly dimmed for burning all the time. Not Shiki's seal (too big) nor ice (blue).
    - **Genjuro (2026-12-31).** `tools/models/genjuro.json`; one file per game, Slash and Bust differ only in colours. The games change his hips with the pose
      (Warriors Rage parts 0/19, 43, 44; SS64 0/39, 38: the lowered coat hanging, or lying over a raised thigh), so a model can now have several shapes of the
      hips: `shapes` in characters.json, sections marked 49-63, ClothPoint `hits` bits 20-23, and only the cloth of the shape worn now is simulated
      (`worn` in cloth3d.cpp). The two halves of each loose coat panel are sewn together: their `moved at` places have to be the games' exact ones.
      Wide trousers: cloth axis `legs`, or the insides of the two legs are taken for each other's lining and the hem gets notches; `leg inside` keeps a bare leg
      in them out of the cloth. The tone-by-tone recolouring now also takes near-black ramps (threshold 0.0008).
    - **Rimururu (2026-12-30).** `rimururu.json`; `rimururu_drawn_wr.hnm` (Slash), `_bust.hnm`, `_ss.hnm` (SS64, both styles), built by
      `work/cel/ri.sh`. The front of the tunic and the ends of the head cloth are pieces the game moves; the crystal stays the game's.
      New settings in `remaster.py`: `fringe` (strands keep their outline and stay before the forehead), `calm jaw` (folds round the mouth
      smoothed, but not at the nose: that gave a black spot in the outlines), `no fuller` (shorts under a tunic rounded inwards only),
      `true pattern` (patterned hems move in and out only), `loose fingers` (hands 22/23 of WR Slash have fingers that aren't sewn on),
      `fine` (small signs drawn as sharply as eyes), `crisp whole`, `held`. Move scripts: `mv6.py` (rwx, rbx, rsx, rsy).
    - **Cloth, second version** (HNM6, `cloth.py` option `blend`, `yield`, `limit`, `inner`): nets several times as fine; bone weights spread over the
      net, so a hinged piece bends instead of folding. At load a model with strict cloth keeps its hip, thigh and shin vertices
      (`Model::cloth_skin`); `off_skin()` in `cloth3d.cpp` moves net points out of that skin as posed, not out of capsules. `yield`: a front panel
      gives way to a raised thigh and hangs between the legs, as SNK's; pushed ahead of the thigh it bunched up or tore into spikes.
      Slash's skirt tore into strips on dashes from lag, not from collision: tight limits at the hip. 0.8 to 1.0 ms a fighter.
      Work tools in work/cel: `kd.sh` (runs with a dump, env `SAMS_CLOTHDUMP=file`), `clip.py`, `kin.py`, `gvc.py`, `posed.py`.
    - **Another choice of colours** (`palette_tint`): areas are recoloured by factors, which can't make near-black white (Slash Shiki's skirt and
      boots, second palette). Where the area's colour is more than about 3 times as bright as its lightest at home, it goes by the game's
      ramp instead: slope and lift of a line fitted through the ramp's entries (`ModelPose::lift`).
  - Not done: other fighters, building from the ROM in one step.
- **Not done.** Open-hand poses, bare feet for Bust (he wears the 2019 sandals), other
  fighters, a converter in the launcher.
- **Taizan (2026-12-31).** Warriors Rage only; Slash and Bust share every part, so one model (`taizan.json`, part base 1AFD2E). His weapon is a spear but for
  certain moves, where the game draws the hand with a brush instead, its bristles in one of 31 bends. The shaft with its ferrule is the "sword", the
  spearhead the "scabbard" (carried only by the hands that have it), the bristles belong to the hand's look (`tips`, `pieces` in characters.json).
  New settings: `turned` (a shaft made round without moving what is painted on it), `sleeve` (a wide sleeve over a bare arm: cloth with a hem),
  `things` (a case at the belt keeps its edges), hakama `knee` and `edge` (the line between thigh and shin goes round a sign painted there).
  His super moves were checked on 2027-01-01 (see "Supers checked" under Asura).
- **Shading steps in other colours (2026-12-31).** The cel shader's steps are now made in the model's own colours, before it is recoloured (`base()` in
  `hd3d.cpp`): afterwards, a darker skin could fall into one step and lose its muscles (Bust Taizan).
- **Ukyo's seat (2026-12-31).** Hakama setting `drop`: from the hips the cloth falls straight on to the legs, behind and ahead, in place of a round seat with
  a dent under it.

### Kuroko, Gandara, Yuga, Deku and Dekuina (2027-01-01)

- Settings: `tools/models/{kuroko,gandara,yuga}.json`. The models hold SNK data: never commit or ship the .hnm files.
- **Kuroko** has a second body, `sams64:guide` (parts 24AF4E, step 7): the one with flags in the attract-mode
  tutorial. Smaller, with joints of its own; the flags are `held own` and `forged`.
- **Gandara** is sewn from corpses: `stitch` threads and `sculpt`ed seams follow the stitch lines SNK painted,
  the iron is `forged`, each fist has separate fingers.
- **Yuga**: one-piece hakama legs (bones 28/29 are then knees, so `slot()` sends a ninth hidden piece to 17), rest turns
  for the train's four pieces, `lining` pushes the coat lining in.
- Unlit fighter parts (packet flag 0010) are accepted for replacement (video3d.cpp).
- `forged()` had its normals inside out until today (the games wind triangles the other way); fixed.
- Checked: normals, throws and specials beside the originals, mirror matches (Gandara and Yuga have no second
  colour set), full speed at 1920x1080, fingerprints AEA96BFD898AFBC4 / 168F515C436099C3 unchanged.
- **Warriors Rage** has Gandara (the same mesh as SS64's) and Yuga in three forms, all fought by the computer only. To see one as
  player 1: poke 802FC863 with 0B, 1B or 1C (Yuga) or 0C (Gandara). Files: `yuga_wr.json` (first form), `yuga_spirit.json` (second and third).
  Left as the game draws them: the in-between shapes of the first transformation (parts 49-89) and arms that turn into blades. Parts 34/35 look like those but are
  plain forearms: without them in `bones`, the hand on one was put on the other wrist.
- **Half see-through fighters** (Yuga's second form): `ModelPose` counts blended triangles (`tris`, `seen_through`); when more than half are
  blended, `hd3d.cpp` draws the model twice, depth first and then colour at half strength, with a softer outline.
- `tame`: no point moves further than this share of its shortest edge (Yuga's horn tips swelled without it).
- **Deku and Dekuina** (SS64 only; `deku.json`, `dekuina.json`): weapons are `held own` + `forged`; the sewn rings on their upper arms are real
  `stitch` threads; `things: apart` keeps pieces not sewn on to a part (spikes, thigh bands, cuffs) sharp; `rigid` inks keep the elbow orbs on
  their part. `hakama` `own light`: legs under a front flap are not lit as one with it (`join()` gave them a dark patch in the flap's
  shape). Not remastered: weapons thrown or dropped (Deku 43, 44, 46; Dekuina 34, 42) and Dekuina's fan-like pieces 43-48.
- `arm form` (Dekuina's bare arm): rows of height, half depth, half width and middle that the girth is led to. Smoothed as it was, the blocky
  original became a ball at the shoulder, pinched below it, and a kite-shaped forearm. Only part of it near the shoulder on the body's side,
  where it meets the chest. Length, joints and hand are untouched.
- Checked for these: normals, specials, throws beside the originals, each puppet on the second side, full speed, fingerprints. Not seen:
  Yuga's first-to-second change in Warriors Rage, the puppets' supers.

## Finer 2D layers and glowing effects (2026-12-30): Enhanced graphics

- **Finer layers.** Effects and backdrops the board magnifies, turns or slides were first drawn at 512x448 and then enlarged, so their steps showed the
  arcade's pixels. `draw_fine()` in `video.cpp` draws the two 2D layers again at 2, 3 or 4 times (window above 448, 900, 1600 lines; "Smoothed edges":
  3 at most), sampling the same tiles at the finer places. Only for frames with something scaled, turned or between pixels (about half of
  them); all others and the 512x448 picture are as before. Every pixel of a sprite then has the same size. 4 to 8 ms on several threads
  (`SAMS_FINELOG=1` logs it, `SAMS_FINE=0..6` forces the factor). Not smoother: the sizes and places the game itself gives, once a frame.
- **Glowing effects** (setting `effect_glow`, on by default, Display page). `glow_build()` in `video.cpp` collects what glows at a quarter of the arcade's
  resolution: sprites of a fight's own palettes (below 0x800; writing, portraits and menus are above) at depths 0x40 to 0x7BF, and polygons that
  are neither lit (fighters) nor of the stage's palettes (0x400 up): the arcs of swings. By brightness; red without yellow doesn't
  count (blood, SS64's maple leaves). Spread twice: a tight glow, screened over the picture by the compositor, and a wide light that dies
  down over a few frames. `tinge()` in `hd3d.cpp` puts the light on the fighters, on the side where most of it is, on top of their own light;
  hard-edged with cel shading. White cloth takes on its colour. What burns all the time (Rimururu's crystal) tinges at about a third. About 1 ms. `SAMS_GLOW=x` changes the strength, `SAMS_GLOWLOG=N` lists sprites
  and polygons every N frames. Stages get the glow but no light. WR's fireworks and moon belong to the backdrop and don't glow.
  Polygons are gathered first, then the sprites from the back to the front: a solid sprite takes away the light of what it covers (2027-01-01; before,
  a spark behind Taizan's ink and the crater behind the black foot of Galford's SS64 lightning shone through).
- **Galford and Poppy** (`tools/models/galford.json`, `poppy` in `beasts.json`; three models: WR Slash, WR Bust, SS64 both styles). Hanzo has the same
  build, hand poses and sword on the back, but not the same meshes in the ROM: settings carry over, shapes don't. His sword hangs on his back as
  part of the chest mesh (`off` in characters.json: which pieces are left out there) and moves to the hand when drawn. The strap round his
  hips is a strict cloth, so it stays outside the thighs (the original's cuts into them). "one garment": trousers without a line at the hip joint. "leg tops": a leg
  that slopes in under a belt keeps that slope (rounded, it was a dome that pushed the strap out of place, worst in SS64).
- **Metal** (`"metal"` in a model's settings: inks; written as `METL` at the end of the .hnm): `sheen()` in `hd3d.cpp` gives those areas a hard
  streak where they mirror the light, a dark band beside it and a gleam at the far edge. Galford's greaves, ankle guards and hand plates;
  Hanzo's guards and visor. Not where the texture is nearly black: guards are lined with that, and a lining that gleamed looked like its inside
  had been turned out.
- **Hanzo** (`tools/models/hanzo.json`, three models: WR Slash, WR Bust, SS64 both styles). New settings in `remaster.py`:
  - `rims`: a guard in one mesh with the arm (his shoulder guards) is divided like cloth, so that the rim, where the shell folds back into its lining,
    stays an edge. Rounded, its gold edging rolled round to the inside.
  - `rigid`: these inks turn with their own part only (elbow guards bent into crescents, Bust's sleeves ballooned). `under`: the back of a strap let in under
    the clothes (Bust's sash by the scabbard).
  - `both sides`: triangles the ROM has twice, face to face, are kept once: their normals cancelled out and the cloth went dark. Flat pieces
    hung one on another (his scarf) overlap by 0.8, or a hairline showed between them.
  - Masked faces: without a nose to find, the face's light is laid from its frontmost point.
  - His smoke doesn't glow (`OWN_SMOKE` in `video.cpp`: tiles of his with hardly any colour); his fire does.
- **Asura** (`tools/models/asura.json`, WR only: Slash and Bust). New in `remaster.py`:
  - `tools/models/straps.py`, `hardware`: straps, buckles, chains, studs and harness that the games only paint are geometry. Each part's rounded
    surface is rolled out flat (angle round an axis, height) and everything is traced in those measures (`strap`, `buckle`, `plate`, `link`, `chain`,
    `rod`, `rivet`, `seam`; `mirror` / `like` for the other side). A strap wears SNK's own painting of it, laid straight; metal and seams take a patch of
    palette inks (`hardware inks`), all on a page of palette numbers (0x270E), so other colours follow. `erase`: the painted ones are painted over.
    `work/cel/unroll.py` draws a part rolled out with a ruler (needs `REMASTER_DUMP=folder` on a build). Traced in `work/cel/ahard.py`.
  - `clothe`: leather from his other side carried on over skin up to a line, and the front flattened. SNK's Slash is bare from just beside the front panel,
    which showed in the arrow move; now only the outer hip is cut out. This departs from the original on purpose.
  - `leather`, `silk`: areas with a sheen of their own (`LEAT`, `SILK` after `METL` in the .hnm; `cloths()` in `hd3d.cpp`). `even`: areas with hardly
    any steps of tone (stepped leather looked mottled).
  - `held own`: weapons that are part of a hand (sword growing, scythe, axe, lance, bow) stay with it; rounded across only, nothing slides along them.
    `one side`, `sleeve below`, `sleeve points`; `rigid` also by full bone name (his sleeve's shreds bent with the elbow); `keep` may be per game.
  - `let in`: a layer that came through the one over it (Bust's trousers through the apron). A strap may be wider and narrower along its length
    (`wide` a list) and of several ramps (`of` a list): the striped band of Bust's cape.
  - The leather's edge runs straight across the hip joint (constant z): a leg that swings then leaves no step in it.
  - **Supers in tests (WR)**: they need rage. Player 1's state is at 0x802116E0 in a fight, so `BURIKI_POKE=
    "2670-9000:80211708=00000001;2670-9000:802116EC=000001C0"` (`CEL_POKE` for shot.ps1) keeps rage on; `work/cel/mvas.py`, 41236+BC. Both supers checked.
    Two colours per style (A, B). Never seen: Bust's flight (421+D gives the power-up each time), and part 64, a horned beast's head (not remastered,
    so SNK's own would be drawn).
  - **Supers in tests (SS64)**: `3060-9000:8003DDF4=00010000;3060-9000:8003DDFC=00000001;3060-9000:8003DE04=00000167`. `work/cel/sup.sh 0|d FRAMES KEYS`
    runs either game with rage held on (0 original models, d new), scripts from `work/cel/mvsup.py`.
  - **Supers checked against the originals (2027-01-01):** Genjuro, Hanzo, Galford, Slash and Bust, in both games, and Taizan (WR): models all right.
    SS64 Bust Hanzo's is the throw 623+AB at close range.
- **Hanma** (2027-01-01; `tools/models/hanma.json`: WR Slash, WR Bust (the puppet), SS64 both styles). `work/cel/ycfg.py` writes the settings, `ya.sh` builds,
  `mvy.py` / `mvys.py` are the moves. Hand gear, guards and plates are metal. New:
  - `shapes` in characters.json also for arms and feet (they grow or open into guns in some moves), each on its own: bits 24-28 of a section's flags say
    whose shape it is, `ModelPose::shape`. Hands on cords and giant fists are hands of their own.
  - `split`: inks that are a limb though sewn to cloth (ankle wraps to the trouser hem). `floor`: SNK's shoulder balls have a hole underneath; they get a whole
    underside. `things` with `small`: not the body of the part itself. `rigid` must name every ink of a machine: one left out (the highlight on the
    red knob) bent with the elbow and was drawn out to a spike.
  - Rocket smoke doesn't glow (`OWN_SMOKE` for him too); a tile that is almost white is a flash and does, for Hanzo as well.
  - Checked against the originals: normals, specials, throws, supers (WR 41236+BC, 236+BC; SS64 236+AB), rage, second colours, speed (64 s). Never seen in
    play: the puppet's stretching grin, hands on cords and big feet (looked at outside the game only); SS64 Bust's super. Not remastered: the small cubes
    with his face (WR Slash 34/35, Bust 54/55) and two big parts of unknown use (WR Slash 36, Bust 57).
- **Animals**: `cards` in beasts.json are inks that are cloth tied round one (Poppy's bandana, in one mesh with her chest): kept flat, laid on the
  rounded body. SS64 draws Poppy unlit; the glow took her for an effect and lit her up. Now 256-colour polygons in a fighter's own colours (palette
  offset a multiple of 0x200) never glow, and `beast` models replace unlit parts too. Her fire trail in Rush Dog still glows.
