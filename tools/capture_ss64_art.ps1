# Play Samurai Shodown 64 in a window while it records what's needed to extract the tilemap pictures (super cut-ins,
# Issen art, victory portraits, fatality portraits) and their palettes, including palettes the game tints at run time
# (the fatalities' sepia). Everything goes to work\ss_capture\<date_time>\ (git-ignored: it is ROM-derived):
#   p\pal_NNNNN.bin, p\vram_NNNNN.bin  palette + tilemap RAM every -Every frames, and every 2 frames for 240 frames
#                                       whenever the game loads a super / Issen / portrait palette (SAMS_PALDUMP_TRIGGER)
#   f\frame_NNNNN.bmp                   the game picture every 30 frames (to find the moments)
#   run.log                             includes "[shot] frame N" for each F12 / F8 screenshot: press F12 when something
#                                       you want appears (a fatality, a super), so its frame number is in the log
#   settings.txt                        how the capture was made
# Usage (from C:\dev\sams64):  powershell -ExecutionPolicy Bypass -File tools\capture_ss64_art.ps1
#   -Practice "timer=1,g1=2"   practice options (SAMS_PRACTICE): clock frozen, player 1's POW refills (Recover);
#                              "g1=1" = POW always MAX; "" = none. Add ",h2=2" etc. as in NOTES.md "Practice options".
#   -Every 6                   frames between periodic dumps (~2.6 GB per 10 minutes at 6)
#   -Extra '--no-sound'        more command-line options for the game
param([string]$Practice = 'timer=1,g1=2', [int]$Every = 6, [string[]]$Extra = @())
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$exe = Join-Path $root 'recomp\sams64.exe'
if (-not (Test-Path $exe)) { throw "build it first: tools\recomp_sams.ps1 -Game sams64" }
if (Get-Process sams64 -ErrorAction SilentlyContinue) { throw "sams64.exe is already running: close it first" }

# Leftover test switches would change the run.
Get-ChildItem Env: | Where-Object { $_.Name -like 'SAMS_*' -or $_.Name -like 'BURIKI_*' } |
    ForEach-Object { Remove-Item "Env:$($_.Name)" }

$out = Join-Path $root ("work\ss_capture\" + (Get-Date -Format 'yyyyMMdd_HHmm'))
New-Item -ItemType Directory -Force "$out\p", "$out\f" | Out-Null

$env:SAMS_PALDUMP = "$out\p:*$Every"
# Cart palette ranges (NOTES.md "Super cut-ins, victory portraits, Issen art"): supers FD8000-FDA000, Issen art and
# ink win quotes F84800-F84C00, victory portraits FDB000-FDC000, FD6000-FD7000.
$env:SAMS_PALDUMP_TRIGGER = 'FD8000-FDA000,F84800-F84C00,FDB000-FDC000,FD6000-FD7000:240:2'
if ($Practice) { $env:SAMS_PRACTICE = $Practice }

@"
capture started $(Get-Date -Format 'yyyy-MM-dd HH:mm')
SAMS_PALDUMP=$env:SAMS_PALDUMP
SAMS_PALDUMP_TRIGGER=$env:SAMS_PALDUMP_TRIGGER
SAMS_PRACTICE=$Practice
args: --dump-dir f --dump-every 30
"@ | Set-Content -Encoding utf8 "$out\settings.txt"

Write-Host "Capturing to $out"
Write-Host "Play as usual; press F12 when a fatality / super / portrait you want shows. Close the window when done."
$p = Start-Process -FilePath $exe -ArgumentList (@('--dump-dir', "`"$out\f`"", '--dump-every', '30') + $Extra) `
    -WorkingDirectory (Join-Path $root 'recomp') -RedirectStandardError "$out\run.log" -RedirectStandardOutput "$out\out.log" -PassThru -Wait
foreach ($n in 'SAMS_PALDUMP', 'SAMS_PALDUMP_TRIGGER', 'SAMS_PRACTICE') { Remove-Item "Env:$n" -ErrorAction SilentlyContinue }

$dumps = (Get-ChildItem "$out\p" -Filter pal_*.bin).Count
$size = [math]::Round(((Get-ChildItem $out -Recurse -File | Measure-Object Length -Sum).Sum) / 1GB, 2)
$shots = @(Select-String -Path "$out\run.log" -Pattern '^\[shot\]' | ForEach-Object { $_.Line })
"capture ended $(Get-Date -Format 'yyyy-MM-dd HH:mm'), exit $($p.ExitCode), $dumps palette dumps, $size GB" |
    Add-Content "$out\settings.txt"
Write-Host "Done: $dumps palette dumps, $size GB in $out"
if ($shots.Count) { Write-Host "Marked moments:"; $shots | ForEach-Object { Write-Host "  $_" } }
