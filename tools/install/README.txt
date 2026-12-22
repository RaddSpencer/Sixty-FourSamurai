{product} {version}
{display}
{repo}

This is a beta of {product}, an unofficial PC version of the Hyper Neo Geo 64 arcade games
Samurai Shodown 64 and Samurai Shodown 64 Warriors Rage. It is made by recompiling the arcade code to run natively on
Windows, with widescreen, enhanced graphics, controller support, an arranged-soundtrack option and online play.

This download contains NO game data. You need your own copies of the arcade ROM sets.


WHAT YOU NEED
-------------
- Windows 10 or 11, 64-bit, and a graphics card with Direct3D 11.
- About 2 GB of free space while the games are built (about 600 MB once installed).
- The ROM sets, as MAME names them:
    sams64.zip      Samurai Shodown 64
    sams64_2.zip    Samurai Shodown 64 Warriors Rage
    hng64.zip       the Hyper Neo Geo 64 system files (BIOS), needed by both
  One game's zip is enough; put the others in the same folder and both games are built.
  Every file in them is checked against the known good dumps, and you are told which are missing or different.


TWO WAYS TO PLAY
----------------
Unzip this whole folder first, anywhere of your own (not Program Files). Both ways need the "files" folder.

A. INSTALL: run Setup.exe. Choose your sams64.zip or sams64_2.zip and a folder to install to, then press Install.
   Shortcuts go on the Start menu (and the desktop if you ask). To update, install into the same folder: your settings
   and saves are kept. To uninstall: Windows Settings > Apps > {product} > Uninstall, or run Uninstall.exe in the
   install folder. It asks whether to keep your settings and saves.

B. WITHOUT INSTALLING: run SixtyFourSamurai.exe, choose Set Up from Your ROMs and pick your ROM sets, then press a game's
   button. Everything it makes goes into the recompdata folder next to it: the games, settings, saves and logs. Delete
   the folder to remove it all.

Either way the games are built from your ROMs on your own PC, which takes a few minutes per game, and each is started
once, unseen, to check that it runs. No administrator rights are needed, and building never uses the internet.

This download also works with RecompLauncher (https://recomplauncher.com), which sets the games up and starts them
from its own pages. It uses way B by itself.


DOWNLOADING MUSIC AND ART
-------------------------
The games can play music files in place of the arcade's songs, and show portraits for Deku and Dekuina. None of these
files come with this download. "Download Music and Art" in SixtyFourSamurai.exe fetches them from mega.nz (about 260 MB
for both games) and unpacks them into the games' folders. Files that are already there are kept. It never downloads
anything by itself. "Edit Download Locations" opens each game's ini file (sams64.ini, sams64_2.ini), for other
addresses (a direct link to a .zip, or a mega.nz file link) or other folders.


ABOUT ANTIVIRUS WARNINGS
------------------------
The programs here and the games are not code-signed (signing costs money every year), and each game is compiled on your
own PC, so it is new to every antivirus. Windows SmartScreen may say "Windows protected your PC": choose
"More info", then "Run anyway". Every file of this download is listed in SHA256SUMS.txt; compare them with the
release page if you want to be sure your copy is the one that was published. The full source is in files\source
and at the address above.


PLAYING
-------
At the title screen, Start opens a menu: ARCADE, VERSUS (two players) or TRAINING. No coins are needed.

                     Controller (Xbox style)     Keyboard, player 1     Keyboard, player 2
  Stick              D-pad or left stick         Arrow keys             R F D G
  A B C D buttons    A B X Y                     Z X C V                A S Q W
  Start              Start                       1                      2
  Menu               Back + Start together       Tab or Esc

Controllers other than Xbox ones work too (DirectInput). Each player uses their own controller.
Everything can be changed on the menu's Controls page.

Keys:
  Alt+Enter or F11   window / full screen
  F12                screenshot (in the "screenshots" folder)
  F8                 screenshot without the menu or messages
  F5                 pause (F6 steps one frame)
  F2                 the arcade's own operator (Test) menu

The menu (Tab, Esc or Back + Start) pauses the game. Its pages cover the display (window, full screen,
widescreen, enhanced or original graphics), audio (original or arranged soundtrack), controls, the game's own
settings, online play and the system (start-up skip, jukebox, reset).


ONLINE PLAY
-----------
Two players, each with their own copy of the same game, can play over the internet or a local network.
It uses rollback, so the game stays smooth on an ordinary connection.

- One player hosts: menu > Online > Host a game. The other types the host's address under "Address to join"
  and chooses Join a game. Both games restart and play with the host's game settings for that session only.
- On a local network, use the host PC's local address (for example 192.168.1.20).
- Over the internet, use the host's public address, and the host's router must forward UDP port 7600 to the
  host's PC. A virtual-LAN program (such as Tailscale or ZeroTier) avoids that.
- Both players need the same version of {product}, built from the same ROMs.

Only controller input and timing information travel between the two PCs. Nothing received from the other
player can run code, change files or change anything outside the game being played.


FILES IN THE GAMES' FOLDER
--------------------------
  SamuraiShodown64.exe, SamuraiShodown64WR.exe    the games
  settings.ini        your settings (both games)
  controls.ini        keys, controller buttons; the comments at its top explain it
  nvram*.bin          each game's saved arcade settings and records
  movelist*.ini       the move lists shown in the menu (can be edited)
  tracks*.ini         which arranged music file plays for each tune
  sams64.log, sams64_2.log    what happened during the last run: include it when reporting a problem
  roms\               your ROM files, unpacked (the games read them from here)


KNOWN GAPS IN THIS BETA
-----------------------
- The menu's character portrait is not shown yet.
- Some operator settings (difficulty, free play) are only in the arcade's own operator menu (F2 or System page).
- Online play has been tested on one PC and a local network; please report how it goes over the internet.


REPORTING A PROBLEM
-------------------
Open an issue at {repo}
Say which game, what you did and what happened, and attach the game's .log file from the games' folder
(and the other player's, for online problems).


CREDITS AND LICENCES
--------------------
{product} is built on ReBuriki (https://github.com/QuietClubGames/ReBuriki), whose runtime, front end, installer
and tools are this project's starting point. It also uses N64Recomp (Wiseguy), code ported from MAME (see the
licences folder for the files and authors), ReLayer's front end and installer, llvm-mingw and Python.

The licences are in the "licenses" folder. Samurai Shodown, Samurai Shodown 64 and Hyper Neo Geo 64 are
trademarks of their owners. This is an unofficial fan project, not connected with or endorsed by them.
