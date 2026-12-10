# Sixty-Four Samurai release notes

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
