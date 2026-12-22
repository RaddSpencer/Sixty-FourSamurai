# Translates a Samurai Shodown 64 game to C and compiles the result (no runtime or link yet).
#   powershell -ExecutionPolicy Bypass -File tools\recomp_sams.ps1 [-Game sams64|sams64_2] [-Ghidra] [-Roms C:\dev\hng64]
#   -Ghidra   rerun Ghidra's function discovery (writes tools\data\functions_<game>*.txt)
# Needs third_party\ (llvm-mingw, N64Recomp, and for -Ghidra: Ghidra + JDK). See NOTES.md.
param([string]$Game = 'sams64', [switch]$Ghidra, [string]$Roms = 'C:\dev\hng64', [string]$Opt = 'O1')
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$tp = "$root\third_party"
$py = 'C:\Users\deuce\AppData\Local\Programs\Python\Python313\python.exe'
if (-not (Test-Path $py)) { $py = 'python' }
$env:SAMS_GAME = $Game
$env:PATH = "$tp\llvm-mingw-20261104-ucrt-x86_64\bin;$env:PATH"   # clang++, and the DLLs N64Recomp needs

& $py -I "$root\tools\build_image_sams.py" "$Roms\$Game.zip" "$root\work"
if ($LASTEXITCODE) { throw "image build failed" }
if (-not (Test-Path "$root\work\bios_9fc00000.bin")) {
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $z = [IO.Compression.ZipFile]::OpenRead("$Roms\hng64.zip")
    try { [IO.Compression.ZipFileExtensions]::ExtractToFile(($z.Entries | Where-Object Name -eq 'brom1.bin'), "$root\work\bios_9fc00000.bin") } finally { $z.Dispose() }
}

if ($Ghidra) {
    $env:JAVA_HOME = "$tp\jdk-25.0.5+8"   # the launcher needs it to start; launch.properties picks the JDK after that
    $run = {
        param($image, $base, $out, $seeds)
        $a = @("$root\work\ghidra", $Game, '-overwrite', '-import', $image, '-loader', 'BinaryLoader',
               '-loader-baseAddr', $base, '-processor', 'MIPS:BE:64:64-32addr',
               '-scriptPath', "$root\tools\ghidra_scripts", '-postScript', 'SeedAndExport.java', $out)
        if ($seeds) { $a += $seeds }
        New-Item -ItemType Directory -Force "$root\work\ghidra" | Out-Null
        & "$tp\ghidra_12.2_PUBLIC\support\analyzeHeadless.bat" @a 2>&1 | Select-String 'EXPORTED|ERROR' | ForEach-Object { "  ghidra: $($_.Line.Trim())" }
    }
    $layout = & $py -I -c "import sys; sys.path.insert(0, r'$root\tools'); from games import G; print('%08x' % G['code'][0]); [print('%08x' % e[3]) for e in G.get('extra_code', [])]"
    $lo = $layout[0]
    & $run "$root\work\${Game}_ghidra_$lo.bin" "0x$lo" "$root\tools\data\functions_$Game.txt" "$root\tools\data\extra_functions_$Game.txt"
    foreach ($v in $layout[1..($layout.Count)]) {
        if ($v) { & $run "$root\work\${Game}_code_$v.bin" "0x$v" "$root\tools\data\functions_${Game}_$v.txt" "$root\tools\data\seeds_${Game}_$v.txt" }
    }
    Remove-Item Env:JAVA_HOME
}

Push-Location "$root\recomp"
# Each game's generated C and objects in their own folders, so both games can be built side by side.
$gen = "generated_$Game"; $obj = "build_obj_$Game"
try {
    & $py "$root\tools\make_symbols.py" "$Game.syms.toml"
    & $py "$root\tools\find_kernel_funcs.py" "$Game.syms.toml" "kernel_funcs_$Game.txt"
    if ($LASTEXITCODE) { throw "kernel function check failed" }
    & $py -I "$root\tools\make_recomp_header.py" "$tp\N64Recomp\include\recomp.h" runtime\recomp_mem_section.txt runtime\recomp.h
    if ($LASTEXITCODE) { throw "recomp.h generation failed" }
    & $py -I "$root\tools\make_kernel_decls.py" "$Game.toml" runtime\kernel_game.h
    if (Test-Path $gen) { Remove-Item -Recurse -Force $gen }
    New-Item -ItemType Directory $gen | Out-Null
    cmd /c "`"$tp\N64Recomp\build\N64Recomp.exe`" $Game.toml > recomp_log.txt 2>&1"
    if ($LASTEXITCODE) { Get-Content recomp_log.txt -Tail 20; throw "N64Recomp failed, see recomp\recomp_log.txt" }
    Get-Content recomp_log.txt | Select-String '\[Warn\]|Error' | ForEach-Object { "  recomp: $($_.Line)" }
    & $py -I "$root\tools\fix_generated.py" $gen "$root\tools\data\indirect_jumps_$Game.txt"
    if ($LASTEXITCODE) { throw "fix_generated failed" }

    New-Item -ItemType Directory -Force $obj | Out-Null
    $sw = [Diagnostics.Stopwatch]::StartNew()
    $jobs = Get-ChildItem $gen -Filter funcs_*.c | ForEach-Object {
        Start-Job -ScriptBlock {
            param($p, $o, $rt, $gen, $opt, $path)
            $env:PATH = $path
            $r = & clang++ -x c++ -std=c++20 "-$opt" -w -I $rt -I $gen -c $p -o $o 2>&1 | ForEach-Object { "$_" }
            [pscustomobject]@{ File = (Split-Path $p -Leaf); Exit = $LASTEXITCODE; Err = (($r | Select-Object -First 12) -join "`n") }
        } -ArgumentList $_.FullName, "$root\recomp\$obj\gen_$($_.BaseName).o", "$root\recomp\runtime", "$root\recomp\$gen", $Opt, $env:PATH
    }
    $res = $jobs | Wait-Job | Receive-Job; $jobs | Remove-Job
    $bad = $res | Where-Object Exit -ne 0
    if ($bad) { $bad | Format-List File, Err; throw "$($bad.Count) file(s) failed to compile" }
    "compiled $($res.Count) generated files in $([int]$sw.Elapsed.TotalSeconds)s"

    # Runtime: every top-level file, the board's CPU cores and front end, and this game's file only.
    & $py -I "$root\tools\make_func_table.py" "$Game.syms.toml" runtime\func_table.cpp
    $rt = "$root\recomp\runtime"
    $files = @(Get-ChildItem $rt -Filter *.cpp)
    foreach ($sub in 'iomcu', 'audiocpu', 'frontend') { $files += @(Get-ChildItem "$rt\$sub" -Filter *.cpp) }
    $files += Get-Item "$rt\games\$Game.cpp"
    $objOf = { param($f) "$root\recomp\$obj\rt_" + (($f.FullName.Substring($rt.Length + 1)) -replace '[\\/]', '_' -replace '\.[^.]+$', '.o') }
    $sw.Restart()
    $jobs = $files | ForEach-Object {
        Start-Job -ScriptBlock {
            param($p, $o, $rt, $gen, $path)
            $env:PATH = $path
            $r = & clang++ -x c++ -std=c++20 -O2 -w -I $rt -I $gen -I "$rt\..\thirdparty\recompachievements\include" -c $p -o $o 2>&1 | ForEach-Object { "$_" }
            [pscustomobject]@{ File = (Split-Path $p -Leaf); Exit = $LASTEXITCODE; Err = (($r | Select-Object -First 12) -join "`n") }
        } -ArgumentList $_.FullName, (& $objOf $_), $rt, "$root\recomp\$gen", $env:PATH
    }
    $res = $jobs | Wait-Job | Receive-Job; $jobs | Remove-Job
    $bad = $res | Where-Object Exit -ne 0
    if ($bad) { $bad | Format-List File, Err; throw "$($bad.Count) runtime file(s) failed to compile" }
    # Recomp Achievements (C, thirdparty\recompachievements): the launcher's library, its JSON reader and rcheevos' rules.
    $ra = "$root\recomp\thirdparty\recompachievements"
    $raObjs = @()
    foreach ($f in @(Get-ChildItem "$ra\src", "$ra\cjson", "$ra\rcheevos\src\runtime", "$ra\rcheevos\src\util" -Filter *.c)) {
        $o = "$root\recomp\$obj\ra_$($f.BaseName).o"
        if (-not (Test-Path $o) -or (Get-Item $o).LastWriteTime -lt $f.LastWriteTime) {
            & clang -O2 -w -DRC_DISABLE_LUA -I "$ra\include" -I "$ra\src" -I "$ra\cjson" -I "$ra\rcheevos\include" -I "$ra\rcheevos\src" -c $f.FullName -o $o
            if ($LASTEXITCODE) { throw "$($f.Name) failed to compile" }
        }
        $raObjs += $o
    }
    "compiled $($res.Count) runtime files in $([int]$sw.Elapsed.TotalSeconds)s"

    $objs = @(Get-ChildItem $obj -Filter gen_*.o | ForEach-Object FullName) + @($files | ForEach-Object { & $objOf $_ }) + $raObjs
    # d3d11/dxgi: presentation; ole32: menu art (WIC). The shader compiler (d3dcompiler_47.dll) is loaded at run time.
    # -mwindows: a Windows program, as installed: no console window of its own (main.cpp prints to the terminal it was
    # started from, or to a redirected stderr, else to <game>.log).
    & clang++ $objs -o "$Game.exe" -static -mwindows -luser32 -lgdi32 -lwinmm -ld3d11 -ldxgi -lole32 -lwindowscodecs -ldinput8 -ldxguid -lws2_32 -lshell32 -lmfplat -lmfreadwrite -lmfuuid 2>&1 | Select-Object -First 30
    if ($LASTEXITCODE) { throw "link failed" }
    "built recomp\$Game.exe"
    # The jukebox's track list: the starter (codes, empty names) when there's no tracks.ini yet. Never
    # overwrites one the player has filled in.
    # (SS64's file is tracks.ini; another game's tracks_<game>.ini, as game_file() in the runtime names it)
    $tracks = "$root\tools\data\tracks_$Game.ini"
    $mine = if ($Game -eq 'sams64') { "$root\recomp\tracks.ini" } else { "$root\recomp\tracks_$Game.ini" }
    if ((Test-Path $tracks) -and -not (Test-Path $mine)) {
        Copy-Item $tracks $mine
        "copied the starter $(Split-Path $mine -Leaf) next to the game"
    }
    # Likewise the move list (the pause menu's Moves page).
    $moves = "$root\tools\data\movelist_$Game.ini"
    $mymoves = if ($Game -eq 'sams64') { "$root\recomp\movelist.ini" } else { "$root\recomp\movelist_$Game.ini" }
    if ((Test-Path $moves) -and -not (Test-Path $mymoves)) {
        Copy-Item $moves $mymoves
        "copied the starter $(Split-Path $mymoves -Leaf) next to the game"
    }
    # And the game's own ini: where its music and artwork are downloaded from and to (the launcher's button).
    $own = "$root\tools\data\$Game.ini"
    if ((Test-Path $own) -and -not (Test-Path "$root\recomp\$Game.ini")) {
        Copy-Item $own "$root\recomp\$Game.ini"
        "copied the starter $Game.ini next to the game"
    }
} finally { Pop-Location }
