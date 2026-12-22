#!/usr/bin/env python3
"""Write LOOPSTART / LOOPLENGTH (ID3v2 TXXX frames, samples at the file's rate) into MP3 files.

  set_loop_tags.py LIST.txt FOLDER     LIST lines: file name | start | length   (# comments; length 0 = plays once)

Only the ID3v2 tag at the start of the file is rewritten: the other tags are kept as they are and the audio bytes are
not touched (checked, and the new file replaces the old one only then)."""
import os, sys

def syncsafe(b): return b[0] << 21 | b[1] << 14 | b[2] << 7 | b[3]
def to_syncsafe(n): return bytes([n >> 21 & 127, n >> 14 & 127, n >> 7 & 127, n & 127])

def split_tag(b):
    """-> (version, [(id, flags, data)], offset of the audio)"""
    if b[:3] != b'ID3': return 3, [], 0
    ver, fl, size = b[3], b[5], syncsafe(b[6:10])
    if ver not in (3, 4) or fl & 0xC0 and fl & 0x80 or fl & 0x40: raise ValueError('ID3 version %d flags %02X: not handled' % (ver, fl))
    end = 10 + size; o = 10; frames = []
    while o + 10 <= end and b[o]:
        n = syncsafe(b[o + 4:o + 8]) if ver == 4 else int.from_bytes(b[o + 4:o + 8], 'big')
        if o + 10 + n > end: raise ValueError('frame %r runs past the tag' % b[o:o + 4])
        frames.append((b[o:o + 4], b[o + 8:o + 10], b[o + 10:o + 10 + n])); o += 10 + n
    if any(b[o:end]): raise ValueError('data after the last frame')
    return ver, frames, end + (10 if fl & 0x10 else 0)

def is_loop(f):
    if f[0] != b'TXXX': return False
    t = f[2][1:].replace(b'\0', b' ').replace(b'\xff\xfe', b'').replace(b' ', b'').upper()
    return t.startswith((b'LOOPSTART', b'LOOPLENGTH'))

def retag(path, start, length):
    b = open(path, 'rb').read()
    ver, frames, audio = split_tag(b)
    keep = [f for f in frames if not is_loop(f)]
    new = keep + [(b'TXXX', b'\0\0', b'\0' + k + b'\0' + str(v).encode()) for k, v in ((b'LOOPSTART', start), (b'LOOPLENGTH', length))]
    body = b''.join(i + (to_syncsafe(len(d)) if ver == 4 else len(d).to_bytes(4, 'big')) + f + d for i, f, d in new) + bytes(512)
    out = b'ID3' + bytes([ver, 0, 0]) + to_syncsafe(len(body)) + body + b[audio:]
    v2, f2, a2 = split_tag(out)
    if out[a2:] != b[audio:] or [f for f in f2 if not is_loop(f)] != keep: raise ValueError('check failed')
    st = os.stat(path); tmp = path + '.tmp'
    with open(tmp, 'wb') as f: f.write(out)
    os.replace(tmp, path); os.utime(path, (st.st_atime, st.st_mtime))
    return len(keep)

def main(a):
    if len(a) != 2: print(__doc__); return 2
    for line in open(a[0], encoding='utf-8'):
        line = line.split('#')[0].strip()
        if not line: continue
        name, s, n = [x.strip() for x in line.split('|')]
        print('%-60s %9s %9s  (%d other tags kept)' % (name, s, n, retag(os.path.join(a[1], name), int(s), int(n))))
    return 0

if __name__ == '__main__': sys.exit(main(sys.argv[1:]))
