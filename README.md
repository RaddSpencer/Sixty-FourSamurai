<p align="center"><img src="docs/images/logo.png" alt="Sixty-Four Samurai" width="420"></p>

<p align="center"><a href="https://recomplauncher.com/game/sixty-foursamurai"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a></p>

# Sixty-Four Samurai

**Samurai Shodown 64 and Samurai Shodown 64: Warriors Rage, running natively on Windows PCs.**

Sixty-Four Samurai is an unofficial PC version of SNK's two Hyper Neo Geo 64 Samurai Shodown games. It is
not an emulator. The arcade games' own program code is recompiled into a native Windows program, and that
program runs with a new runtime that does the arcade board's work: graphics, sound, controls and the I/O
board. On top of that it adds widescreen, sharper graphics, controller support, arranged music, practice
tools and online play with rollback.

<p align="center"><img src="docs/images/ss64_fight_wide.jpg" alt="Samurai Shodown 64 in widescreen with enhanced graphics" width="820"></p>

> [!IMPORTANT]
> **No game is included.** This repository and its downloads hold no game code, graphics, sound or other
> data from the games. You need your own copies of the MAME ROM sets. Setup builds the games from those ROMs
> on your own PC.

**Status: beta (0.1.0 beta 3).** Both games can be played from start to finish. Please report anything that
looks or plays differently from the arcade (see [Reporting a problem](#reporting-a-problem)).

## Contents

- [Features](#features)
- [What you need](#what-you-need)
- [Installing](#installing)
- [Playing](#playing)
- [The menu](#the-menu)
- [Graphics and display](#graphics-and-display)
- [Sound and music](#sound-and-music)
- [Controls](#controls)
- [Practice and training](#practice-and-training)
- [Playing online](#playing-online)
- [Your files](#your-files)
- [Troubleshooting](#troubleshooting)
- [Known gaps](#known-gaps)
- [For developers](#for-developers)
- [Credits and licences](#credits-and-licences)

## Features

| | |
| --- | --- |
| **Both games** | Samurai Shodown 64 (1997) and Samurai Shodown 64: Warriors Rage (1998). Each is its own program with its own shortcut. |
| **Native, not emulated** | The arcade code runs as a native 64-bit Windows program at the arcade's speed (60 Hz board, 30 game updates a second). |
| **Widescreen** | Fights fill a 16:9 screen, up to 21:9, showing more of the stage at the sides. Title, select, story and versus pictures are carried on into the sides too. |
| **Enhanced graphics** | The 3D drawn at your screen's resolution with Direct3D 11, smooth sprites and backgrounds, screen filters. F9 switches to the original arcade picture and back. |
| **Cel shading** | An optional cartoon look for the fighters: flat tones and thin ink outlines. |
| **Controllers** | Xbox controllers and other pads (PlayStation, Switch, arcade sticks through DirectInput), one per player, plus keyboard. Every control can be remapped. |
| **Arranged music** | Play your own music files in place of the board's songs, or arranged versions, with optional character themes in Arcade Mode. A jukebox plays every song, effect and voice. |
| **Modes** | A title-screen menu: Arcade, Versus (two players, straight to character select) and Training. No coins needed. |
| **Practice tools** | Freeze the timer, infinite or recovering health and rage gauge, frame data, hit spheres, a move list, and the developers' own debug menu and animation viewer. |
| **Online play** | Two players over the internet or a home network, with rollback netcode so the game stays smooth. |
| **Quality of life** | The arcade's operator settings (difficulty, blood, timer) in the pause menu, skip the board's start-up tests, screenshots, pause and frame advance. |

<p align="center">
<img src="docs/images/wr_select.jpg" alt="Warriors Rage character select" width="400"> <img src="docs/images/wr_fight.jpg" alt="A Warriors Rage fight" width="400">
</p>

## What you need

- **Windows 10 or 11, 64-bit**, and a graphics card with Direct3D 11 (any from the last ten years or so).
- **About 2 GB of free space** while Setup builds the games, about 600 MB once installed.
- **The ROM sets**, as MAME names them:

  | File | Game |
  | --- | --- |
  | `sams64.zip` | Samurai Shodown 64 |
  | `sams64_2.zip` | Samurai Shodown 64: Warriors Rage |
  | `hng64.zip` | The Hyper Neo Geo 64 system ROMs (BIOS). Both games need it. |

  One game's zip is enough to install that game. Keep the zips in one folder and Setup installs both games.
  Setup checks every file against the known good dumps (size and CRC) and says which are missing or
  different.
- **Optional:** an Xbox controller or another USB / Bluetooth game controller. The keyboard always works.

## Installing

Download the latest `SixtyFourSamurai-…-Windows-x64.zip` from the
[Releases](https://github.com/RaddSpencer/Sixty-FourSamurai/releases) page and unzip **all** of it. Then either:

- **Install it:** run **Setup.exe**, choose your `sams64.zip` or `sams64_2.zip` and a folder, and press **Install**. If
  `hng64.zip` is in the same folder as the ROM set, Setup fills it in; otherwise choose it too. Shortcuts go on the
  Start menu (and the desktop, if you ticked that).
- **Or play without installing:** run **SixtyFourSamurai.exe**, choose **Set Up from Your ROMs**, then press a game's
  button. Everything it makes stays in the `recompdata` folder next to it.
- **Or use [RecompLauncher](https://recomplauncher.com/game/sixty-foursamurai):** it downloads this, asks for your ROM
  sets, builds the games and starts them.

Either way your ROMs are unpacked and each game is recompiled and built on your PC with the compiler in the download. This
takes a few minutes per game. Each game is then started once, unseen, to check it runs.

No administrator rights are needed, and building doesn't use the internet. Setup writes only to the folder you choose,
your shortcuts and the Apps list entry used for uninstalling.

**Windows SmartScreen** may say "Windows protected your PC" because the programs are not code-signed. Choose
**More info**, then **Run anyway**. Every file in the download is listed in `SHA256SUMS.txt` so you can check
your copy against the release.

**Updating:** run the new version's Setup and install to the same folder. Your settings and saves are kept.

**Uninstalling:** Windows Settings → Apps → **Sixty-Four Samurai** → Uninstall, or run `Uninstall.exe` in the
install folder. It asks whether to keep your settings and saves.

## Playing

At the title screen, press **Start** to open the mode menu:

- **Arcade**: the usual one-player game against the computer.
- **Versus**: two players. The game goes straight to the character select screen with both players in.
- **Training**: one player practises against a dummy controlled by the other side.

Credits are handled for you: the coin buttons aren't needed and the credit count is hidden.

Default controls:

| | Controller | Keyboard, player 1 | Keyboard, player 2 |
| --- | --- | --- | --- |
| Stick | D-pad or left stick | Arrow keys | R F D G |
| Buttons A B C D | A B X Y | Z X C V | A S Q W |
| Start | Start | 1 | 2 |
| Menu | Back + Start together | Tab or Esc | |

The A B C D buttons are the arcade's four buttons. The Moves page of the menu shows each character's moves
and their inputs.

## The menu

Press **Back + Start** together on a controller (View + Menu on newer Xbox pads), or **Tab** / **Esc** on the
keyboard. The game pauses while the menu is open. Q / E or the shoulder buttons change page.

| Page | What's there |
| --- | --- |
| **Display** | Window, borderless or exclusive full screen, window size, monitor, picture shape (4:3, stretch, whole-number scale, widescreen), widescreen HUD placement, enhanced or original graphics, quality, cel shading, screen filter, frame pacing, frame-rate counter, graphics card |
| **Audio** | Volume, mute, soundtrack (System Audio, Original (CD), Arranged), music file volume, character themes in Arcade Mode |
| **Controls** | Control scheme (Standard or Custom), any key or button for each control (up to three per control), what each stick does, stick dead zone, restore defaults |
| **Game** | Language / region, the arcade's save memory, Versus re-pick, 60 FPS fights and a mirrored 2P side (Warriors Rage, experimental), practice options, the debug menu and animation viewer |
| **Rules** | The arcade's operator settings, where the game has them in the menu: difficulty, attack power, timer speed, continue, blood, move commands on screen, demo sound |
| **Moves** | The move list for either player's character, in English or Japanese |
| **Online** | Host or join an online game, input delay, this PC's address |
| **System** | Skip the start-up, the arcade's own operator menu, the jukebox, restart, quit |

Hot keys:

| Key | Does |
| --- | --- |
| Alt+Enter or F11 | Window / full screen |
| F9 | Enhanced / original graphics |
| F12 | Screenshot, as shown (saved in `screenshots\`) |
| F8 | Clean screenshot: no menu, messages or debug text |
| F5 | Pause with nothing drawn over the picture (F5 again to go on) |
| F6 | Frame advance: one arcade frame per press |
| F2 | The arcade's Test button (operator menu) |

The screenshot, pause and frame-advance keys can be changed in `controls.ini`.

## Graphics and display

- **Picture shape:** Arcade 4:3, stretch to fill, 4:3 at a whole-number scale, or **Widescreen**. In
  widescreen, fights and the pre-fight intros fill the screen up to 21:9 and show more of the stage. Full-screen
  pictures (title, select, the cards before a match, the intro) were drawn for 4:3; their texture is continued
  into the sides and sinks into the dark there. Screens without such a picture stay 4:3 in the middle.
- **Widescreen display:** keep the health bars where the arcade put them, or move them out to the screen
  edges.
- **Graphics:** *Enhanced* redraws the 3D on your graphics card at high resolution (Quality sets how high;
  Auto keeps 60 fps), with smoother sprites and backgrounds. *Original* draws the arcade's own 512×448 picture, shown at 4:3.
- **Cel shading** (needs Enhanced): draws the fighters in flat tones with thin ink outlines, each lit by a light of their own that turns with them.
  Stages, sword swings and sparks are left as they are.
- **Glowing effects** (needs Enhanced): sword swings, fire, lightning and other powers give off a soft glow and light the fighters near them.
- **Replacement models** (experimental, needs Enhanced): draws a model of your own in place of a fighter, in the
  outfit colours you picked. Only Haohmaru, Shiki and Nakoruru so far. No
  models are included: convert one you exported yourself with `tools/models/import_model.py`. The option appears when
  a model is in the `models` folder. *Drawn* are the games' own fighters remastered for cel shading, built by
  `tools/models/remaster.py` from the shapes and textures in your own ROMs; *Imported* is a converted one. *Moving clothes* lets their loose clothes and hair swing and fall by themselves.
- **Screen filter:** Sharp, Smooth, Scanlines, or Scanlines (boosted), which brightens the picture to make up for
  the darker lines.
- **Frame pacing:** *Arcade speed* runs at the board's own 59.43 Hz. *Display vsync* is smoother on 60 Hz
  screens but about 1% fast.
- **60 FPS fights:** Warriors Rage's fights can also run at 60 updates a second instead of 30 (Game page,
  experimental, offline only).
- **Mirrored 2P side:** in Warriors Rage a fighter facing left can be a true mirror image, as in 2D fighting games
  (Game page, "Mirror the 2P side", off by default, experimental, not online).

## The launcher, music and art downloads, achievements

`SixtyFourSamurai.exe` plays either game, sets them up from your ROMs and has a **Download Music and
Art** button for the soundtracks and the portraits of Deku and Dekuina. **Edit Download Locations** opens `sams64.ini`
and `sams64_2.ini`, where you can enter other addresses (a direct link to a `.zip`, or a mega.nz file link) and folders. Files you already have are kept, and nothing is ever
downloaded by itself.

The download also works with [RecompLauncher](https://recomplauncher.com): it builds the games, starts them
and shows their settings on its own pages. The [achievements](docs/ACHIEVEMENTS.md) are for clearing each game with
every character, defeating Gandara, a double perfect, and beating the final boss without losing a round.

## Sound and music

The arcade's sound board (its V53 CPU and L7A1045 sound chip) runs alongside the game, so music, effects and
voices are the arcade's own.

**Soundtrack** (Audio page):
- **System Audio**: the board's own music.
- **Original (CD)**: your music files play in place of the board's songs. Put them in a `music` folder next to
  the game, named by song number in two hex digits: `05.mp3`, `0A.flac`, … (MP3, WAV, FLAC, AAC / M4A or WMA).
- **Arranged**: the same, but a song that also has an arranged file (`05a.mp3`) plays that instead.

A file named after a sound's four-digit number plays in place of that sound: Warriors Rage's jingle after a match
is `81B9.mp3`. Online play keeps the board's.

Songs without a file play the board's own. `tracks.ini` (`tracks_sams64_2.ini` for Warriors Rage) names the
songs and can be edited. **Use character themes in Arcade Mode** plays the opponent's theme in one-player
fights, as Versus does.

**Jukebox** (System page): restarts into a player for every song, effect and voice, played by the board.

## Controls

- **Xbox (XInput) controllers** and **other controllers** (PlayStation, Switch Pro, arcade sticks, other USB
  or Bluetooth pads, through DirectInput) both work. The first controller is player 1, the second player 2.
  Pads can be plugged in while the game runs.
- **Standard scheme:** the D-pad and left stick are the arcade stick; A B X Y are the arcade's A B C D (the
  Neo Geo layout). **Custom** is your own layout: change anything on the Controls page and the scheme becomes
  Custom.
- **Changing a control:** choose it on the Controls page, then press a key or a button. Up to three keys or
  buttons per control. The same button can be on several controls.
- Everything is kept in `controls.ini`, which can also be edited by hand (the comments at its top explain it).

## Practice and training

**Training** is on the title-screen mode menu. The **Game** page has practice options that work in any
offline fight. None of them are saved when you quit.

- **Freeze the timer**: the fight clock and select-screen timer stand still.
- **1P / 2P health**: Normal, Infinite, or Recover (never knocked out, refills a second after the last hit).
- **1P / 2P rage gauge**: Normal, Infinite or Recover.
- **Frame data**: each player's last move at the sides of the screen: startup, active, recovery, advantage,
  stun, hit stop and damage.
- **Hit spheres** and other readouts from the developers' debug switches.
- **Player 1 / 2 plays as**: characters the select screen doesn't offer (the bosses).
- **Deku and Dekuina** (Samurai Shodown 64) can also be picked on the character select, in any mode: highlight
  Haohmaru, hold Start and press A for Deku or B for Dekuina. **Yuga and Gandara** are on Shiki (Start + A / Start + B),
  and **Kuroko** on Hanzo (Start + A or B); the arcade's own code for Kuroko still works too.
- **Animation viewer** and **debug menu**: the developers' own tools, left in the games.
- **Moves** page: every character's moves with their inputs, from `movelist.ini` /
  `movelist_sams64_2.ini`, which you can edit.

## Playing online

> [!NOTE]
> Online play is new in this beta. It works well on a home network; please report how it goes over the
> internet.

Two players, each on their own PC with the same version of Sixty-Four Samurai built from the same ROMs, play
one game together. It uses **rollback**: each PC runs ahead with a guess of the other player's input and
corrects quietly when the real input arrives, so ordinary connections feel smooth.

1. **The host:** menu → **Online** → **Host a game**. The game restarts and waits for the other player. The
   host's game settings are used for the session (they don't change the joining player's own settings).
2. **The other player:** menu → **Online** → **Address to join**, type the host's address, then **Join a
   game**.
3. Both games restart from power-on together and play in step. **Leave the online game** ends it for both.

- On a **home network**, use the host PC's local address (shown on the Online page, for example 192.168.1.20).
- Over the **internet**, use the host's public address, and the host's router must forward **UDP port 7600**
  to the host's PC. A virtual-LAN program (Tailscale, ZeroTier and the like) avoids the port forward.
- **Input delay** (host's choice) adds a frame or two of delay for fewer corrections on a distant connection.
- The two games check each other regularly. If they ever go out of step, both players are told and the games
  restart into ordinary play.

**Security:** only controller input, frame numbers, acknowledgements, timing hints and checksums travel
between the two PCs, in small fixed-size packets that are checked strictly; anything unexpected is dropped.
Nothing received from the other player can run code, read or write files, or change anything outside that
session of the game.

## Your files

Everything is in the install folder:

| File | What it is |
| --- | --- |
| `SamuraiShodown64.exe`, `SamuraiShodown64WR.exe` | The games |
| `settings.ini` | Your settings |
| `controls.ini` | Keys, controller buttons and schemes |
| `nvram.bin`, `nvram_sams64_2.bin` | Each game's arcade save memory: operator settings and records |
| `movelist.ini`, `movelist_sams64_2.ini` | The move lists shown in the menu |
| `tracks.ini`, `tracks_sams64_2.ini` | Song names, and which music file plays for each song |
| `sams64.ini`, `sams64_2.ini` | Where the launcher downloads music and art from and to |
| `achievements.ini`, `achievements_sams64_2.ini` | Achievements earned, and when |
| `music\` | Your music files, if you add any |
| `screenshots\` | F12 / F8 screenshots |
| `sams64.log`, `sams64_2.log` | What happened in the last run (`.old.log`: the run before) |
| `roms\` | Your ROM files, unpacked. The games read them from here. |

## Troubleshooting

- **Setup says ROM files are missing or different:** your zip is a different revision or a bad dump. Use the
  MAME sets named above, from a current MAME ROM set.
- **The game doesn't start, or the picture is black:** update your graphics driver. On a PC with two graphics
  cards, choose the other card on the Display page. The `.log` file says what went wrong.
- **The game stutters or runs slightly fast:** try the other Frame pacing choice on the Display page (Arcade
  speed is exact; Display vsync is smoother on 60 Hz screens), or set Quality to Auto.
- **A controller isn't seen:** plug it in before or while the game runs, then check the Controls page. Close
  other programs that take the controller over (Steam Input, DS4Windows), or let them pose as an Xbox pad.
- **An antivirus program blocks a game:** the games are compiled on your PC, so they are new to every
  antivirus. Allow them; the full source they were built from is in this repository.
- **Online, the other player can't connect:** check the address, that the host's router forwards UDP port
  7600, and that Windows Firewall lets the game through (Windows may ask the first time you host).

## Reporting a problem

Open an [issue](https://github.com/RaddSpencer/Sixty-FourSamurai/issues). Say which game, what you did and
what happened, and attach the game's `.log` file from the install folder (both players' for online
problems). A screenshot (F12) helps for picture problems. If you can, say whether the same thing happens in
MAME: some glitches are the arcade game's own.

## Known gaps

- The pause menu's character portrait is not drawn yet.
- Warriors Rage's 60 FPS fights are experimental: some timers inside fights may run fast. Not available online.
- Online play has been tested on one PC and a home network so far.
- Windows only.

## For developers

Sixty-Four Samurai is a static recompilation. The games' MIPS (VR4300) code is translated to C by
[N64Recomp](https://github.com/N64Recomp/N64Recomp) and compiled together with a hand-written C++ runtime in
`recomp/runtime/` that stands in for the Hyper Neo Geo 64: the memory map and interrupts, the 2D and 3D
video (Direct3D 11), the V53 sound CPU and L7A1045 sound chip, the TLCS-870 I/O microcontroller, the front
end (menus, settings, input) and the netplay.

| Path | What it is |
| --- | --- |
| `recomp/runtime/` | The runtime; `games/sams64.cpp` and `games/sams64_2.cpp` hold what is particular to each game |
| `recomp/sams64.toml`, `recomp/sams64_2.toml` | N64Recomp configuration for each game |
| `tools/` | ROM unpacking, symbol and function tables, the build script |
| `tools/install/` | Setup, the from-ROM build it runs, and the release packager |
| `NOTES.md` | The project diary: findings, how things were checked, open questions |

**Building** (developer machine): put llvm-mingw and a built N64Recomp in `third_party/` (see `NOTES.md`),
put the ROM zips (sams64.zip, sams64_2.zip, hng64.zip) in one folder, then (-Roms names that folder;
the default is C:\dev\hng64):

```powershell
powershell -ExecutionPolicy Bypass -File tools\recomp_sams.ps1 -Game sams64 -Roms C:\path\to\roms
```

```powershell
powershell -ExecutionPolicy Bypass -File tools\recomp_sams.ps1 -Game sams64_2 -Roms C:\path\to\roms
```

**The release package:** `python tools\install\make_package.py` writes `dist\SixtyFourSamurai-<version>-Windows-x64.zip`.

Nothing made from the ROMs is ever committed or shipped: ROM dumps and generated code stay in ignored
folders (`work/`, `recomp/generated_*`), and players build the games from their own ROMs.

## Credits and licences

- **[ReBuriki](https://github.com/QuietClubGames/ReBuriki)**, a PC recompilation of another Hyper Neo Geo 64
  game. Its runtime, front end, installer and tools are this project's starting point.
- **[N64Recomp](https://github.com/N64Recomp/N64Recomp)** by Wiseguy: the MIPS-to-C translator.
- **[MAME](https://www.mamedev.org/)**: the Hyper Neo Geo 64 driver and the V53, L7A1045 and TLCS-870 cores,
  which parts of the runtime are ported from (each file's header names its authors).
- **ReLayer**: the front end and Setup that ReBuriki adapted.
- **[llvm-mingw](https://github.com/mstorsjo/llvm-mingw)** and **Python**, which Setup carries to build the
  games.

This project's own code is under the MIT License. The parts ported from MAME keep MAME's licences
(LGPL-2.1-or-later or BSD-3-Clause). See [LICENSE.md](LICENSE.md) and the `licenses` folder.

Samurai Shodown, Samurai Shodown 64, Hyper Neo Geo 64 and SNK are trademarks of their owners. This is an
unofficial fan project, not connected with or endorsed by SNK.
