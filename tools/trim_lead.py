#!/usr/bin/env python3
"""Cut the silence MP3 files start with, without re-encoding, and move the loop points of their list to match.

  trim_lead.py LIST.txt FOLDER [NAME=SECONDS ...]

LIST is set_loop_tags.py's (name | start | length  # comment): the files named there are trimmed, their tags written and
the list updated. NAME=SECONDS (11.mp3=0.380) cuts a file there instead of at its first sound, for a track that starts with the end
of the one before it. A second run finds nothing left to cut.

Whole MP3 frames are dropped and the encoder delay in the LAME header is raised for the rest, so a player that honours
it (gapless playback) starts at the exact sample. Every file is decoded again and must match the old one, sample for
sample, from the cut on; only then are the files replaced. Needs ffmpeg and numpy."""
import os, re, subprocess, sys
import numpy as np
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from set_loop_tags import split_tag, to_syncsafe, retag

LEVEL, MARGIN, LEAST = 4, 220, 2205      # first sample above LEVEL, 5 ms before it; cuts under 50 ms aren't worth it
BR = [0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320]

def decode(data):
    r = subprocess.run(['ffmpeg', '-v', 'error', '-f', 'mp3', '-i', '-', '-f', 's16le', '-ac', '2', '-'], input=data, capture_output=True, check=True)
    return np.frombuffer(r.stdout, np.int16).reshape(-1, 2)

def crc16(b, c=0):
    for x in b:
        c ^= x
        for _ in range(8): c = c >> 1 ^ 0xA001 if c & 1 else c >> 1
    return c

def frames_of(b, o):
    """MPEG-1 layer III, 44.1 kHz frames from offset o: [(offset, size)]"""
    out = []
    while o + 4 <= len(b) and b[o] == 0xFF and b[o + 1] & 0xFE == 0xFA and b[o + 2] >> 4 not in (0, 15) and b[o + 2] & 12 == 0:
        n = 144000 * BR[b[o + 2] >> 4] // 44100 + (b[o + 2] >> 1 & 1)
        if o + n > len(b): break
        out.append((o, n)); o += n
    return out, o

def trim(b, cut):
    """the file without its first `cut` samples (gapless count)"""
    ver, tags, a = split_tag(b)
    fr, end = frames_of(b, a)
    o, n = fr[0]; side = 17 if b[o + 3] >> 6 == 3 else 32; x = o + 4 + side
    if b[x:x + 4] not in (b'Xing', b'Info') or b[x + 7] & 15 != 15 or b[x + 120:x + 124] != b'LAME': raise ValueError('no full LAME header')
    p = x + 120
    delay, pad = b[p + 21] << 4 | b[p + 22] >> 4, (b[p + 22] & 15) << 8 | b[p + 23]
    music = fr[1:]
    if int.from_bytes(b[x + 8:x + 12], 'big') != len(music): raise ValueError('frame count differs from the header')
    if len(b) - end not in (0, 128): raise ValueError('%d bytes after the last frame' % (len(b) - end))
    # Kept: one filler frame, silent, that carries the dropped frames' last bytes (a frame may use up to 511 bytes of main
    # data from before itself), then 1.5 to 2.5 real frames of run-up. The header's delay is 4095 at most.
    drop = (delay + cut - 1728) // 1152
    if drop < 1: raise ValueError('cut too short')
    new_delay = delay + cut - 1152 * drop + 1152
    kept = music[drop:]
    if any(b[k + 1] & 1 == 0 for k, _ in music[:drop + 1]): raise ValueError('frames with checksums')
    hs = 4 + (17 if b[kept[0][0] + 3] >> 6 == 3 else 32)
    before = b''.join(b[k + hs:k + m] for k, m in music[:drop])[-511:]
    k = kept[0][0]
    filler = bytes([b[k], b[k + 1], 0xE0 | b[k + 2] & 1, b[k + 3]]) + bytes(hs - 4)      # 320 kbit/s: 1044 bytes
    filler += bytes(1044 - hs - len(before)) + before
    sizes = [1044] + [m for _, m in kept]; pos = [n]
    for m in sizes: pos.append(pos[-1] + m)
    body = filler + b[k:end]; count = len(sizes)
    head = bytearray(b[o:o + n]); q = p - o; y = x - o
    size = n + len(body)
    head[y + 8:y + 12] = count.to_bytes(4, 'big'); head[y + 12:y + 16] = size.to_bytes(4, 'big')
    for i in range(100): head[y + 16 + i] = min(255, pos[i * count // 100] * 256 // size)
    head[q + 21:q + 24] = bytes([new_delay >> 4, (new_delay & 15) << 4 | pad >> 8, pad & 255])
    head[q + 28:q + 32] = size.to_bytes(4, 'big'); head[q + 32:q + 34] = crc16(body).to_bytes(2, 'big')
    head[q + 34:q + 36] = crc16(head[:190]).to_bytes(2, 'big')
    ms = (count * 1152 - new_delay - pad) * 1000 // 44100
    tags = [(i, f, d[:1] + (str(ms).encode() if d[0] in (0, 3) else (b'\xff\xfe' + str(ms).encode('utf-16le')))) if i == b'TLEN' else (i, f, d) for i, f, d in tags]
    t = b''.join(i + (to_syncsafe(len(d)) if ver == 4 else len(d).to_bytes(4, 'big')) + f + d for i, f, d in tags) + bytes(512)
    return b'ID3' + bytes([ver, 0, 0]) + to_syncsafe(len(t)) + t + bytes(head) + body

def main(a):
    if len(a) < 2: print(__doc__); return 2
    at = dict(x.split('=') for x in a[2:]); lines = open(a[0], encoding='utf-8').read().split('\n'); done = {}
    for i, l in enumerate(lines):
        if not l.strip() or l.startswith('#'): continue
        name, start, rest = [x.strip() for x in l.split('|')]
        length, _, note = rest.partition('#'); start, length = int(start), int(length)
        path = os.path.join(a[1], name); b = open(path, 'rb').read(); old = decode(b)
        loud = np.abs(old.astype(int)).max(1) > LEVEL
        cut = round(float(at[name]) * 44100) if name in at else max(0, int(loud.argmax()) - MARGIN)
        if length and start: cut = min(cut, start - 441)      # music.cpp blends the loop into the 10 ms before its start
        if cut < LEAST: print('%-10s starts at once: kept' % name); continue
        nb = trim(b, cut); new = decode(nb)
        if len(new) != len(old) - cut or not np.array_equal(new, old[cut:]):
            d = np.abs(new[:len(old) - cut].astype(int) - old[cut:][:len(new)]).max(1)
            raise ValueError('%s: differs after the cut (%d samples for %d, up to %d, last at %d)' % (name, len(new), len(old) - cut, d.max(), np.nonzero(d)[0][-1] if d.any() else -1))
        if length and start == 0: length -= cut               # from the top again: now from the first sound
        elif length:
            start -= cut
        note = re.sub(r'\d+\.\d+s \+ \d+\.\d+s', '%.3fs + %.3fs' % (start / 44100, length / 44100), note)
        note = re.sub(r'(from the top again )[\d.]+s', lambda m: m[1] + '%.3fs' % (length / 44100), note)
        lines[i] = '%s | %d | %d   #%s' % (name, start, length, note); done[path] = (nb, start, length)
        print('%-10s %.3f s cut, the rest identical (%d samples)' % (name, cut / 44100, len(new)))
    for path, (nb, start, length) in done.items():
        st = os.stat(path)
        with open(path + '.tmp', 'wb') as f: f.write(nb)
        os.replace(path + '.tmp', path); os.utime(path, (st.st_atime, st.st_mtime))
        retag(path, start, length)
    open(a[0], 'w', encoding='utf-8', newline='\n').write('\n'.join(lines))
    return 0

if __name__ == '__main__': sys.exit(main(sys.argv[1:]))
