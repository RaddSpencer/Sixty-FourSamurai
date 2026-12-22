#!/usr/bin/env python3
"""
Make the Setup download (developer machine only):

    python tools/install/make_package.py     -> dist/<name>/ and dist/<name>.zip  (name from product.py)
    python tools/install/make_package.py --launcher recomp      only builds the launcher, into that folder (tests)

It makes one download, <name>-Windows-x64.zip, for both ways to play: Setup.exe installs the games; SixtyFourSamurai.exe
builds them into its own folder and plays them, with nothing to install. RecompLauncher uses that second way, from
recomplauncher.json at the top. One zip, because RecompLauncher takes one file per system from a release.

The package holds Setup.exe, a trimmed Python, a trimmed 64-bit clang++, the N64Recomp translator and this
project's source (tracked files only, and only what the Samurai Shodown 64 builds need). It holds NO ROM data and
nothing made from the ROMs: Setup builds the games from the player's own sams64.zip / sams64_2.zip and hng64.zip.
Needs the developer toolchain on PATH (x86_64-w64-mingw32-clang++, llvm-mingw), N64Recomp built in
third_party/N64Recomp/build, and Pillow (icon and logo).

64samurai.png in the repo root, the title logo (a PNG with an alpha channel), becomes the picture on the right of
the Setup window (files/title_art.png, resized only, its alpha kept as it is) and the icon of Setup.exe and the
games.

Against false virus alarms (the package is not code-signed): every exe gets a version resource, a manifest that
asks for no administrator rights, and an icon; nothing is packed or compressed inside the zip's own deflate; Setup
writes only into the folder the player chooses, the per-user Apps list and shortcuts; the uninstaller runs from a
copy in the temp folder instead of deleting itself with a script; Python's own signed exe and DLLs are shipped
untouched; every exe made here has its checksum field filled in; and SHA256SUMS.txt lists every file so a download can be checked.

Adapted from ReBuriki's tools/install/make_package.py (https://github.com/QuietClubGames/ReBuriki, MIT License),
itself from ReLayer's (Copyright (c) 2026 The ReLayer project, MIT License). The names (product, exes, version,
publisher) are in product.py.
"""
import hashlib
import os
import shutil
import struct
import subprocess
import sys
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
import product  # noqa: E402
from build_from_rom import set_checksum  # noqa: E402

DIST = os.path.join(ROOT, "dist")
NAME = product.PRODUCT.replace(" ", "").replace("-", "") + "-" + product.VERSION_LABEL.replace(" ", "-") + "-Windows-x64"
# (RecompLauncher picks a release's file by the system in its name)
LAUNCHER = product.PRODUCT.replace(" ", "").replace("-", "") + ".exe"
OUT = os.path.join(DIST, NAME)
FILES = os.path.join(OUT, "files")
N64RECOMP = os.path.join(ROOT, "third_party", "N64Recomp")
LOGO = os.path.join(ROOT, "64samurai.png")

# what the build needs from this repo (tracked or new files, never ignored ones)
SOURCE_PREFIXES = ("recomp/sams64.toml", "recomp/sams64_2.toml", "recomp/runtime/", "tools/data/",
                   "tools/games.py", "tools/sections.py", "tools/build_image_sams.py", "tools/make_symbols.py",
                   "tools/find_kernel_funcs.py", "tools/make_func_table.py", "tools/make_recomp_header.py",
                   "tools/make_kernel_decls.py", "tools/fix_generated.py",
                   "tools/install/build_from_rom.py", "tools/install/product.py", "LICENSE.md", "licenses/",
                   "recomp/thirdparty/")
# files of the project this one grew from that the Samurai Shodown builds don't use
NOT_OURS = ("recomp/runtime/games/buriki.cpp", "tools/data/functions_game.txt")
NEVER_PACKAGE = (".bin", ".zip", ".bmp", ".wav", ".log", ".exe", ".o")   # dumps, saves, ROM sets, builds
PY_LIB_SKIP = {"test", "idlelib", "tkinter", "turtledemo", "ensurepip", "site-packages", "__pycache__", "lib2to3",
               "pydoc_data", "venv", "unittest", "sqlite3", "curses", "msilib", "distutils"}
PY_DLL_SKIP = ("_tkinter", "tcl", "tk", "_test", "_ctypes_test", "xxlimited", "sqlite3", "_sqlite3", "libcrypto",
               "libssl", "_ssl", "_hashlib")
INCLUDE_SKIP = {"ddk", "GL", "KHR", "gdiplus", "mach-o", "wrl"}


def say(*a):
    print(*a, flush=True)


def toolchain_root():
    clang = shutil.which("x86_64-w64-mingw32-clang++")
    if not clang:
        sys.exit("x86_64-w64-mingw32-clang++ is not on PATH")
    return os.path.dirname(os.path.dirname(os.path.realpath(clang)))


def copy(src, dst):
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    shutil.copy2(src, dst)


def copy_tree(src, dst, skip_dirs=(), skip_file=lambda n: False):
    for d, dirs, files in os.walk(src):
        dirs[:] = [x for x in dirs if x not in skip_dirs]
        for f in files:
            if not skip_file(f):
                copy(os.path.join(d, f), os.path.join(dst, os.path.relpath(os.path.join(d, f), src)))


def resize_rgba(im, size):
    """Resize keeping the alpha channel as it is: in premultiplied form, so no dark or light fringes appear where
    the logo fades out."""
    from PIL import Image
    return im.convert("RGBa").resize(size, Image.LANCZOS).convert("RGBA")


ICON_SIZES = [(16, 16), (24, 24), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)]


def make_icon():
    """The icon for Setup.exe and the games: the title logo on a black rounded tile, with a thin light outline so
    the logo's dark parts still show against the black."""
    from PIL import Image, ImageDraw, ImageFilter
    if not os.path.isfile(LOGO):
        sys.exit("64samurai.png (the title logo) is missing from the repo root")
    big = 1024
    logo = Image.open(LOGO).convert("RGBA")
    box = logo.getchannel("A").getbbox()             # the tile uses the logo itself, not its empty margins
    if box:
        logo = logo.crop(box)
    k = min(big * 0.94 / logo.width, big * 0.94 / logo.height)
    logo = resize_rgba(logo, (round(logo.width * k), round(logo.height * k)))
    tile = Image.new("RGBA", (big, big), (0, 0, 0, 0))
    ImageDraw.Draw(tile).rounded_rectangle((0, 0, big - 1, big - 1), radius=176, fill=(0, 0, 0, 255))
    pos = ((big - logo.width) // 2, (big - logo.height) // 2)
    grown = logo.getchannel("A").filter(ImageFilter.MaxFilter(11)).filter(ImageFilter.GaussianBlur(2))
    outline = Image.new("RGBA", logo.size, (0xD8, 0xDA, 0xE2, 255))
    outline.putalpha(grown)
    tile.alpha_composite(outline, pos)
    tile.alpha_composite(logo, pos)
    ico = os.path.join(HERE, "game.ico")
    resize_rgba(tile, (256, 256)).save(ico, sizes=ICON_SIZES)
    say("icon: 64samurai.png")
    return ico


def package_art():
    """The Setup window's logo: the whole picture, alpha as it is, no wider than Setup ever shows it."""
    from PIL import Image
    im = Image.open(LOGO)
    if im.mode != "RGBA":
        sys.exit("64samurai.png should be RGBA (it is %s)" % im.mode)
    if im.width > 800:
        im = resize_rgba(im, (800, round(im.height * 800 / im.width)))
    im.save(os.path.join(FILES, "title_art.png"), optimize=True)
    say(f"title logo: {im.width}x{im.height} {im.mode}")


SETUP_RC = """1 ICON "%(ico)s"
1 24 "%(manifest)s"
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
      VALUE "FileDescription", "%(what)s"
      VALUE "FileVersion", "%(v)s"
      VALUE "InternalName", "%(stem)s"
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

MANIFEST = """<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0">
  <assemblyIdentity type="win32" name="%(publisher)s.%(ident)s.%(stem)s" version="%(n4)s"/>
  <description>%(what)s</description>
  <dependency>
    <dependentAssembly>
      <assemblyIdentity type="win32" name="Microsoft.Windows.Common-Controls" version="6.0.0.0"
                        processorArchitecture="*" publicKeyToken="6595b64144ccf1df" language="*"/>
    </dependentAssembly>
  </dependency>
  <trustInfo xmlns="urn:schemas-microsoft-com:asm.v3">
    <security><requestedPrivileges><requestedExecutionLevel level="asInvoker" uiAccess="false"/></requestedPrivileges></security>
  </trustInfo>
  <application xmlns="urn:schemas-microsoft-com:asm.v3">
    <windowsSettings>
      <dpiAware xmlns="http://schemas.microsoft.com/SMI/2005/WindowsSettings">true</dpiAware>
    </windowsSettings>
  </application>
  <compatibility xmlns="urn:schemas-microsoft-com:compatibility.v1">
    <application><supportedOS Id="{8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a}"/></application>
  </compatibility>
</assembly>
"""


def write_product_h(tmp):
    os.makedirs(tmp, exist_ok=True)
    ident = product.PRODUCT.replace(" ", "").replace("-", "")
    (e1, n1), (e2, n2) = product.GAMES["sams64"], product.GAMES["sams64_2"]
    with open(os.path.join(tmp, "product.h"), "w", encoding="utf-8") as f:
        f.write("/* written by make_package.py from product.py */\n")
        for key, val in (("P_PRODUCT", product.PRODUCT), ("P_GAME", product.GAME), ("P_EXE1", e1), ("P_NAME1", n1),
                         ("P_EXE2", e2), ("P_NAME2", n2), ("P_PUBLISHER", product.PUBLISHER),
                         ("P_DISPLAY", product.DESCRIPTION), ("P_VERSION", product.VERSION_LABEL),
                         ("P_LAUNCHER", LAUNCHER), ("P_CLASS", ident + "Setup")):
            f.write('#define %s L"%s"\n' % (key, val))


def exe_resource(tc, tmp, ico, what, exe):
    """Icon, manifest and version details (publisher, product, version, as Windows shows them under Properties >
    Details; an exe without them looks like throwaway malware to antivirus heuristics)."""
    v = product.VERSION
    n = (v.split(".") + ["0", "0", "0"])[:4]
    ident = product.PRODUCT.replace(" ", "").replace("-", "")
    stem = os.path.splitext(exe)[0]
    man = os.path.join(tmp, stem + ".manifest")
    names = {"ico": ico.replace("\\", "/"), "manifest": man.replace("\\", "/"),
             "n": ",".join(n), "n4": ".".join(n), "v": product.VERSION_LABEL, "publisher": product.PUBLISHER,
             "product": product.PRODUCT, "copyright": product.COPYRIGHT, "ident": ident, "what": what,
             "exe": exe, "stem": stem}
    with open(man, "w", encoding="utf-8") as f:
        f.write(MANIFEST % names)
    with open(os.path.join(tmp, stem + ".rc"), "w", encoding="utf-8") as f:
        f.write(SETUP_RC % names)
    res = os.path.join(tmp, stem + "_res.o")
    subprocess.check_call([os.path.join(tc, "bin", "llvm-windres.exe"), "--no-preprocess", "--target=pe-x86-64",
                           os.path.join(tmp, stem + ".rc"), "-O", "coff", "-o", res])
    return res


def build_setup_exe(tc, ico, out):
    tmp = os.path.join(DIST, "obj")
    write_product_h(tmp)
    subprocess.check_call([os.path.join(tc, "bin", "x86_64-w64-mingw32-clang.exe"), "-O2", "-municode", "-mwindows",
                           "-Wall", "-I", tmp, os.path.join(HERE, "setup_win32.c"),
                           exe_resource(tc, tmp, ico, product.PRODUCT + " Setup", "Setup.exe"),
                           "-o", os.path.join(out, "Setup.exe"), "-lcomctl32", "-lcomdlg32", "-lshell32", "-lole32",
                           "-luuid", "-lgdi32", "-luser32", "-ladvapi32"])
    set_checksum(os.path.join(out, "Setup.exe"))


def build_launcher(tc, ico, out):
    tmp = os.path.join(DIST, "obj")
    write_product_h(tmp)
    subprocess.check_call([os.path.join(tc, "bin", "x86_64-w64-mingw32-clang++.exe"), "-std=c++20", "-O2", "-static",
                           "-municode", "-mwindows", "-Wall", "-I", tmp, os.path.join(HERE, "launcher.cpp"),
                           exe_resource(tc, tmp, ico, product.PRODUCT, LAUNCHER),
                           "-o", os.path.join(out, LAUNCHER), "-lcomctl32", "-lcomdlg32", "-lshell32", "-lole32",
                           "-luuid", "-lgdi32", "-luser32", "-ladvapi32", "-lwinhttp", "-lbcrypt", "-lwindowscodecs"])
    set_checksum(os.path.join(out, LAUNCHER))


def package_source(ico):
    out = subprocess.check_output(["git", "ls-files", "-co", "--exclude-standard"], cwd=ROOT, text=True)
    n = 0
    for f in out.splitlines():
        if f.lower().endswith(NEVER_PACKAGE) or f in NOT_OURS or "buriki" in f.lower():
            continue
        if f.startswith(SOURCE_PREFIXES) and os.path.isfile(os.path.join(ROOT, f)):
            copy(os.path.join(ROOT, f), os.path.join(FILES, "source", f))
            n += 1
    copy(ico, os.path.join(FILES, "source", "tools", "install", "game.ico"))
    say(f"source: {n} files")


def package_python():
    base = sys.base_prefix
    dst = os.path.join(FILES, "python")
    for f in os.listdir(base):
        if f.lower().endswith((".exe", ".dll")) or f == "LICENSE.txt":
            copy(os.path.join(base, f), os.path.join(dst, f))
    copy_tree(os.path.join(base, "DLLs"), os.path.join(dst, "DLLs"),
              skip_file=lambda n: n.lower().startswith(PY_DLL_SKIP))
    copy_tree(os.path.join(base, "Lib"), os.path.join(dst, "Lib"), skip_dirs=PY_LIB_SKIP)
    # a ._pth file makes this Python ignore any other Python installed on the player's PC
    ver = "python%d%d" % sys.version_info[:2]
    with open(os.path.join(dst, ver + "._pth"), "w") as f:
        f.write("Lib\nDLLs\n")
    say(f"python {sys.version.split()[0]}")


def package_clang(tc):
    dst = os.path.join(FILES, "clang")
    ver = sorted(os.listdir(os.path.join(tc, "lib", "clang")))[-1]
    major = ver.split(".")[0]
    for f in ["clang.exe", "clang++.exe", f"clang-{major}.exe", "x86_64-w64-mingw32-clang.exe",
              "x86_64-w64-mingw32-clang++.exe", "ld.lld.exe", "llvm-windres.exe",
              f"libLLVM-{major}.dll", "libclang-cpp.dll", "libc++.dll", "libunwind.dll", "libwinpthread-1.dll",
              "x86_64-w64-windows-gnu.cfg", "mingw32-common.cfg"]:
        copy(os.path.join(tc, "bin", f), os.path.join(dst, "bin", f))
    copy_tree(os.path.join(tc, "lib", "clang", ver, "include"), os.path.join(dst, "lib", "clang", ver, "include"))
    copy(os.path.join(tc, "lib", "clang", ver, "lib", "windows", "libclang_rt.builtins-x86_64.a"),
         os.path.join(dst, "lib", "clang", ver, "lib", "windows", "libclang_rt.builtins-x86_64.a"))
    # libraries: the static ones the games link, and the import libraries of Windows' own DLLs
    copy_tree(os.path.join(tc, "x86_64-w64-mingw32", "lib"), os.path.join(dst, "x86_64-w64-mingw32", "lib"),
              skip_file=lambda n: n.endswith((".la", ".json")) or n.startswith(("libSDL", "libz.")))
    os.makedirs(os.path.join(dst, "x86_64-w64-mingw32", "include"), exist_ok=True)
    # Windows headers and the C++ standard library headers (include/c++/v1)
    copy_tree(os.path.join(tc, "include"), os.path.join(dst, "include"), skip_dirs=INCLUDE_SKIP,
              skip_file=lambda n: n.endswith(".idl"))
    copy(os.path.join(tc, "LICENSE.TXT"), os.path.join(OUT, "licenses", "LLVM.txt"))
    say(f"clang {ver}")


UTF8_MANIFEST = b"""<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0">
  <trustInfo xmlns="urn:schemas-microsoft-com:asm.v3">
    <security><requestedPrivileges><requestedExecutionLevel level="asInvoker" uiAccess="false"/></requestedPrivileges></security>
  </trustInfo>
  <application xmlns="urn:schemas-microsoft-com:asm.v3">
    <windowsSettings>
      <activeCodePage xmlns="http://schemas.microsoft.com/SMI/2019/WindowsSettings">UTF-8</activeCodePage>
    </windowsSettings>
  </application>
</assembly>
"""


def version_block(what, exe, name, copyright):
    """A version resource as bytes (VS_VERSIONINFO), for an exe that is already linked."""
    def node(key, value=b"", text=False, children=()):
        pad = lambda b: b + bytes(-len(b) % 4)
        body = pad(bytes(6) + (key + "\0").encode("utf-16le")) + value
        for c in children:
            body = pad(body) + c
        size = len(value) // 2 if text else len(value)
        return len(body).to_bytes(2, "little") + size.to_bytes(2, "little") + int(text).to_bytes(2, "little") + body[6:]
    n = [int(x) for x in (product.VERSION.split(".") + ["0", "0", "0"])[:4]]
    ms, ls = n[0] << 16 | n[1], n[2] << 16 | n[3]
    fixed = struct.pack("<13I", 0xFEEF04BD, 0x10000, ms, ls, ms, ls, 0x3F, 0, 0x40004, 1, 0, 0, 0)
    strings = [("CompanyName", product.PUBLISHER), ("FileDescription", what), ("FileVersion", product.VERSION_LABEL),
               ("InternalName", name), ("LegalCopyright", copyright), ("OriginalFilename", exe), ("ProductName", name),
               ("ProductVersion", product.VERSION_LABEL)]
    table = node("040904B0", text=True, children=[node(k, (v + "\0").encode("utf-16le"), True) for k, v in strings])
    return node("VS_VERSION_INFO", fixed, children=[
        node("StringFileInfo", text=True, children=[table]),
        node("VarFileInfo", text=True, children=[node("Translation", struct.pack("<2H", 0x409, 1200))])])


def add_utf8_manifest(exe):
    """Give an exe a manifest that makes its file paths UTF-8 (Windows 10 1903 and later). N64Recomp turns
    paths into narrow strings and stops on a folder name with letters outside the PC's code page (an install
    folder under a user name in another alphabet); with this it reads them as UTF-8."""
    import ctypes
    from ctypes import wintypes
    k = ctypes.WinDLL("kernel32", use_last_error=True)
    k.BeginUpdateResourceW.restype = wintypes.HANDLE
    k.BeginUpdateResourceW.argtypes = [wintypes.LPCWSTR, wintypes.BOOL]
    k.UpdateResourceW.argtypes = [wintypes.HANDLE, wintypes.LPVOID, wintypes.LPVOID, wintypes.WORD, wintypes.LPVOID,
                                  wintypes.DWORD]
    k.EndUpdateResourceW.argtypes = [wintypes.HANDLE, wintypes.BOOL]
    h = k.BeginUpdateResourceW(exe, False)
    if not h:
        sys.exit(f"can't open {exe} to add its manifest (error {ctypes.get_last_error()})")
    RT_MANIFEST, ID, LANG_EN_US = 24, 1, 0x0409
    ok = k.UpdateResourceW(h, RT_MANIFEST, ID, LANG_EN_US, UTF8_MANIFEST, len(UTF8_MANIFEST))
    v = version_block("N64Recomp: MIPS to C translator (built for %s)" % product.PRODUCT, "N64Recomp.exe", "N64Recomp",
                      "Copyright (c) 2024 Wiseguy. MIT License.")
    ok = ok and k.UpdateResourceW(h, 16, ID, LANG_EN_US, v, len(v))          # 16: RT_VERSION
    if not k.EndUpdateResourceW(h, not ok) or not ok:
        sys.exit(f"can't add the manifest to {exe} (error {ctypes.get_last_error()})")


def package_n64recomp():
    dst = os.path.join(FILES, "n64recomp")
    exe = os.path.join(N64RECOMP, "build", "N64Recomp.exe")
    if not os.path.isfile(exe):
        sys.exit("third_party/N64Recomp/build/N64Recomp.exe is missing: build N64Recomp first")
    copy(exe, os.path.join(dst, "N64Recomp.exe"))
    add_utf8_manifest(os.path.join(dst, "N64Recomp.exe"))
    set_checksum(os.path.join(dst, "N64Recomp.exe"))
    copy(os.path.join(N64RECOMP, "include", "recomp.h"), os.path.join(dst, "recomp.h"))
    copy(os.path.join(N64RECOMP, "LICENSE"), os.path.join(dst, "LICENSE.txt"))


def licenses():
    lic = os.path.join(OUT, "licenses")
    copy(os.path.join(ROOT, "LICENSE.md"), os.path.join(lic, "SixtyFourSamurai.md"))
    for f in os.listdir(os.path.join(ROOT, "licenses")):
        copy(os.path.join(ROOT, "licenses", f), os.path.join(lic, f))
    copy(os.path.join(sys.base_prefix, "LICENSE.txt"), os.path.join(lic, "Python.txt"))
    with open(os.path.join(lic, "mingw-w64.txt"), "w") as f:
        f.write("The Windows headers and import libraries are from the mingw-w64 project (https://www.mingw-w64.org/),\n"
                "distributed under the Zope Public License, MIT-style licenses, and public domain dedications.\n"
                "The compiler is llvm-mingw (https://github.com/mstorsjo/llvm-mingw).\n")


def checksums(OUT):
    """SHA256SUMS.txt: every file of the package, so a download can be checked against the release page."""
    lines = []
    for d, _, files in os.walk(OUT):
        for f in sorted(files):
            p = os.path.join(d, f)
            h = hashlib.sha256()
            with open(p, "rb") as fh:
                for block in iter(lambda: fh.read(1 << 20), b""):
                    h.update(block)
            lines.append(f"{h.hexdigest()}  {os.path.relpath(p, OUT).replace(os.sep, '/')}")
    with open(os.path.join(OUT, "SHA256SUMS.txt"), "w", newline="\n") as f:
        f.write("\n".join(sorted(lines, key=lambda l: l.split("  ", 1)[1])) + "\n")
    say(f"checksums: {len(lines)} files")


def write_zip(out):
    zpath = out + ".zip"
    total = 0
    with zipfile.ZipFile(zpath, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for d, _, files in os.walk(out):
            for f in files:
                p = os.path.join(d, f)
                total += os.path.getsize(p)
                z.write(p, os.path.join(os.path.basename(out), os.path.relpath(p, out)))
    h = hashlib.sha256(open(zpath, "rb").read()).hexdigest()
    say(f"package: {total / 2**20:.0f} MB unpacked, {os.path.getsize(zpath) / 2**20:.0f} MB zipped -> {zpath}")
    say(f"zip SHA-256: {h}")


def readme(name, out):
    with open(os.path.join(HERE, name), encoding="utf-8") as src, \
            open(os.path.join(out, "README.txt"), "w", newline="\r\n", encoding="utf-8") as f:
        f.write(src.read().format(product=product.PRODUCT, version=product.VERSION_LABEL, repo=product.REPO,
                                  display=product.DESCRIPTION))


def main():
    tc = toolchain_root()
    if len(sys.argv) == 3 and sys.argv[1] == "--launcher":
        build_launcher(tc, make_icon(), os.path.abspath(sys.argv[2]))
        return
    if os.path.isdir(OUT):
        shutil.rmtree(OUT)
    os.makedirs(FILES)
    ico = make_icon()
    build_launcher(tc, ico, OUT)
    package_source(ico)
    package_python()
    package_clang(tc)
    package_n64recomp()
    package_art()
    licenses()
    copy(os.path.join(ROOT, "recomplauncher.json"), os.path.join(OUT, "recomplauncher.json"))
    build_setup_exe(tc, ico, OUT)
    readme("README.txt", OUT)
    shutil.rmtree(os.path.join(DIST, "obj"), ignore_errors=True)
    checksums(OUT)
    write_zip(OUT)


if __name__ == "__main__":
    main()
