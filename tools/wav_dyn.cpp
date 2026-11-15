// Loudness and tone statistics of two recordings of the same song (a hardware recording and the recomp's
// --wav), for "the dynamics sound off" questions. No libraries.
//   clang++ -O2 tools/wav_dyn.cpp -o work/wav_dyn.exe -static
//   wav_dyn hardware.wav recomp.wav [seconds=120]
// Both are mixed to mono, the leading silence is skipped, the loudness envelopes (50 ms RMS) are lined up
// by cross-correlation, and both are normalised to the same overall RMS. Then, side by side:
//   - loudness percentiles in dB (p5 .. p99) and their spread: dynamic range
//   - crest factor (peak / RMS over 50 ms windows): how spiky the waveform is
//   - energy per octave band (FFT, 4096 points): tone
//   - the envelope's mean fall rate after peaks (dB per 100 ms): how notes decay
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

struct Wav { int rate = 0; std::vector<float> x; };

static Wav read_wav(const char* path) {
    Wav w;
    FILE* f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "can't open %s\n", path); exit(1); }
    std::vector<uint8_t> d;
    uint8_t buf[65536]; size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) d.insert(d.end(), buf, buf + n);
    fclose(f);
    size_t pos = 12; int ch = 2, bits = 16;
    while (pos + 8 <= d.size()) {
        uint32_t len; memcpy(&len, &d[pos + 4], 4);
        if (!memcmp(&d[pos], "fmt ", 4)) { ch = d[pos + 10] | d[pos + 11] << 8; w.rate = (int)(d[pos + 12] | d[pos + 13] << 8 | d[pos + 14] << 16); bits = d[pos + 22]; }
        if (!memcmp(&d[pos], "data", 4)) {
            if (bits != 16) { fprintf(stderr, "%s: 16-bit only\n", path); exit(1); }
            const size_t frames = std::min<size_t>(len, d.size() - pos - 8) / (2 * ch);
            const int16_t* s = (const int16_t*)&d[pos + 8];
            w.x.resize(frames);
            for (size_t i = 0; i < frames; i++) { float a = 0; for (int c = 0; c < ch; c++) a += s[i * ch + c]; w.x[i] = a / ch / 32768.0f; }
            break;
        }
        pos += 8 + len + (len & 1);
    }
    return w;
}

static void resample_to(Wav& w, int rate) {   // linear, only used when the rates differ
    if (w.rate == rate) return;
    std::vector<float> y((size_t)((double)w.x.size() * rate / w.rate));
    for (size_t i = 0; i < y.size(); i++) {
        const double p = (double)i * w.rate / rate; const size_t a = (size_t)p; const double t = p - a;
        y[i] = (float)(w.x[a] * (1 - t) + (a + 1 < w.x.size() ? w.x[a + 1] : 0) * t);
    }
    w.x.swap(y); w.rate = rate;
}

static std::vector<double> env_db(const std::vector<float>& x, size_t win) {
    std::vector<double> e;
    for (size_t i = 0; i + win <= x.size(); i += win) {
        double s = 0; for (size_t j = 0; j < win; j++) s += (double)x[i + j] * x[i + j];
        e.push_back(10 * std::log10(s / win + 1e-12));
    }
    return e;
}

static void fft(std::vector<std::complex<double>>& a) {
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; i++) { size_t bit = n >> 1; for (; j & bit; bit >>= 1) j ^= bit; j ^= bit; if (i < j) std::swap(a[i], a[j]); }
    for (size_t len = 2; len <= n; len <<= 1) {
        const double ang = -2 * M_PI / len; const std::complex<double> wl(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < n; i += len) { std::complex<double> w(1); for (size_t j = 0; j < len / 2; j++) { auto u = a[i + j], v = a[i + j + len / 2] * w; a[i + j] = u + v; a[i + j + len / 2] = u - v; w *= wl; } }
    }
}

struct Stats { double pct[7]; double crest; double bands[10]; double fall; };

static Stats stats(const std::vector<float>& x, int rate) {
    Stats s{};
    const size_t win = (size_t)rate / 20;
    std::vector<double> e = env_db(x, win), sorted;
    for (double v : e) if (v > -70) sorted.push_back(v);   // ignore digital silence
    std::sort(sorted.begin(), sorted.end());
    const double ps[7] = {5, 10, 25, 50, 75, 95, 99};
    for (int i = 0; i < 7; i++) s.pct[i] = sorted.empty() ? 0 : sorted[(size_t)(ps[i] / 100 * (sorted.size() - 1))];
    double crest = 0; int nc = 0;
    for (size_t i = 0; i + win <= x.size(); i += win) {
        double pk = 0, ss = 0; for (size_t j = 0; j < win; j++) { pk = std::max(pk, (double)std::fabs(x[i + j])); ss += (double)x[i + j] * x[i + j]; }
        const double r = std::sqrt(ss / win); if (r > 1e-3) { crest += 20 * std::log10(pk / r); nc++; }
    }
    s.crest = nc ? crest / nc : 0;
    // octave bands from 31 Hz to 16 kHz, averaged power spectrum
    const size_t N = 4096; std::vector<double> pw(N / 2, 0); int frames = 0;
    for (size_t i = 0; i + N <= x.size(); i += N) {
        std::vector<std::complex<double>> a(N);
        for (size_t j = 0; j < N; j++) a[j] = x[i + j] * (0.5 - 0.5 * std::cos(2 * M_PI * j / N));
        fft(a); for (size_t k = 0; k < N / 2; k++) pw[k] += std::norm(a[k]); frames++;
    }
    double total = 0; for (double v : pw) total += v;
    for (int b = 0; b < 10; b++) {
        const double lo = 31.25 * std::pow(2, b), hi = lo * 2; double sum = 0;
        for (size_t k = 0; k < N / 2; k++) { const double fq = (double)k * rate / N; if (fq >= lo && fq < hi) sum += pw[k]; }
        s.bands[b] = 10 * std::log10(sum / total + 1e-15);
    }
    // decay: from each local peak of the 10 ms envelope, the drop over the next 100 ms
    std::vector<double> e10 = env_db(x, (size_t)rate / 100); double fall = 0; int nf = 0;
    for (size_t i = 1; i + 11 < e10.size(); i++)
        if (e10[i] > e10[i - 1] && e10[i] >= e10[i + 1] && e10[i] > -40 && e10[i] - e10[i - 1] > 3) { fall += e10[i] - e10[i + 10]; nf++; }
    s.fall = nf ? fall / nf : 0;
    return s;
}

int main(int argc, char** argv) {
    if (argc < 3) { fprintf(stderr, "usage: wav_dyn hardware.wav recomp.wav [seconds]\n"); return 2; }
    const double secs = argc > 3 ? atof(argv[3]) : 120;
    Wav a = read_wav(argv[1]), b = read_wav(argv[2]);
    resample_to(b, a.rate);
    auto trim = [&](Wav& w) {
        size_t i = 0; while (i < w.x.size() && std::fabs(w.x[i]) < 0.003f) i++;
        w.x.erase(w.x.begin(), w.x.begin() + i);
    };
    trim(a); trim(b);
    // line up: 50 ms envelopes, best lag within +-5 s
    const size_t win = (size_t)a.rate / 20;
    std::vector<double> ea = env_db(a.x, win), eb = env_db(b.x, win);
    int best = 0; double bestc = -1e18;
    for (int lag = -100; lag <= 100; lag++) {
        double c = 0; int n = 0;
        for (size_t i = 0; i < std::min<size_t>(ea.size(), 1200); i++) { const long j = (long)i + lag; if (j >= 0 && j < (long)eb.size()) { c += (ea[i] + 60) * (eb[j] + 60); n++; } }
        if (n && c / n > bestc) { bestc = c / n; best = lag; }
    }
    if (best > 0) b.x.erase(b.x.begin(), b.x.begin() + std::min(b.x.size(), best * win));
    else a.x.erase(a.x.begin(), a.x.begin() + std::min(a.x.size(), (size_t)(-best) * win));
    const size_t n = std::min({a.x.size(), b.x.size(), (size_t)(secs * a.rate)});
    a.x.resize(n); b.x.resize(n);
    // same overall loudness
    auto rms = [](const std::vector<float>& x) { double s = 0; for (float v : x) s += (double)v * v; return std::sqrt(s / x.size()); };
    const double ra = rms(a.x), rb = rms(b.x);
    for (float& v : b.x) v = (float)(v * ra / rb);
    // envelope correlation after lining up
    ea = env_db(a.x, win); eb = env_db(b.x, win);
    double ma = 0, mb = 0; for (size_t i = 0; i < ea.size(); i++) { ma += ea[i]; mb += eb[i]; } ma /= ea.size(); mb /= eb.size();
    double sab = 0, saa = 0, sbb = 0; for (size_t i = 0; i < ea.size(); i++) { sab += (ea[i] - ma) * (eb[i] - mb); saa += (ea[i] - ma) * (ea[i] - ma); sbb += (eb[i] - mb) * (eb[i] - mb); }
    printf("lined up at %+.2f s (recomp later if +), envelope correlation %.2f, %.0f s compared, recomp gain %+.1f dB to match\n",
           best * 0.05, sab / std::sqrt(saa * sbb), n / (double)a.rate, 20 * std::log10(ra / rb));
    const Stats sa = stats(a.x, a.rate), sb = stats(b.x, a.rate);
    printf("%-26s %9s %9s\n", "", "hardware", "recomp");
    const char* pn[7] = {"loudness p5 (dB)", "loudness p10", "loudness p25", "loudness p50", "loudness p75", "loudness p95", "loudness p99"};
    for (int i = 0; i < 7; i++) printf("%-26s %9.1f %9.1f\n", pn[i], sa.pct[i], sb.pct[i]);
    printf("%-26s %9.1f %9.1f\n", "spread p95-p10 (dB)", sa.pct[5] - sa.pct[1], sb.pct[5] - sb.pct[1]);
    printf("%-26s %9.1f %9.1f\n", "crest factor (dB)", sa.crest, sb.crest);
    printf("%-26s %9.1f %9.1f\n", "fall 100 ms after peaks", sa.fall, sb.fall);
    for (int b2 = 0; b2 < 10; b2++) {
        char l[40]; snprintf(l, sizeof l, "band %5.0f Hz (dB of total)", 31.25 * std::pow(2, b2) * 1.414);
        printf("%-26s %9.1f %9.1f\n", l, sa.bands[b2], sb.bands[b2]);
    }
    return 0;
}
