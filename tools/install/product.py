"""The names the installer and the installed games go by. The one place to change them.

Used by make_package.py (Setup.exe, README) and build_from_rom.py (the games' exe names and version details).
"""
PRODUCT = "Sixty-Four Samurai"             # the PC version's own name: Setup title, install folder, Apps entry
GAME = "Samurai Shodown 64"                # the arcade games it runs
VERSION = "0.1.0.2"                        # numbers only (Windows version details; the 4th is the beta)
VERSION_LABEL = "0.1.0 beta 2"             # as shown to players
PUBLISHER = "RaddSpencer"
REPO = "https://github.com/RaddSpencer/Sixty-FourSamurai"
DESCRIPTION = "%s (%s PC port)" % (PRODUCT, GAME)
COPYRIGHT = "%s code: see the licenses folder. %s is a trademark of its owners." % (PRODUCT, GAME)

# The games Setup can build: MAME set name -> (exe, shortcut / window name). Each is built when its ROM set is found.
GAMES = {
    "sams64": ("SamuraiShodown64.exe", "Samurai Shodown 64"),
    "sams64_2": ("SamuraiShodown64WR.exe", "Samurai Shodown 64 Warriors Rage"),
}
