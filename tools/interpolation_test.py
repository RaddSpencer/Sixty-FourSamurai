"""Check SS64's optional HD interpolation in two scripted, offline windows on Windows.

    python tools/interpolation_test.py path/to/SamuraiShodown64.exe

Use a build with the default ROM layout. No settings or save memory are written.
"""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile


def replay(exe, folder, enabled):
    # Two players, walk forward, standing A, jump. Keep the board clock identical between runs.
    inputs = ('1300=coin1;1306=;1310=coin2;1316=;1400=p1start;1406=;1450=p2start;1456=;'
              + ''.join(f'{f}=p1b1,p2b1;{f+6}=;' for f in range(1700, 2401, 100))
              + '2610=p1right;2650=;2720=p1b1;2728=;2810=p1up;2816=;')
    env = {k: v for k, v in os.environ.items() if not k.startswith(('SAMS_', 'BURIKI_'))}
    env.update(BURIKI_RTC='0', SAMS_INTERPOLATION_LOG='1', BURIKI_WATCH='6a447,6a48f,3dc42,3dc43,3e0ae,3e0af')
    folder.mkdir()
    command = [exe, '--no-sound', '--no-nvram', '--input-script', inputs, '--frames', '3010',
               '--shot-every', '2732', '--shot-dir', '.']
    for setting in ('display_mode=0', 'enhanced_graphics=1', 'region=1', 'show_fps=0', 'frame_pacing=0',
                    'mute=1', 'arranged_soundtrack=0', f'fights_60fps={int(enabled)}'):
        command += ['--set', setting]
    if not enabled:
        command += ['--no-throttle']
    with (folder / 'run.log').open('wb') as log:
        subprocess.run(command, cwd=folder, env=env, stdout=log, stderr=log, timeout=180, check=True)
    text = (folder / 'run.log').read_text(errors='replace')
    frames = re.findall(r'^\[interpolation\] (\d+) (mid|native) (\d+)', text, re.M)
    sample = [(int(f), kind) for f, kind, count in frames if 2400 < int(f) <= 3000 and int(count)]
    assert len(sample) == 600, 'Missing HD frames. Check that Direct3D 11 is available.'
    assert all(kind == ('mid' if enabled and f % 2 else 'native') for f, kind in sample)
    assert not any(kind == 'mid' for f, kind, _ in frames if int(f) < 2300)
    watch = re.findall(r'^\[watch\] frame .+', text, re.M)
    assert any('frame 2737: 8003E0AE' in event for event in watch), 'Standing A did not connect as expected'
    fingerprint = re.search(r'RAM fingerprint ([0-9A-F]+)', text).group(1)
    print('Interpolation', 'on' if enabled else 'off', fingerprint, flush=True)
    return fingerprint, watch


if __name__ == '__main__':
    exe = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory() as tmp:
        off = replay(exe, Path(tmp) / 'off', False)
        on = replay(exe, Path(tmp) / 'on', True)
        assert on == off, 'Game state or timing changed'
        print('PASS')
