"""Convert the songs of SNK's HNG64 sound driver (Samurai Shodown 64: Warriors Rage) to Standard MIDI Files.
Python standard library only.

Usage: hng64_music_to_midi.py [--image work/sams64_2_program_be.bin] [--out work/wr_music/midi]
                              [--names recomp/tracks_sams64_2.ini] [--songs 00,01,...] [--dump]

The sound board's 2 MB RAM is the last 2 MB of the program image (+1E00000; the game copies it over).
The driver (V53 code in page 1F, reverse-engineered: NOTES.md "Music: the sound driver's song format") keeps
its songs as compressed Standard MIDI data:

  directory  page given by the config byte at 1FFFFB (& 1F; 0C here): word 0 = offset of the song entries,
             bytes 6.. = a bitmap of the songs present (bit 7 of byte 6 = song 00); entry n = 5 bytes at
             offset + 5n: page (& 1F), 16-bit offset of the song header, 2 more (0).
  header     track count, PPQN / 3, then a 3-byte big-endian offset (from the header) per track.
  track      delta time, event, delta time, event, ... (deltas, durations: MIDI variable-length numbers)
  event      a byte below C0 repeats the previous event's opcode (running status, opcode included).
             C0-DF: an opcode that expands to MIDI bytes (table at driver A97F, DF nn: second table at
             A9EE); E0-FF: the same as C0-DF but the next delta time is not stored: the previous one repeats.
             Note on (9n): duration, key (bit 7 set: same velocity as the previous note), [velocity].
             Poly pressure (An): key / flag, [value]. Control (Bn), pitch bend (En), 8n: two data bytes.
             Program (Cn), channel pressure (Dn): one. F0 / F7: length + data. FF nn: driver metas:
               00 end   01 bpm (1 byte)   02 channel (1)   03 loop start (count; 0 = none)   04 loop end
               05 call (3-byte offset from the header)   06 return   07 jump (3)   08 start song (1)
               09 -   0A (2)   0B (8)   0C (20)   0D (8)   0E (15)   0F (11)   (effect / DSP settings)
Output: one format-1 MIDI file per song (track 0: tempo and markers; one track per driver track), notes with
their durations as note-off events. A jump back to a place the track has already played is the song's loop:
it ends the track there, with "loopStart" / "loopEnd" markers. Game music is game content: keep it in work/.
"""
import os, struct, sys

SND_BASE = 0x1E00000

EXP = {0xC0: [0x90], 0xC1: [0xA0], 0xC2: [0xC0], 0xC3: [0xD0], 0xC4: [0xE0], 0xC5: [0xB0, 0x00],
       0xC6: [0xB0, 0x01], 0xC7: [0xB0, 0x05], 0xC8: [0xB0, 0x07], 0xC9: [0xB0, 0x0A], 0xCA: [0xB0, 0x0B],
       0xCB: [0xB0, 0x40], 0xCC: [0xB0, 0x41], 0xCD: [0xB0, 0x42], 0xCE: [0xB0, 0x43], 0xCF: [0xB0, 0x5B],
       0xD0: [0xB0, 0x5D], 0xD1: [0xB0, 0x10], 0xD2: [0xB0, 0x11], 0xD3: [0xFF, 0x01], 0xD4: [0xFF, 0x02],
       0xD5: [0xFF, 0x03], 0xD6: [0xFF, 0x04], 0xD7: [0xFF, 0x05], 0xD8: [0xFF, 0x06], 0xD9: [0xFF, 0x07],
       0xDA: [0xFF, 0x09], 0xDB: [0xFF, 0x00], 0xDC: [0xB0, 0x12]}
SYX = [0xF0, 0x09, 0x47, 0x10, 0x42, 0x5D, 0x40]
DF = {0x00: [0xB0, 0x78], 0x01: [0xB0, 0x79], 0x02: [0xB0, 0x7B]}
for sub, (a, b) in {3: (0x65, 0x6400), 4: (0x65, 0x6401), 5: (0x65, 0x6402)}.items():
    DF[sub] = [0xB0, a, 0x00, 0xB0, b >> 8, b & 0xFF, 0xB0, 0x06]
for sub, lsb in {6: 0x08, 7: 0x09, 8: 0x0A, 9: 0x20, 0xA: 0x21, 0xB: 0x63, 0xC: 0x64, 0xD: 0x66}.items():
    DF[sub] = [0xB0, 0x63, 0x01, 0xB0, 0x62, lsb, 0xB0, 0x06]
DF[0xE] = [0xB0, 0x63, 0x00, 0xB0, 0x62, 0x01, 0xB0, 0x06]
DF[0xF] = [0xB0, 0x63, 0x00, 0xB0, 0x62, 0x02, 0xB0, 0x06]
for sub, msb in {0x10: 0x18, 0x11: 0x1A, 0x12: 0x1C, 0x13: 0x1D, 0x14: 0x1E}.items():
    DF[sub] = [0xB0, 0x63, msb, 0xB0, 0x62, 0x00, 0xB0, 0x06]
for sub, (x, y) in {0x15: (0x00, 0x04), 0x16: (0x00, 0x05), 0x17: (0x01, 0x30), 0x18: (0x01, 0x38),
                    0x19: (0x00, 0x06), 0x1A: (0x00, 0x07), 0x1B: (0x10, 0x02), 0x1C: (0x10, 0x15),
                    0x1D: (0x10, 0x19), 0x1E: (0x00, 0x7F)}.items():
    DF[sub] = SYX + [x, y, 0x00, 0xF7]
for sub, meta in {0x1F: 0x08, 0x20: 0x0A, 0x21: 0x0B, 0x22: 0x0C, 0x23: 0x0D, 0x24: 0x0E, 0x25: 0x0F}.items():
    DF[sub] = [0xFF, meta]
META_LEN = {0x00: 0, 0x01: 1, 0x02: 1, 0x03: 1, 0x04: 0, 0x05: 3, 0x06: 0, 0x07: 3, 0x08: 1, 0x09: 0,
            0x0A: 2, 0x0B: 8, 0x0C: 20, 0x0D: 8, 0x0E: 15, 0x0F: 11}

class Track:
    def __init__(self, ram, start, header):
        self.ram, self.p, self.header = ram, start, header
        self.buf = []
        self.raw = 0            # last opcode (C0-FF)
        self.sub = 0            # last DF sub-opcode
        self.chan = 0
        self.vel = 0
        self.delta = 0
        self.loops = []         # [count left, address]
        self.calls = []
        self.flag_rpn = False

    def byte(self):
        if self.buf:
            return self.buf.pop(0)
        b = self.ram[self.p]
        self.p += 1
        return b

    def vlq(self):
        v = 0
        while True:
            b = self.byte()
            v = (v << 7) | (b & 0x7F)
            if not b & 0x80:
                return v

    def ptr3(self):
        b0, b1, b2 = self.byte(), self.byte(), self.byte()
        return self.header + ((b0 << 16) | (b1 << 8) | b2)

    def expand(self):
        """The driver's A879: push the opcode's expansion, return its first byte (the status)."""
        op = self.raw & 0xDF
        self.flag_rpn = False
        if op != 0xDF:
            e = list(EXP[op])
            self.buf = e[1:] + self.buf
            return e[0]
        sub = self.sub
        p1 = p2 = None
        if 0x0E <= sub < 0x1E:
            p1 = self.byte()
            if sub >= 0x1B:
                p2 = self.byte()
        e = list(DF[sub])
        b = e[1:]
        if 3 <= sub < 0x10:
            b[2] = e[0]; b[5] = e[0]; self.flag_rpn = True
        elif 0x10 <= sub < 0x15:
            b[2] = e[0]; b[4] = p1; b[5] = e[0]; self.flag_rpn = True
        elif 0x15 <= sub < 0x1B:
            b[8] = p1
        elif 0x1B <= sub < 0x1E:
            b[6] |= p1; b[8] = p2
        self.buf = b + self.buf
        return e[0]

    def event(self):
        """One event (the driver's AD30). Returns a list of ('midi', bytes) / ('note', key, vel, dur) /
        ('meta', n, data) items."""
        b = self.ram[self.p] if not self.buf else self.buf[0]
        if b >= 0xC0:
            self.raw = self.byte()
            if self.raw & 0xDF == 0xDF:
                self.sub = self.byte()
        status = self.expand()
        out = []
        kind = status & 0xF0
        if status < 0xF0:
            st = kind | (self.chan & 0x0F)
            if kind == 0x90:
                dur = self.vlq()
                k = self.byte()
                if not k & 0x80:
                    self.vel = self.byte()
                out.append(('note', st, k & 0x7F, self.vel, dur))
            elif kind == 0xA0:
                k = self.byte()
                if not k & 0x80:
                    self.vel = self.byte()
                out.append(('midi', bytes([st, k & 0x7F, self.vel])))
            elif kind in (0xC0, 0xD0):
                out.append(('midi', bytes([st, self.byte()])))
            else:
                a = self.byte(); c = self.byte()
                out.append(('midi', bytes([st, a, c])))
                if kind == 0xB0 and self.flag_rpn:
                    for _ in range(2):
                        s2, a2, c2 = self.byte(), self.byte(), self.byte()
                        out.append(('midi', bytes([(s2 & 0xF0) | (self.chan & 0x0F), a2, c2])))
                    self.flag_rpn = False
        elif status in (0xF0, 0xF7):
            n = self.vlq()
            data = bytes(self.byte() for _ in range(n))
            out.append(('sysex', status, data))
        elif status in (0xF1, 0xF3):
            self.byte()
        elif status == 0xF2:
            self.byte(); self.byte()
        elif status == 0xFF:
            n = self.byte()
            if n == 0x05 or n == 0x07:
                out.append(('meta', n, self.ptr3()))
            else:
                out.append(('meta', n, bytes(self.byte() for _ in range(META_LEN.get(n, 0)))))
        return out

def vlq_bytes(n):
    out = [n & 0x7F]
    n >>= 7
    while n:
        out.append(0x80 | (n & 0x7F)); n >>= 7
    return bytes(reversed(out))

def track_chunk(events):
    events.sort(key=lambda e: (e[0], e[1]))
    data = bytearray()
    now = 0
    for t, _, b in events:
        data += vlq_bytes(t - now) + b
        now = t
    data += b'\x00\xff\x2f\x00'
    return b'MTrk' + struct.pack('>I', len(data)) + bytes(data)

def meta(kind, payload):
    return bytes([0xFF, kind]) + vlq_bytes(len(payload)) + payload

def decode_song(ram, header, dump=None, max_ticks=None, horizon=None):
    ntr, div3 = ram[header], ram[header + 1]
    ppqn = div3 * 3
    conductor = []
    tracks = []
    warnings = []
    loop_info = []
    first_jump = []
    for i in range(ntr):
        o = header + 2 + 3 * i
        start = header + ((ram[o] << 16) | (ram[o + 1] << 8) | ram[o + 2])
        tr = Track(ram, start, header)
        ev = []
        seen = {}               # address of a delta time -> (time after it, the delta)
        p0 = tr.p
        t = tr.vlq()
        tr.delta = t
        seen[p0] = (t, t)
        steps = 0
        name = 'track %d' % i
        while steps < 200000 and (max_ticks is None or t <= max_ticks) and (horizon is None or t < horizon):
            steps += 1
            try:
                items = tr.event()
            except (IndexError, KeyError) as e:
                warnings.append('track %d: bad data at %06X (%r)' % (i, tr.p, e))
                break
            stop = False
            for it in items:
                if dump is not None:
                    dump.append('%2d %8d %06X %r' % (i, t, tr.p, it))
                if it[0] == 'note':
                    _, st, k, v, dur = it
                    ev.append((t, 1, bytes([st, k, v])))
                    ev.append((t + max(1, dur), 0, bytes([0x80 | (st & 0x0F), k, 0])))
                elif it[0] == 'midi':
                    ev.append((t, 1, it[1]))
                elif it[0] == 'sysex':
                    ev.append((t, 1, bytes([it[1]]) + vlq_bytes(len(it[2])) + it[2]))
                elif it[0] == 'meta':
                    n, d = it[1], it[2]
                    if n == 0x00:
                        stop = True
                    elif n == 0x01:
                        if d[0] >= 4:
                            conductor.append((t, 1, meta(0x51, struct.pack('>I', 60000000 // d[0])[1:])))
                    elif n == 0x02:
                        tr.chan = d[0]
                    elif n == 0x03:
                        if d[0]:
                            tr.loops.append([d[0], tr.p])
                    elif n == 0x04:
                        if tr.loops:
                            tr.loops[-1][0] -= 1
                            if tr.loops[-1][0]:
                                tr.p = tr.loops[-1][1]
                            else:
                                tr.loops.pop()
                    elif n == 0x05:
                        tr.calls.append(tr.p); tr.p = d
                    elif n == 0x06:
                        if tr.calls:
                            tr.p = tr.calls.pop()
                    elif n == 0x07 and d < header + 2 + 3 * ntr:
                        stop = True     # a jump back to the header (offset 0): never reached in play
                    elif n == 0x07:
                        if not any(j[0] == i for j in first_jump):
                            first_jump.append((i, t))
                        if horizon is not None:
                            tr.p = d
                        elif d in seen:   # back to where the track has been: the song's loop
                            t_start, d_first = seen[d]
                            loop_info.append((i, t_start, t + d_first))
                            ev.append((t_start, 0, meta(0x06, b'loopStart')))
                            ev.append((t + d_first, 2, meta(0x06, b'loopEnd')))
                            stop = True
                        else:
                            tr.p = d
                    elif n == 0x08:
                        ev.append((t, 2, meta(0x06, ('start song %02X' % d[0]).encode())))
                        stop = True
                    else:
                        ev.append((t, 2, meta(0x01, ('driver meta FF %02X %s' % (n, d.hex(' '))).encode())))
            if stop:
                break
            if horizon is not None and t >= horizon:
                break
            # next delta (the driver's AD07): opcodes E0-FF repeat the previous one
            pd = tr.p if not tr.buf else None
            if tr.raw & 0x20:
                d = tr.delta
            else:
                try:
                    d = tr.vlq(); tr.delta = d
                except IndexError:
                    warnings.append('track %d: ran off the end' % i)
                    break
            t += d
            if pd is not None and pd not in seen:
                seen[pd] = (t, d)
        ev.insert(0, (0, 0, meta(0x03, name.encode())))
        tracks.append(ev)
    if horizon is not None:   # cut what lies past the loop's end (notes still sounding are cut there)
        for k, ev in enumerate(tracks):
            tracks[k] = [(min(e[0], horizon), e[1], e[2]) for e in ev if e[0] < horizon or (e[2][0] & 0xF0) == 0x80]
    return ppqn, conductor, tracks, warnings, loop_info, first_jump

def find_loop(loop_info, first_jump):
    """The song's loop: every track jumps back at the same tick J with the same period L."""
    from collections import Counter
    if not loop_info or not first_jump:
        return None
    L = Counter(e - s for _, s, e in loop_info).most_common(1)[0][0]
    J = Counter(t for _, t in first_jump).most_common(1)[0][0]
    return (J - L, J) if J - L >= 0 else None

def song_table(ram):
    dpage = ram[0x1FFFFB] & 0x1F
    D = dpage << 16
    base = struct.unpack('<H', ram[D:D + 2])[0]
    songs = {}
    for n in range(256):
        if ram[D + 6 + (n >> 3)] & (0x80 >> (n & 7)):
            e = ram[D + base + 5 * n:D + base + 5 * n + 5]
            songs[n] = ((e[0] & 0x1F) << 16) + struct.unpack('<H', e[1:3])[0]
    return songs

def read_names(path):
    names = {}
    if not path or not os.path.exists(path):
        return names
    cur = None
    for line in open(path, encoding='utf-8-sig'):
        line = line.strip()
        if line.startswith('[song '):
            cur = int(line[6:8], 16)
        elif line.startswith('['):
            cur = None
        elif cur is not None and line.startswith('en =') and line[4:].strip():
            names[cur] = line[4:].strip()
    return names

def main(argv):
    a = {'image': os.path.join('work', 'sams64_2_program_be.bin'), 'out': os.path.join('work', 'wr_music', 'midi'),
         'names': os.path.join('recomp', 'tracks_sams64_2.ini')}
    flags = set()
    i = 0
    while i < len(argv):
        if argv[i] == '--dump':
            flags.add('dump'); i += 1
        elif argv[i].startswith('--') and i + 1 < len(argv):
            a[argv[i][2:]] = argv[i + 1]; i += 2
        else:
            raise SystemExit(__doc__)
    img = open(a['image'], 'rb').read()
    ram = img[SND_BASE:SND_BASE + 0x200000]
    os.makedirs(a['out'], exist_ok=True)
    names = read_names(a['names'])
    table = song_table(ram)
    want = [int(x, 16) for x in a['songs'].split(',')] if 'songs' in a else sorted(table)
    for n in want:
        dump = [] if 'dump' in flags else None
        ppqn, conductor, tracks, warnings, loops, jumps = decode_song(ram, table[n], None, max_ticks=480 * 2000)
        loop = find_loop(loops, jumps)
        if loop:
            ppqn, conductor, tracks, warnings, _, _ = decode_song(ram, table[n], dump, horizon=loop[1])
            conductor.append((loop[0], 0, meta(0x06, b'loopStart')))
            conductor.append((loop[1], 2, meta(0x06, b'loopEnd')))
            # (the per-track markers from the first pass are not in these tracks)
        elif dump is not None:
            ppqn, conductor, tracks, warnings, loops, jumps = decode_song(ram, table[n], dump, max_ticks=480 * 2000)
        title = names.get(n, '')
        conductor.insert(0, (0, 0, meta(0x03, ('song %02X %s' % (n, title)).strip().encode('utf-8'))))
        chunks = [track_chunk(conductor)] + [track_chunk(t) for t in tracks]
        safe = ''.join(c if c.isalnum() or c in ' -_()' else '_' for c in title).strip()
        fn = os.path.join(a['out'], 'song%02X%s.mid' % (n, (' ' + safe) if safe else ''))
        with open(fn, 'wb') as f:
            f.write(b'MThd' + struct.pack('>IHHH', 6, 1, len(chunks), ppqn) + b''.join(chunks))
        notes = sum(1 for t in tracks for e in t if e[2][0] & 0xF0 == 0x90 and e[1] == 1)
        end = max((e[0] for t in tracks for e in t), default=0)
        print('song %02X: %d tracks, %d notes, %d ticks at %d PPQN%s%s' % (
            n, len(tracks), notes, end, ppqn, (', loop %d-%d' % loop) if loop else ', no loop',
            ('; ' + '; '.join(warnings)) if warnings else ''))
        if dump is not None:
            with open(fn[:-4] + '.txt', 'w') as f:
                f.write('\n'.join(dump))

if __name__ == '__main__':
    main(sys.argv[1:])
