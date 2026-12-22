# Sixty-Four Samurai release notes

## 0.1.0 beta 3

A launcher, one-click music and art downloads, RecompLauncher support, achievements, and Deku and Dekuina as
characters of their own.

> **No game is included.** You need your own MAME ROM sets: `sams64.zip` and / or `sams64_2.zip`, plus `hng64.zip`.

### Download

`SixtyFourSamurai-0.1.0-beta-3-Windows-x64.zip` (82 MB)
SHA-256: `82f0b9b78da980adfcdb6426163dd1fcd00d5e9d51142eaf3cd780bdca18d32a`

There is now one download for every way to play:

- **Install:** run `Setup.exe`. To update beta 1 or 2, choose the same folder: your settings, controls, saves and edited
  move lists are kept.
- **Without installing:** run `SixtyFourSamurai.exe` and choose **Set Up from Your ROMs**.
- **[RecompLauncher](https://recomplauncher.com/game/sixty-foursamurai):** it downloads, builds and starts the games.

### New

- **A launcher**, `SixtyFourSamurai.exe`: plays either game and sets them up from your ROMs.
- **Download Music and Art** in the launcher fetches the soundtracks of both games, and portraits for Deku and
  Dekuina, and unpacks them where the games look for them. Nothing is downloaded unless you press it, and files you already
  have are kept. The addresses are in `sams64.ini` and `sams64_2.ini`.
- **Music files loop properly.** Files with LOOPSTART and LOOPLENGTH tags repeat from the right place, and jingles play once. In
  Warriors Rage a file can replace the jingle after a match too (`81B9.mp3`).
- **RecompLauncher support:** setup from your ROMs, settings on the game's page, and save backups.
- **Achievements** for clearing each game with every character, defeating Gandara, a double perfect, and beating the final
  boss without losing a round. They are kept on your PC, and reported to RecompLauncher when it runs the game. RecompLauncher
  shows them once its lists for these games are published.
- **Samurai Shodown 64: Deku and Dekuina** can be picked as separate characters (hold Start on
  Haohmaru, then A for Deku or B for Dekuina), with their own move lists and move
  names. The pause menu's Moves page opens at the character you are playing.

### Antivirus warnings

The programs are not code-signed, and the games are compiled on your PC, so Windows or an antivirus may not know them
yet. To make that less likely, every program now carries its name, version and a
valid checksum. `SHA256SUMS.txt` lists every file. If your antivirus reports something, please open an issue with
its name and the exact message.

### Known issues

- The music files' loops were set by measurement and haven't all been checked by ear.
- MEGA, where the music is kept, limits free downloads per connection. If the limit is reached, try again in a few hours.
- The other known issues of beta 1 below still apply.

## 0.1.0 beta 2

A fix for beta 1.

### Download

`SixtyFourSamurai-0.1.0-beta-2-Setup.zip` (81 MB)
SHA-256: `0bdb0832d3a6f806fdd59e4732c484c2b01cb3125203a29c33951c5732fab390`

Every file inside is also listed in `SHA256SUMS.txt`. Install it over beta 1 (choose the same folder: your settings, controls, saves and edited move lists are kept), or into a new one.

### Fixed

- **Warriors Rage: Yuga's second form** was drawn only where she stood in front of the floor; the rest of her
  disappeared against the background. She is drawn whole again, in Enhanced and original graphics. The floor's
  rounded far edge and the join with the backdrop are unchanged.

## 0.1.0 beta 1 (first public beta)

The first public test of Sixty-Four Samurai, an unofficial PC version of SNK's Hyper Neo Geo 64 games
**Samurai Shodown 64** and **Samurai Shodown 64: Warriors Rage**. The arcade code is recompiled into native
Windows programs; it is not an emulator.

> **No game is included.** You need your own MAME ROM sets: `sams64.zip` and / or `sams64_2.zip`, plus
> `hng64.zip` (the system ROMs). Setup checks them and builds the games from them on your PC.

### Download

`SixtyFourSamurai-0.1.0-beta-1-Setup.zip` (81 MB)
SHA-256: `2449602ef2702ae91679e37229de072de61a790483a499e3bc10b722aad4203b`

Every file inside is also listed in `SHA256SUMS.txt`.

### What's in this release

- **Both games** from one Setup: each is built when its ROM set is found, with its own shortcut.
- **Widescreen** fights up to 21:9, with the health bars where the arcade put them or at the screen edges.
- **Enhanced graphics**: the 3D at high resolution on your graphics card, smoother sprites and backgrounds,
  screen filters. F9 switches to the original arcade picture.
- **Controllers**: Xbox controllers and other pads (PlayStation, Switch, arcade sticks), one per player, plus
  keyboard. Every control can be remapped.
- **Title-screen mode menu**: Arcade, Versus and Training, with no coins needed.
- **Practice tools**: freeze the timer, infinite or recovering health and rage gauge, frame data, hit spheres,
  hidden characters, the developers' debug menu and animation viewer.
- **Move lists** in the pause menu, in English or Japanese, editable.
- **Music**: the arcade board's own sound, or your own music files (original or arranged versions), with
  optional character themes in Arcade Mode. A jukebox plays every song, effect and voice.
- **The arcade's operator settings** (difficulty, blood, timer and more) in the pause menu.
- **60 FPS fights** for Warriors Rage (experimental, offline).
- **Online play with rollback** over the internet or a home network (experimental). Only controller input
  and timing data travel between the PCs; nothing received can run code or change files.
- **Screenshots** (F12, or F8 without the menu or messages), pause (F5) and frame advance (F6).

### Installing

1. Unzip the whole download.
2. Run `Setup.exe`, choose your ROM zip (and `hng64.zip` if Setup doesn't find it next to it) and a folder.
3. Press Install. Building takes a few minutes per game.

Setup needs no administrator rights and does not go online. Windows SmartScreen may warn because Setup is not
code-signed: choose **More info**, then **Run anyway**. See the [README](../README.md) for the controls, the
menu and online play.

### Known issues

- The pause menu's character portrait is not drawn yet.
- Warriors Rage's 60 FPS fights: some timers inside fights may run fast. Not available online.
- Online play has been tested on one PC and a home network only; please report how it goes over the internet.
- Some antivirus programs may be wary of the games because they are compiled on your PC and are new to them.
- Windows only.

### Reporting problems

Open an issue at https://github.com/RaddSpencer/Sixty-FourSamurai/issues with the game's `.log` file from the
install folder (`sams64.log` or `sams64_2.log`), what you did and what happened.

### Credits

Built on [ReBuriki](https://github.com/QuietClubGames/ReBuriki), with
[N64Recomp](https://github.com/N64Recomp/N64Recomp) and code ported from [MAME](https://www.mamedev.org/).
See LICENSE.md and the `licenses` folder.
