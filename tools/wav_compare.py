"""Compare two recordings of the same stretch of a game (e.g. the recomp's --wav and MAME's -wavwrite).

Usage: wav_compare.py a.wav b.wav [step_seconds=0.25]
Any channel count and sample rate (16-bit PCM); each is mixed to mono. Prints:
  - the time offset that best lines up the two loudness envelopes, and how well they agree then;
  - per-second loudness (RMS) and brightness (zero-crossing rate, a rough stand-in for pitch / tone)
    side by side, after the offset.
No extra Python packages. The recordings are game audio: keep them under work/ (git-ignored).
"""
import math, struct, sys

def read(path):
    d = open(path, 'rb').read()
    pos, fmt, data = 12, None, None
    while pos + 8 <= len(d):
        kind, n = d[pos:pos + 4], struct.unpack('<I', d[pos + 4:pos + 8])[0]
        body = d[pos + 8:pos + 8 + n]
        if kind == b'fmt ': fmt = struct.unpack('<HHIIHH', body[:16])
        elif kind == b'data': data = body
        pos += 8 + n + (n & 1)
    tag, ch, rate, _br, _blk, bits = fmt
    if tag != 1 or bits != 16: sys.exit('%s: only 16-bit PCM' % path)
    s = struct.unpack('<%dh' % (len(data) // 2), data[:len(data) // 2 * 2])
    mono = [sum(s[i:i + ch]) / ch for i in range(0, len(s) - ch + 1, ch)]
    return rate, mono

def envelope(rate, x, step):
    n = int(rate * step)
    rms, zcr = [], []
    for i in range(0, len(x) - n + 1, n):
        seg = x[i:i + n]
        rms.append(math.sqrt(sum(v * v for v in seg) / n))
        zcr.append(sum(1 for a, b in zip(seg, seg[1:]) if (a < 0) != (b < 0)) / step)
    return rms, zcr

def corr(a, b):
    n = min(len(a), len(b))
    if n < 8: return -1
    a, b = a[:n], b[:n]
    ma, mb = sum(a) / n, sum(b) / n
    sa = math.sqrt(sum((v - ma) ** 2 for v in a)); sb = math.sqrt(sum((v - mb) ** 2 for v in b))
    return sum((x - ma) * (y - mb) for x, y in zip(a, b)) / (sa * sb) if sa and sb else -1

fa, fb = sys.argv[1], sys.argv[2]
step = float(sys.argv[3]) if len(sys.argv) > 3 else 0.25
ra, xa = read(fa); rb, xb = read(fb)
ea, za = envelope(ra, xa, step); eb, zb = envelope(rb, xb, step)
print('%s: %d Hz, %.1f s | %s: %d Hz, %.1f s' % (fa, ra, len(xa) / ra, fb, rb, len(xb) / rb))
best = max(range(-len(eb) // 2, len(ea) // 2), key=lambda k: corr(ea[k:], eb) if k >= 0 else corr(ea, eb[-k:]))
c = corr(ea[best:], eb) if best >= 0 else corr(ea, eb[-best:])
print('best offset: %+.2f s (b starts that much later in a), loudness correlation %.3f' % (best * step, c))
ea2, za2, eb2, zb2 = (ea[best:], za[best:], eb, zb) if best >= 0 else (ea, za, eb[-best:], zb[-best:])
per = max(1, int(round(1 / step)))
print('   t(a)    rms a    rms b   ratio    zcr a    zcr b')
for i in range(0, min(len(ea2), len(eb2)) - per + 1, per):
    a = sum(ea2[i:i + per]) / per; b = sum(eb2[i:i + per]) / per
    z1 = sum(za2[i:i + per]) / per; z2 = sum(zb2[i:i + per]) / per
    t = (i + max(best, 0)) * step
    print('%6.1fs %8.0f %8.0f %7s %8.0f %8.0f' % (t, a, b, ('%.2f' % (a / b)) if b > 50 else '-', z1, z2))
