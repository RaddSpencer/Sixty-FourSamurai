"""Build a SoundFont 2 from the instrument tables of SNK's HNG64 sound driver (Warriors Rage), to play the
MIDI files from hng64_music_to_midi.py. Python standard library only.

Usage: hng64_music_to_sf2.py --sound-rom C:\\dev\\hng64\\sams64_2.zip [--image work/sams64_2_program_be.bin]
                             [--out work/wr_music/sams64_2.sf2] [--banks 14] [--release 0.3]

Every patch (bank / program) of the driver becomes a preset at the same bank / program; bank 14 (the one the
songs use) is also offered as bank 128, where most players look for the drums of channel 10. Each key zone of
a patch, and each of its up to four layers, becomes an instrument zone with that key range. Each wave record
becomes a sample: cut from the sound ROM at its first sample and end, decoded from the chip's 8-bit format,
looping over its last loop-length samples; root key and tuning from the record (see hng64_instruments.py).
Volume envelopes: measured from the chip (hng64_measure_envelopes.py; --envelopes, default envelopes.json next
to the output): the median attack, decay, sustain and release of each sample; a sample no song played gets its
patch's median; without measurements, a plain sustain and a release of --release seconds.
Not modelled: the driver's filter envelopes, per-zone volume / pan / tuning and its velocity curve.
Game audio is game content: keep the output under work/ (git-ignored).
"""
import bisect, json, math, os, statistics, struct, sys, zipfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import hng64_instruments as hi

SOUND = [('005sd01a.77', 0x000000), ('005sd02a.78', 0x400000), ('005sd03a.79', 0x800000), ('005sd04a.80', 0xC00000)]

def load_sound_rom(path):
    rom = bytearray(0x1000000)
    z = zipfile.ZipFile(path)
    for name, off in SOUND:
        d = z.read(name)
        rom[off:off + len(d)] = d
    return rom

DECODE = []
for b in range(256):
    m = (b >> 2) - (0x40 if b & 0x80 else 0)
    DECODE.append(max(-32768, min(32767, (m * (1 << (4 + 2 * (~b & 3)))) >> 1)))
DEC_LO = bytes(v & 0xFF for v in DECODE)
DEC_HI = bytes((v >> 8) & 0xFF for v in DECODE)

def decode(rom, start, end):
    """8-bit non-linear ROM samples (l7a1045.cpp read_sample) to 16-bit little-endian, halved (17-bit range)."""
    src = bytes(rom[start:end])
    out = bytearray(2 * len(src))
    out[0::2] = src.translate(DEC_LO)
    out[1::2] = src.translate(DEC_HI)
    return out

def load_envelopes(path):
    """Median (attack s, decay s, sustain level 0-1, release s) per sample start, from
    hng64_measure_envelopes.py's file (none if it isn't there)."""
    if not path or not os.path.exists(path):
        print('no envelope measurements (%s): plain sustain and release' % path)
        return {}
    out = {}
    for k, v in json.load(open(path)).items():
        cols = [[x[i] for x in v if x[i] is not None] for i in (0, 2, 3, 4)]
        if not cols[0]:
            continue
        med = [statistics.median(c) if c else None for c in cols]
        out[int(k, 16)] = (med[0], med[1] if med[1] is not None else 20.0,
                           med[2] if med[2] is not None else 1.0, med[3] if med[3] is not None else 0.3)
    print('envelopes measured for %d samples' % len(out))
    return out

def timecents(sec):
    return max(-12000, min(8000, int(round(1200 * math.log2(max(0.001, sec))))))

def sf2_envelope(attack, decay, sustain, release):
    """SF2 volume envelope generators from measured values. SF2 decay and release are the times a full 100 dB
    fall would take (the level falls linearly in dB); ours are the times to reach the sustain level (within
    10 %) and to fall from it to 1 % of the peak."""
    s = max(0.001, min(1.0, sustain))
    reached = s + 0.1 * (1 - s)
    drop = -20 * math.log10(reached)
    dec = decay * 100 / drop if drop > 0.05 else 20.0
    rdrop = -20 * math.log10(0.01 / s) if s > 0.01 else 0
    rel = release * 100 / rdrop if rdrop > 1 else release
    return [(34, timecents(attack)), (36, timecents(min(dec, 100.0))),
            (37, int(min(1440, round(200 * math.log10(1 / s))))), (38, timecents(min(rel, 30.0)))]

def chunk(cid, data):
    if len(data) & 1:
        data += b'\0'
    return cid + struct.pack('<I', len(data)) + data

def name20(s):
    return s.encode('ascii', 'replace')[:19].ljust(20, b'\0')

def gen(op, amount):
    return struct.pack('<Hh', op, amount) if amount < 0 else struct.pack('<HH', op, amount)

def main(argv):
    a = {'image': os.path.join('work', 'sams64_2_program_be.bin'), 'out': os.path.join('work', 'wr_music', 'sams64_2.sf2'),
         'release': '0.3'}
    i = 0
    while i < len(argv):
        if argv[i].startswith('--') and i + 1 < len(argv):
            a[argv[i][2:]] = argv[i + 1]; i += 2
        else:
            raise SystemExit(__doc__)
    if 'sound-rom' not in a:
        raise SystemExit(__doc__)
    rom = load_sound_rom(a['sound-rom'])
    ram = hi.load_ram(a['image'])
    nb, pats = hi.patches(ram)
    if 'banks' in a:
        keep = {int(x) for x in a['banks'].split(',')}
        pats = {k: v for k, v in pats.items() if k[0] in keep}
    release = int(round(1200 * math.log2(max(0.001, float(a['release'])))))
    env = load_envelopes(a.get('envelopes', os.path.join(os.path.dirname(a['out']), 'envelopes.json')))

    # Sample data: wave records share and overlap stretches of the ROM; store each merged stretch once
    # (followed by the 46 zero samples SF2 asks for) and point the sample headers into it.
    ranges = sorted({(w['start'], w['end']) for pt in pats.values() for z in pt['zones'] for w in z['layers']
                     if w['start'] < w['end'] and w['end'] - w['start'] <= 0x400000})
    merged = []
    for s0, s1 in ranges:
        if merged and s0 <= merged[-1][1]:
            merged[-1][1] = max(merged[-1][1], s1)
        else:
            merged.append([s0, s1])
    smpl = bytearray()
    where = []            # (rom start, smpl index)
    for s0, s1 in merged:
        where.append((s0, len(smpl) // 2))
        smpl += decode(rom, s0, s1) + b'\0' * 92
    starts = [w[0] for w in where]
    def at(rom_addr):
        k = bisect.bisect_right(starts, rom_addr) - 1
        return where[k][1] + (rom_addr - where[k][0])
    shdr = bytearray(); sh_index = {}
    inst = bytearray(); ibag = bytearray(); igen = bytearray()
    phdr = bytearray(); pbag = bytearray(); pgen = bytearray()
    n_ibag = n_igen = n_pbag = n_pgen = 0
    n_inst = 0
    presets = []
    for (b, p), pt in sorted(pats.items()):
        zones = []
        # this patch's measured envelopes, for its samples no song played
        pmeas = [env[w['start']] for z in pt['zones'] for w in z['layers'] if w['start'] in env]
        pdefault = tuple(statistics.median(m[i] for m in pmeas) for i in range(4)) if pmeas else None
        for z in pt['zones']:
            for w in z['layers']:
                if w['end'] <= w['start'] or w['end'] - w['start'] > 0x400000:
                    continue
                e = env.get(w['start'], pdefault)
                key = (w['start'], w['end'], w['loop'], w['root'], w['fine'], w['flags'])
                if key not in sh_index:
                    s0 = at(w['start']); s1 = s0 + (w['end'] - w['start'])
                    ls, le = (s1 - w['loop'], s1) if w['loop'] else (s0, s1)
                    x = 60 - w['pitch_offset']          # the key that plays the sample at its own speed
                    root = max(0, min(127, int(round(x))))
                    corr = int(round((root - x) * 100))
                    corr = max(-99, min(99, corr))
                    sh_index[key] = len(shdr) // 46
                    shdr += name20('W%06X_%02X' % (w['addr'], w['root'])) + struct.pack(
                        '<IIIIIBbHH', s0, s1, ls, le, 44100, root, corr, 0, 1)
                zones.append((z['lo'], min(127, z['hi']), sh_index[key], 1 if w['loop'] else 0, e,
                              z['transpose'], int(round(z['tune'] * 100))))
        if not zones:
            continue
        inst += name20('b%d p%d' % (b, p)) + struct.pack('<H', n_ibag)
        for lo, hi_, sid, loop, e, coarse, fine in zones:
            ibag += struct.pack('<HH', n_igen, 0)
            g = gen(43, lo | (hi_ << 8))
            if coarse:
                g += gen(51, coarse)
            if fine:
                g += gen(52, max(-99, min(99, fine)))
            if e:
                g += b''.join(gen(op, v) for op, v in sf2_envelope(*e))
            else:
                g += gen(38, release)
            g += gen(54, loop) + gen(53, sid)
            igen += g; n_igen += len(g) // 4; n_ibag += 1
        presets.append((b, p, n_inst))
        if b == 14:
            presets.append((128, p, n_inst))
        n_inst += 1
    presets.sort()
    for b, p, ins in presets:
        phdr += name20('bank %d prog %d' % (b, p)) + struct.pack('<HHHIII', p, b, n_pbag, 0, 0, 0)
        pbag += struct.pack('<HH', n_pgen, 0)
        pgen += gen(41, ins); n_pgen += 1; n_pbag += 1
    shdr += name20('EOS') + struct.pack('<IIIIIBbHH', 0, 0, 0, 0, 0, 0, 0, 0, 0)
    inst += name20('EOI') + struct.pack('<H', n_ibag)
    ibag += struct.pack('<HH', n_igen, 0); igen += struct.pack('<HH', 0, 0)
    phdr += name20('EOP') + struct.pack('<HHHIII', 0, 0, n_pbag, 0, 0, 0)
    pbag += struct.pack('<HH', n_pgen, 0); pgen += struct.pack('<HH', 0, 0)
    lst = lambda kind, data: chunk(b'LIST', kind + data)
    info = lst(b'INFO', chunk(b'ifil', struct.pack('<HH', 2, 1)) + chunk(b'isng', b'EMU8000\0')
               + chunk(b'INAM', b'Warriors Rage (HNG64 driver instruments)\0'))
    sdta = lst(b'sdta', chunk(b'smpl', bytes(smpl)))
    pdta = lst(b'pdta', chunk(b'phdr', bytes(phdr)) + chunk(b'pbag', bytes(pbag)) + chunk(b'pmod', b'\0' * 10)
               + chunk(b'pgen', bytes(pgen)) + chunk(b'inst', bytes(inst)) + chunk(b'ibag', bytes(ibag))
               + chunk(b'imod', b'\0' * 10) + chunk(b'igen', bytes(igen)) + chunk(b'shdr', bytes(shdr)))
    body = b'sfbk' + info + sdta + pdta
    os.makedirs(os.path.dirname(a['out']) or '.', exist_ok=True)
    with open(a['out'], 'wb') as f:
        f.write(b'RIFF' + struct.pack('<I', len(body)) + body)
    print('%s: %d presets, %d instruments, %d sample headers, %.1f MB of sample data' % (
        a['out'], len(presets), n_inst, len(sh_index), len(smpl) / 1e6))

if __name__ == '__main__':
    main(sys.argv[1:])
