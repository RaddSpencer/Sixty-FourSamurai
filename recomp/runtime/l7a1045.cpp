// L7A1045 L6028 DSP-A. Port of MAME src/devices/sound/l7a1045_l6028_dsp_a.cpp
// (BSD-3-Clause, copyright-holders R. Belmont, O. Galibert). See the MAME file for the
// register documentation; names here match it.
#include "l7a1045.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace {

constexpr int L6028_Start = 0, L6028_End = 1, L6028_Loop_Start = 2, L6028_Volume_Env = 3,
              L6028_Volume_Env_Target = 4, L6028_Filter_Env = 5, L6028_Filter_Env_Target = 6,
              L6028_Mixer_Params = 7;
constexpr int CONTROL_DMA_START = 6, CONTROL_KEY_ON = 8;

// Windowed sinc interpolator coefficients (MAME: textbook values, 8 taps, 4096 phases).
const std::array<std::array<int32_t, 8>, 0x1000>& coefficients() {
    static const auto table = [] {
        std::array<std::array<int32_t, 8>, 0x1000> result{};
        const double pi = 3.14159265358979323846;
        result[0][3] = 1 << 30;
        for (int phase = 1; phase <= 0x800; phase++) {
            std::array<double, 8> weights;
            double total = 0;
            for (int tap = 0; tap < 8; tap++) {
                const double x = pi * (double(phase) / 0x1000 - (tap - 3));
                weights[tap] = (std::sin(x) / x) * (1.0 + std::cos(x / 4.0)) / 2.0;
                total += weights[tap];
            }
            int32_t residual = 1 << 30;
            for (int tap = 0; tap < 8; tap++) {
                result[phase][tap] = (phase == 0x800 && tap >= 4) ? result[phase][7 - tap]
                                                                  : int32_t(std::lround(weights[tap] * (1 << 30) / total));
                residual -= result[phase][tap];
            }
            if (phase == 0x800) { result[phase][3] += residual / 2; result[phase][4] += residual / 2; }
            else {
                result[phase][3] += residual;
                for (int tap = 0; tap < 8; tap++) result[0x1000 - phase][7 - tap] = result[phase][tap];
            }
        }
        return result;
    }();
    return table;
}

// ---- Experiments (env, all off by default): how the real chip's volume and output may differ from MAME's
// linear model. NOTES.md, "Music dynamics".
//   SAMS_L7_VOL=R     envelope volume is logarithmic over R dB (0xFFFF = 0 dB, each step R/65535 dB)
//   SAMS_L7_PAN=R     the 8-bit left/right volumes likewise, over R dB (0xFF = 0 dB, 0 = off)
//   SAMS_L7_LPF=Hz    two-pole low-pass on the chip's stereo output
//   SAMS_L7_ENVRATE=k volume envelopes run k times as fast
//   SAMS_L7_ENVSTATS  print a histogram of the envelope targets and pans the game writes, at exit
struct Exp {
    double vol_db = 0, pan_db = 0, lpf = 0, envrate = 1;
    bool stats = false;
    std::array<double, 65536> vol_curve{};
    std::array<double, 256> pan_curve{};
    Exp() {
        if (const char* e = getenv("SAMS_L7_VOL")) vol_db = atof(e);
        if (const char* e = getenv("SAMS_L7_PAN")) pan_db = atof(e);
        if (const char* e = getenv("SAMS_L7_LPF")) lpf = atof(e);
        if (const char* e = getenv("SAMS_L7_ENVRATE")) envrate = atof(e);
        stats = getenv("SAMS_L7_ENVSTATS") != nullptr;
        for (int v = 0; v < 65536; v++)
            vol_curve[v] = vol_db > 0 ? (v ? std::pow(10.0, (v / 65535.0 - 1.0) * vol_db / 20.0) : 0.0) : v / 65536.0;
        for (int v = 0; v < 256; v++)
            pan_curve[v] = pan_db > 0 ? (v ? std::pow(10.0, (v / 255.0 - 1.0) * pan_db / 20.0) : 0.0) : v / 256.0;
    }
};
const Exp& exp_cfg() { static const Exp e; return e; }
struct EnvStats {
    std::array<uint64_t, 17> target{}, pan{};
    ~EnvStats() {
        if (!exp_cfg().stats) return;
        fprintf(stderr, "[l7] envelope targets written, by top 4 bits (0..F, then 0x0000 exactly):\n[l7]");
        for (int i = 0; i < 17; i++) fprintf(stderr, " %llu", (unsigned long long)target[i]);
        fprintf(stderr, "\n[l7] pans written, by top 4 bits:\n[l7]");
        for (int i = 0; i < 16; i++) fprintf(stderr, " %llu", (unsigned long long)pan[i]);
        fprintf(stderr, "\n");
    }
};
EnvStats g_envstats;

// Diagnostics (env SAMS_L7_LOG=file): a text log of everything the sound driver tells the chip, timed in
// output samples (44,100 a second), for measuring the sound driver's envelopes (tools/hng64_measure_envelopes.py):
//   <t> W <reg> <voice> <48-bit register, hex>   after each register write
//   <t> K <voice>                                key on
//   <t> O <voice>                                key off (volume register cleared)
// SAMS_L7_LOG_FROM=t starts it at that sample (e.g. once a jukebox song has been requested).
FILE* l7_log() {
    static FILE* f = [] { const char* p = getenv("SAMS_L7_LOG"); return p && *p ? fopen(p, "w") : (FILE*)nullptr; }();
    return f;
}
uint64_t l7_log_from() { static const uint64_t v = getenv("SAMS_L7_LOG_FROM") ? strtoull(getenv("SAMS_L7_LOG_FROM"), nullptr, 10) : 0; return v; }

} // namespace

void L7A1045::init(std::vector<uint8_t> sample_rom) {
    m_rom = std::move(sample_rom);
    m_ram.assign(0x20000, 0);
    coefficients();
    reset();
}

void L7A1045::reset() {
    m_key = 0;
    for (auto& v : m_voice) v.history_count = 0;
}

// MAME dsp_ram_map: 128 KB of RAM at 0, everything above reads as 0 (spurious reads).
uint16_t L7A1045::ram_word(uint32_t a) const {
    a &= 0x1ffffff;
    if (a + 1 >= m_ram.size()) return 0;
    return (uint16_t)(m_ram[a] | m_ram[a + 1] << 8);
}
void L7A1045::ram_write_word(uint32_t a, uint16_t v) {
    a &= 0x1ffffff;
    if (a + 1 >= m_ram.size()) return;
    m_ram[a] = (uint8_t)v; m_ram[a + 1] = (uint8_t)(v >> 8);
}

void L7A1045::advance_history(Voice& voice, uint32_t address, uint32_t count) {
    if (count >= 3) {
        for (int i = 0; i < 3; i++) voice.sample_history[i] = address + count - 1 - i;
        voice.history_count = 3;
    } else {
        for (uint32_t i = 0; i < count; i++) {
            voice.sample_history[2] = voice.sample_history[1];
            voice.sample_history[1] = voice.sample_history[0];
            voice.sample_history[0] = address + i;
            voice.history_count = (uint8_t)std::min<int>(voice.history_count + 1, 3);
        }
    }
}

int32_t L7A1045::read_sample(uint8_t sample_type, uint32_t address) const {
    if (sample_type == 0) return int16_t(ram_word(address << 1));   // 16-bit linear RAM
    const uint8_t data = rom_byte(address & 0x1ffffff);              // 12-bit non-linear ROM in 8 bits
    const int32_t mantissa = (data >> 2) - ((data & 0x80) ? 0x40 : 0);
    return mantissa * (1 << (4 + 2 * (~data & 3)));
}

int32_t L7A1045::interpolated_sample(const Voice& voice, uint32_t address, uint32_t frac) const {
    if (voice.sample_type > 1) return 0;
    const int32_t sample = read_sample(voice.sample_type, address);
    if (!frac) return sample;
    const uint32_t loop_length = voice.loop_start;
    const bool valid_loop = (voice.end > voice.start) && loop_length && (loop_length <= voice.end - voice.start);
    if (address < voice.start || address >= voice.end || (!valid_loop && (voice.end - address <= 4))) return sample;

    const auto& c = coefficients()[frac];
    int64_t result = int64_t(sample) * c[3];
    for (int i = 0; i < voice.history_count; i++)
        result += int64_t(read_sample(voice.sample_type, voice.sample_history[i])) * c[2 - i];
    for (int i = 4; i < 8; i++) {
        if (++address == voice.end) address = voice.end - loop_length;
        result += int64_t(read_sample(voice.sample_type, address)) * c[i];
    }
    return (result < 0) ? (int32_t)-((-result + (int64_t(1) << 29)) >> 30) : (int32_t)((result + (int64_t(1) << 29)) >> 30);
}

void L7A1045::generate(int32_t* out, int count) {
    struct XC { const Exp& e; bool linear; const std::array<double, 65536>& vol_curve; const std::array<double, 256>& pan_curve; };
    const Exp& ex = exp_cfg();
    const XC x{ex, ex.vol_db <= 0 && ex.pan_db <= 0, ex.vol_curve, ex.pan_curve};
    for (int j = 0; j < count * 2; j++) out[j] = 0;
    for (int i = 0; i < NUM_VOICES; i++) {
        if (!(m_key & (1u << i))) continue;
        Voice* vptr = &m_voice[i];
        const uint32_t start = vptr->start, end = vptr->end, step = vptr->step;
        uint32_t pos = vptr->pos, frac = vptr->frac;
        for (int j = 0; j < count; j++) {
            const uint32_t previous_address = start + pos;
            const uint32_t advance = frac >> 12;
            pos += advance;
            frac &= 0xfff;
            if ((end > start) && ((start + pos) >= end)) {
                if (previous_address < end) advance_history(*vptr, previous_address, end - previous_address);
                else vptr->history_count = 0;
                pos = (vptr->end - vptr->start) - vptr->loop_start;
            } else {
                advance_history(*vptr, previous_address, advance);
            }
            const int32_t sample = interpolated_sample(*vptr, start + pos, frac);
            frac += step;

            vptr->env_pos += ex.envrate == 1 ? vptr->env_step : (uint32_t)(vptr->env_step * ex.envrate);
            const int steps = (int)(vptr->env_pos / 0x100);
            if (steps > 0) {
                if (vptr->env_volume < vptr->env_target) vptr->env_volume += (uint16_t)std::min(steps, vptr->env_target - vptr->env_volume);
                else if (vptr->env_volume > vptr->env_target) vptr->env_volume -= (uint16_t)std::min(steps, vptr->env_volume - vptr->env_target);
            }
            vptr->env_pos &= 0xff;

            vptr->flt_pos += vptr->flt_step;
            const int flt_steps = (int)(vptr->flt_pos / 0x100);
            if (flt_steps > 0) {
                if (vptr->flt_freq < vptr->flt_target) vptr->flt_freq += (uint16_t)std::min(flt_steps, vptr->flt_target - vptr->flt_freq);
                else if (vptr->flt_freq > vptr->flt_target) vptr->flt_freq -= (uint16_t)std::min(flt_steps, vptr->flt_freq - vptr->flt_target);
            }
            vptr->flt_pos &= 0xff;

            // Chamberlin low-pass filter (see MAME)
            const int64_t h = int64_t(sample) - vptr->l - vptr->b + ((int64_t(vptr->flt_resonance) * vptr->b) >> 4);
            vptr->b += (int32_t)((vptr->flt_freq * h) >> 15);
            vptr->l += (int32_t)((int64_t(vptr->flt_freq) * vptr->b) >> 15);

            const int64_t fout = vptr->l;
            if (!x.linear) {
                const double g = x.vol_curve[vptr->env_volume] * (double)fout;
                out[j * 2 + 0] += (int32_t)(g * x.pan_curve[vptr->l_volume & 0xff]);
                out[j * 2 + 1] += (int32_t)(g * x.pan_curve[vptr->r_volume & 0xff]);
                continue;
            }
            out[j * 2 + 0] += (int32_t)((fout * (int64_t)(uint64_t(vptr->l_volume) * uint64_t(vptr->env_volume))) >> 24);
            out[j * 2 + 1] += (int32_t)((fout * (int64_t)(uint64_t(vptr->r_volume) * uint64_t(vptr->env_volume))) >> 24);
            // Individual outputs (rear / subwoofer sends) aren't mixed into the stereo pair.
        }
        vptr->pos = pos;
        vptr->frac = frac;
    }
    m_clock += (uint64_t)count;
    if (ex.lpf > 0) {   // experiment: RBJ low-pass, Q 0.707, at the chip's 44.1 kHz
        static double b0, b1, b2, a1, a2, z[2][2];
        static bool init = false;
        if (!init) {
            init = true;
            const double w = 2 * 3.14159265358979323846 * ex.lpf / 44100.0, al = std::sin(w) / (2 * 0.7071), c = std::cos(w);
            const double a0 = 1 + al;
            b0 = (1 - c) / 2 / a0; b1 = (1 - c) / a0; b2 = b0; a1 = -2 * c / a0; a2 = (1 - al) / a0;
        }
        for (int j = 0; j < count; j++)
            for (int ch = 0; ch < 2; ch++) {
                const double in = out[j * 2 + ch], y = b0 * in + z[ch][0];
                z[ch][0] = b1 * in - a1 * y + z[ch][1];
                z[ch][1] = b2 * in - a2 * y;
                out[j * 2 + ch] = (int32_t)y;
            }
    }
}

void L7A1045::io_write(uint32_t offset, uint16_t data, uint16_t mem_mask) {
    switch (offset & 0xe) {
    case 0x0: voice_select_w(data, mem_mask); break;
    case 0x2: case 0x4: case 0x6: voiceregs_w((int)((offset & 0xe) - 2) / 2, data); break;
    case 0x8: control_w(data); break;
    case 0xc: atomic_w(data); break;
    default: break;
    }
}

uint16_t L7A1045::io_read(uint32_t offset) {
    switch (offset & 0xe) {
    case 0x2: case 0x4: case 0x6: return voiceregs_r((int)((offset & 0xe) - 2) / 2);
    case 0x8: return m_control;
    default: return 0;
    }
}

void L7A1045::voice_select_w(uint16_t data, uint16_t mem_mask) {
    if (mem_mask & 0x00ff) m_cur_channel = (uint8_t)(data & 0x1f);
    if (mem_mask & 0xff00) m_cur_register = (uint8_t)((data >> 8) & 0x0f);
}

uint16_t L7A1045::voiceregs_r(int offset) {
    const Voice* vptr = &m_voice[m_cur_channel];
    switch (m_cur_register) {
    case L6028_Start: {
        const uint32_t current_addr = vptr->start + vptr->pos;
        m_regs[0][m_cur_channel] &= 0xfff000000000ULL;
        m_regs[0][m_cur_channel] |= (uint64_t(current_addr) << 12);
        m_regs[0][m_cur_channel] |= vptr->frac & 0x0fff;
        break;
    }
    case L6028_Volume_Env:
        m_regs[L6028_Volume_Env][m_cur_channel] &= 0xffff0000ffffULL;
        m_regs[L6028_Volume_Env][m_cur_channel] |= (uint64_t(vptr->env_volume) << 16);
        break;
    case L6028_Filter_Env:
        m_regs[L6028_Filter_Env][m_cur_channel] &= 0xffff0000ffffULL;
        m_regs[L6028_Filter_Env][m_cur_channel] |= (uint64_t(vptr->flt_freq) << 16);
        break;
    }
    return (uint16_t)((m_regs[m_cur_register][m_cur_channel] >> (offset * 16)) & 0xffff);
}

void L7A1045::voiceregs_w(int offset, uint16_t data) {
    Voice* const vptr = &m_voice[m_cur_channel];
    const uint64_t offset_mask[3] = {0xffffffff0000ULL, 0xffff0000ffffULL, 0x0000ffffffffULL};
    uint64_t& r = m_regs[m_cur_register][m_cur_channel];
    r &= offset_mask[offset];
    r |= (uint64_t(data) << (offset * 16));

    // Diagnostics (env BURIKI_LOGFX): what the game asks of the delay effect, which isn't emulated
    // (MAME: "How does the delay effect work?"). Register 7 with destination 0xF sends a voice to
    // it; register A sets up its taps. Each distinct value is printed once.
    static const bool logfx = getenv("BURIKI_LOGFX") != nullptr;
    if (logfx && offset == 0 && (m_cur_register == 0xA || (m_cur_register == L6028_Mixer_Params && ((r >> 16) & 0xF) == 0xF))) {
        static std::array<uint64_t, 512> seen{};
        static int n = 0;
        const uint64_t key = (uint64_t(m_cur_register) << 56) | (uint64_t(m_cur_channel) << 48) | (r & 0xffffffffffffULL);
        if (n < (int)seen.size() && std::find(seen.begin(), seen.begin() + n, key) == seen.begin() + n) {
            seen[n++] = key;
            fprintf(stderr, "[fx] reg %X voice %2d = %012llX\n", m_cur_register, m_cur_channel, (unsigned long long)r);
        }
    }

    if (FILE* lf = l7_log(); lf && m_clock >= l7_log_from())
        fprintf(lf, "%llu W %X %d %012llX\n", (unsigned long long)m_clock, m_cur_register, m_cur_channel, (unsigned long long)(r & 0xffffffffffffULL));

    switch (m_cur_register) {
    case L6028_Start:
        vptr->start = (uint32_t)((r >> 12) & 0x00ffffff);
        vptr->sample_type = (uint8_t)((r >> 36) & 0xf);
        vptr->pos = 0; vptr->frac = 0; vptr->history_count = 0; vptr->env_pos = 0;
        vptr->flt_pos = 0; vptr->l = vptr->b = 0;
        if (offset == 2) m_regs[L6028_Loop_Start][m_cur_channel] = 0;
        break;
    case L6028_End:
        vptr->end = (uint32_t)((r >> 12) & 0x00fffff0);
        vptr->step = (uint32_t)(m_regs[1][m_cur_channel] & 0xffff);
        if (offset == 2) recalc_loop_start(vptr);
        break;
    case L6028_Loop_Start:
        recalc_loop_start(vptr);
        break;
    case L6028_Volume_Env:
        vptr->env_volume = (uint16_t)((r & 0xffff0000) >> 16);
        vptr->env_pos = 0;
        if (offset == 0 && data == 0) {
            if (FILE* lf = l7_log(); lf && m_clock >= l7_log_from() && (m_key & (1u << m_cur_channel)))
                fprintf(lf, "%llu O %d\n", (unsigned long long)m_clock, m_cur_channel);
            m_key &= ~(1u << m_cur_channel);
        }
        break;
    case L6028_Volume_Env_Target:
        vptr->env_target = (uint16_t)((r & 0xffff0000) >> 16);
        if (exp_cfg().stats && offset == 1) g_envstats.target[vptr->env_target ? vptr->env_target >> 12 : 16]++;
        vptr->env_step = (uint16_t)(r & 0xffff);
        break;
    case L6028_Filter_Env:
        if (vptr->flt_pos == 0) vptr->flt_freq = (uint16_t)((r & 0xffff0000) >> 16);
        break;
    case L6028_Filter_Env_Target:
        vptr->flt_target = (uint16_t)((r & 0xfff00000) >> 16);
        vptr->flt_resonance = (uint8_t)((r & 0x000f0000) >> 16);
        vptr->flt_step = (uint16_t)(m_regs[6][m_cur_channel] & 0xffff);
        break;
    case L6028_Mixer_Params:
        vptr->r_volume = (uint16_t)(r & 0xff);
        vptr->l_volume = (uint16_t)((r >> 8) & 0xff);
        if (exp_cfg().stats && offset == 0) { g_envstats.pan[vptr->r_volume >> 4]++; g_envstats.pan[vptr->l_volume >> 4]++; }
        vptr->send_dest = (uint8_t)((r >> 16) & 0xff);
        vptr->send_level = (uint8_t)((r >> 24) & 0xff);
        break;
    }
}

void L7A1045::recalc_loop_start(Voice* vptr) {
    if ((m_regs[L6028_End][m_cur_channel] >> (8 + 32)) & 1) {
        const uint32_t length = vptr->end - vptr->start;
        vptr->loop_start = (uint32_t)((m_regs[L6028_Loop_Start][m_cur_channel] & 0xfffff000) >> 12);
        vptr->loop_start |= (uint32_t)((m_regs[L6028_Loop_Start][m_cur_channel] & 0x000f) << 20);
        vptr->loop_start = vptr->end - vptr->loop_start;
        if (vptr->loop_start > length) vptr->loop_start = length;
    } else {
        const uint32_t multiplier = (uint32_t)((((m_regs[L6028_Loop_Start][m_cur_channel] & 0xffff0000) >> 16) ^ 0xffff) + 1);
        const uint32_t base = (uint32_t)(m_regs[L6028_Loop_Start][m_cur_channel] & 0xffff);
        vptr->loop_start = (base * multiplier) >> 12;
    }
}

void L7A1045::control_w(uint16_t data) {
    m_control = data;
    if ((data >> CONTROL_KEY_ON) & 1) {
        Voice* const vptr = &m_voice[m_cur_channel];
        vptr->frac = 0; vptr->pos = 0; vptr->history_count = 0; vptr->flt_pos = 0;
        vptr->l = vptr->b = 0; vptr->env_pos = 0;
        m_key |= 1u << m_cur_channel;
        recalc_loop_start(vptr);
        if (FILE* lf = l7_log(); lf && m_clock >= l7_log_from())
            fprintf(lf, "%llu K %d\n", (unsigned long long)m_clock, m_cur_channel);
    }
    // DMA start/stop: the owner (sound.cpp) checks dma_running() and raises DRQ every 8 samples.
}

void L7A1045::atomic_w(uint16_t) { m_regs[m_cur_register][m_cur_channel] = 0; }

uint16_t L7A1045::dma_r16_cb() {
    const uint32_t byteoffs = (m_voice[0].start << 1) + (m_voice[0].pos << 1);
    if (drq_handler) drq_handler(false);
    m_voice[0].pos++;
    m_voice[0].history_count = 0;
    return (m_voice[0].sample_type == 1) ? rom_word(byteoffs & 0x1ffffff) : ram_word(byteoffs);
}

void L7A1045::dma_w16_cb(uint16_t data) {
    const uint32_t byteoffs = (m_voice[0].start << 1) + (m_voice[0].pos << 1);
    if (drq_handler) drq_handler(false);
    if (m_voice[0].sample_type == 1) { /* ROM: writes ignored */ }
    else ram_write_word(byteoffs, data);
    m_voice[0].pos++;
    m_voice[0].history_count = 0;
}
