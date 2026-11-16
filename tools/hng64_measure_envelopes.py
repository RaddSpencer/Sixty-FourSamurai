"""Measure the volume envelopes the HNG64 sound driver gives each sample, from logs of the sound chip
(SAMS_L7_LOG, recomp/runtime/l7a1045.cpp), for hng64_music_to_sf2.py. Python standard library only.

Usage: hng64_measure_envelopes.py STATS.json LOG=MIDI[@OFFSET] [...]   (OFFSET: seconds from the log's start to the MIDI's; else voted)
  Reads each log as a stream (they are large) and adds to STATS.json, per sample start address in the
  sound ROM, one entry per key on: [attack s, peak volume, decay s, sustain level (0-1 of the peak), release s].
  - The chip's volume moves toward a target at rate/256 per output sample (reg 4: target, rate; reg 3: volume).
  - Each key on is paired with the note of the decoded MIDI file (hng64_music_to_midi.py) that has the same key
    (from the sample's tuning and the chip's step, hng64_instruments.py), after finding the time offset between
    the two by voting; that note's note-off starts the release. Unpaired key ons are left out.
  - attack: key on to the highest volume in the first 2 s (before the note-off); decay: peak to within 10 %
    of the level at the note-off (the sustain level); release: note-off until below 1 % of the peak.
  Missing values (the voice was taken before the stage ended) are null.
"""
import bisect, json, math, os, struct, sys
from collections import Counter
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import hng64_instruments as hi

RATE = 44100.0

class V:
    __slots__ = ('regs', 'vol', 'target', 'rate', 't', 'note')
    def __init__(self):
        self.regs = [0] * 16
        self.vol = 0.0; self.target = 0; self.rate = 0; self.t = 0
        self.note = None

    def at(self, t):
        dt = t - self.t
        if dt <= 0 or self.vol == self.target:
            return self.vol
        d = dt * self.rate / 256.0
        return min(self.target, self.vol + d) if self.vol < self.target else max(self.target, self.vol - d)

    def settle(self, t):
        self.vol = self.at(t); self.t = t

def finish(n, stats):
    if n.get('off') is None:
        return
    pts = n['pts']
    if len(pts) < 2:
        return
    t0 = n['on']
    rel = n['rel']
    body = [p for p in pts if rel is None or p[0] <= rel]
    if not body:
        return
    early = [p for p in body if p[0] - t0 <= 2 * RATE] or body
    tpk, peak = max(early, key=lambda p: p[1])
    if peak <= 0:
        return
    attack = (tpk - t0) / RATE
    sustain = decay = release = None
    if rel is not None:
        before = [p for p in body if p[0] <= rel]
        lvl = before[-1][1] if before else peak
        sustain = min(1.0, lvl / peak)
        thr = lvl + 0.1 * (peak - lvl)
        after_pk = [p for p in body if p[0] >= tpk]
        hit = next((p for p in after_pk if p[1] <= thr), None)
        decay = (hit[0] - tpk) / RATE if hit else (rel - tpk) / RATE
        tail = [p for p in pts if p[0] >= rel]
        low = next((p for p in tail if p[1] <= 0.01 * peak), None)
        if low:
            release = (low[0] - rel) / RATE
    stats.setdefault('%06X' % n['start'], []).append([round(attack, 4), int(peak), None if decay is None else round(decay, 4),
                                                       None if sustain is None else round(sustain, 3),
                                                       None if release is None else round(release, 4)])

def sample_point(v, t):
    v.note['pts'].append((t, v.at(t)))

def midi_notes(path):
    """(seconds, key, length in seconds) of every note in a format-1 file (ours), following its tempo changes."""
    d = open(path, 'rb').read()
    ntrk, div = struct.unpack('>HH', d[10:14])
    i = 14; tempos = []; ev = []
    for _ in range(ntrk):
        n = struct.unpack('>I', d[i + 4:i + 8])[0]; j = i + 8; end = j + n; t = 0
        while j < end:
            v = 0
            while True:
                b = d[j]; j += 1; v = (v << 7) | (b & 0x7F)
                if not b & 0x80:
                    break
            t += v; st = d[j]
            if st == 0xFF:
                kind = d[j + 1]; ln = d[j + 2]
                if kind == 0x51:
                    tempos.append((t, int.from_bytes(d[j + 3:j + 6], 'big')))
                j += 3 + ln; continue
            if st == 0xF0:
                ln = d[j + 1]; j += 2 + ln; continue
            nb = 1 if st & 0xF0 in (0xC0, 0xD0) else 2
            ev.append((t, st, d[j + 1:j + 1 + nb])); j += 1 + nb
        i = end
    tempos = sorted(tempos) or [(0, 500000)]
    marks = []            # (tick, seconds at that tick, seconds per tick from there)
    s = 0.0; last_t, last_us = 0, tempos[0][1] if tempos[0][0] == 0 else 500000
    for tt, us in tempos:
        s += (tt - last_t) * last_us / 1e6 / div
        marks.append((tt, s, us / 1e6 / div)); last_t, last_us = tt, us
    if marks[0][0] != 0:
        marks.insert(0, (0, 0.0, 500000 / 1e6 / div))
    mt = [m[0] for m in marks]
    def secs(t):
        m = marks[bisect.bisect_right(mt, t) - 1]
        return m[1] + (t - m[0]) * m[2]
    ons = {}; notes = []
    for t, st, b in sorted(ev, key=lambda e: e[0]):
        c = st & 15
        if st & 0xF0 == 0x90 and b[1]:
            ons.setdefault((c, b[0]), []).append(t)
        elif st & 0xF0 == 0x80 or (st & 0xF0 == 0x90 and not b[1]):
            l = ons.get((c, b[0]))
            if l:
                t0 = l.pop(0); notes.append((secs(t0), b[0], secs(t) - secs(t0)))
    return sorted(notes)

def run(path, stats, midi=None, waves=None, fixed_offset=None):
    notes = midi_notes(midi) if midi else []
    by_key = {}
    for t, k, ln in notes:
        by_key.setdefault(k, []).append((t, ln))
    for k in by_key:
        by_key[k].sort()
    offset = [fixed_offset]
    pending = []

    def key_of(start, step):
        """The MIDI keys that could have played this sample at this step (one per zone transposition)."""
        ws = waves.get(start) if waves else None
        if not ws or not step:
            return None
        w, shifts = ws
        k = 60 - w['pitch_offset'] + 12 * math.log2(step / 4096.0)
        return sorted({int(round(k - s)) for s in shifts})

    def pair(tsec, keys):
        if offset[0] is None:
            return None
        x = tsec - offset[0]
        best = None
        for key in keys:
            l = by_key.get(key, [])
            i = bisect.bisect_left(l, (x - 0.05, -1))
            for t, ln in l[i:i + 4]:
                if abs(t - x) <= 0.05 and (best is None or abs(t - x) < abs(best[0] - x)):
                    best = (t, ln)
        return None if best is None else best[0] + best[1] + offset[0]

    vs = [V() for _ in range(32)]
    step = int(RATE * 0.005)
    last = 0
    with open(path) as f:
        for line in f:
            p = line.split()
            if len(p) < 3:
                continue
            t = int(p[0])
            if t - last >= step:      # sample every sounding voice's volume every 5 ms
                for v in vs:
                    if v.note is not None:
                        tt = v.note['pts'][-1][0] + step
                        while tt <= t:
                            if v.note['off'] is not None and v.note['rel'] is None and tt >= v.note['off']:
                                v.note['rel'] = v.note['off']
                            sample_point(v, tt)
                            if v.note['rel'] is not None and v.at(tt) <= 0:
                                finish(v.note, stats); v.note = None
                                break
                            tt += step
                last = t
            k = p[1]
            if k == 'W':
                reg, ch, val = int(p[2], 16), int(p[3]), int(p[4], 16)
                v = vs[ch]
                v.regs[reg] = val
                if reg == 3:
                    v.settle(t); v.vol = float((val >> 16) & 0xFFFF)
                elif reg == 4:
                    v.settle(t); v.target = (val >> 16) & 0xFFFF; v.rate = val & 0xFFFF
                    pass
                if v.note is not None and reg in (3, 4):
                    sample_point(v, t)
            elif k == 'K':
                v = vs[int(p[2])]
                if v.note is not None:
                    finish(v.note, stats)
                v.settle(t)
                start = (v.regs[0] >> 12) & 0xFFFFFF
                key = key_of(start, v.regs[1] & 0xFFFF)
                v.note = {'on': t, 'start': start, 'rel': None, 'pts': [(t, v.vol)], 'off': None}
                if notes and key is not None:
                    if offset[0] is None:
                        pending.append((t / RATE, key))
                        if len(pending) >= 40:   # vote: the most common difference between same-key onsets
                            votes = Counter()
                            for tc, kcs in pending:
                                for kc in kcs:
                                    for tm, _ in by_key.get(kc, []):
                                        if -1 < tc - tm < 60:
                                            votes[round(tc - tm, 2)] += 1
                            if votes:
                                offset[0] = votes.most_common(1)[0][0]
                                print('  offset %.2f s' % offset[0])
                    off = pair(t / RATE, key)
                    if off is not None:
                        v.note['off'] = int(off * RATE)
            elif k == 'O':
                v = vs[int(p[2])]
                if v.note is not None:
                    sample_point(v, t)
                    finish(v.note, stats); v.note = None

def main(argv):
    if len(argv) < 2:
        raise SystemExit(__doc__)
    out = argv[0]
    stats = json.load(open(out)) if os.path.exists(out) else {}
    ram = hi.load_ram(os.path.join('work', 'sams64_2_program_be.bin'))
    waves = {}
    for pt in hi.patches(ram)[1].values():
        for z in pt['zones']:
            for w in z['layers']:
                waves.setdefault(w['start'], (w, set()))[1].add(z['transpose'] + z['tune'])
    for spec in argv[1:]:
        path, _, midi = spec.partition("="); midi, _, off = midi.partition("@")
        run(path, stats, midi or None, waves, float(off) if off else None)
    with open(out, 'w') as f:
        json.dump(stats, f)
    print('%s: %d samples, %d notes' % (out, len(stats), sum(len(v) for v in stats.values())))

if __name__ == '__main__':
    main(sys.argv[1:])
