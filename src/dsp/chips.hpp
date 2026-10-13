// The sound chips: the waveforms they play, their noise generators, the pitches their frequency
// registers can reach, how they step volume and what their output stages do to the sound.
//
// Waveforms are band-limited: every step of a stepped wave (the NES triangle, the Game Boy's wave
// table, the AY's envelope) gets a polyBLEP residual, so a chip sounds like the chip and not like an
// emulator aliasing at 48 kHz. What makes them sound like hardware is applied in proportion to the
// hardware amount (1 - Era): quantized pitch, volume in the chip's steps, its DAC curve and filters.
#pragma once

#include <array>
#include <cmath>
#include <cstdint>

#include "dsp/util.hpp"
#include "params.hpp"

namespace wr {

// polyBLEP residual for a unit step, tau samples from the edge (-1..1; positive = after it).
inline float blepResidual(float tau) {
    if (tau >= 0.0f) {
        float u = 1.0f - tau;
        return -0.5f * u * u;
    }
    float u = 1.0f + tau;
    return 0.5f * u * u;
}

// A wave of n equal steps (table) at phase p with increment dt, band-limited at each step.
inline float steppedSample(const float* table, int n, float p, float dt) {
    int idx = int(p * float(n));
    if (idx >= n) idx = n - 1;
    if (idx < 0) idx = 0;
    float y = table[idx];
    if (dt <= 0.0f) return y;
    const float lo = (p - dt) * float(n), hi = (p + dt) * float(n);
    int k0 = int(std::ceil(lo)), k1 = int(std::floor(hi));
    if (k1 - k0 > 2 * n) k1 = k0 + 2 * n;
    const float invN = 1.0f / float(n), invDt = 1.0f / dt;
    for (int k = k0; k <= k1; ++k) {
        int a = ((k % n) + n) % n;  // the step that starts at edge k
        int b = (a + n - 1) % n;    // the one before it
        float h = table[a] - table[b];
        if (h == 0.0f) continue;
        float tau = (p - float(k) * invN) * invDt;
        if (tau >= 1.0f || tau <= -1.0f) continue;
        y += h * blepResidual(tau);
    }
    return y;
}

// Clocks ----------------------------------------------------------------------------------------

constexpr double kNesCpu = 1789773.0;   // NTSC 2A03
constexpr double kGbClock = 131072.0;   // Game Boy pulse: f = 131072 / (2048 - x)
constexpr double kSidClock = 985248.0;  // PAL C64
constexpr double kAyClock = 1773400.0;  // ZX Spectrum 128 AY-3-8912
constexpr float kNesNoiseLong = 64.0f;   // long-mode noise clock = 64 x the note (our mapping; the NES has no pitch)
constexpr float kNesNoiseShort = 93.0f;  // short mode repeats every 93 clocks: clocked at 93 x the note it is in tune
constexpr float kSidNoiseClock = 16.0f;  // SID noise steps when accumulator bit 19 rises: 16 times a cycle

inline double clampd(double v, double lo, double hi) { return v < lo ? lo : v > hi ? hi : v; }

// The frequency a chip's registers produce nearest to hz (noise types: hz is the noise clock).
inline double chipHz(int type, double hz) {
    if (!(hz > 0.0)) return hz;
    switch (type) {
        case OscNesPulse: {  // 11-bit timer, f = CPU / (16 (t + 1)); t < 8 is silent on the chip
            double t = clampd(std::round(kNesCpu / (16.0 * hz) - 1.0), 8, 2047);
            return kNesCpu / (16.0 * (t + 1.0));
        }
        case OscNesTriangle: {  // f = CPU / (32 (t + 1))
            double t = clampd(std::round(kNesCpu / (32.0 * hz) - 1.0), 2, 2047);
            return kNesCpu / (32.0 * (t + 1.0));
        }
        case OscNesNoise: {  // sixteen noise periods: snap to the nearest (in pitch)
            static const double kPeriods[16] = {4, 8, 16, 32, 64, 96, 128, 160, 202, 254, 380, 508, 762, 1016, 2034, 4068};
            double best = kNesCpu / kPeriods[0], bestD = 1e9;
            for (double per : kPeriods) {
                double f = kNesCpu / per, d = std::fabs(std::log(f / hz));
                if (d < bestD) bestD = d, best = f;
            }
            return best;
        }
        case OscGbPulse: {  // f = 131072 / (2048 - x), 11-bit x
            double x = clampd(std::round(2048.0 - kGbClock / hz), 0, 2047);
            return kGbClock / (2048.0 - x);
        }
        case OscGbWave: {  // the wave channel runs at half the pulse rate for its 32 samples
            double x = clampd(std::round(2048.0 - 0.5 * kGbClock / hz), 0, 2047);
            return 0.5 * kGbClock / (2048.0 - x);
        }
        case OscSidSaw: case OscSidPulse: case OscSidTriangle: case OscSidCombo: {  // 16-bit Fn
            double fn = clampd(std::round(hz * 16777216.0 / kSidClock), 1, 65535);
            return fn * kSidClock / 16777216.0;
        }
        case OscSidNoise: {  // hz is the noise clock (16 x the oscillator)
            double fn = clampd(std::round(hz / kSidNoiseClock * 16777216.0 / kSidClock), 1, 65535);
            return fn * kSidClock / 16777216.0 * kSidNoiseClock;
        }
        case OscPsgSquare: {  // 12-bit tone period, f = clock / (16 TP)
            double tp = clampd(std::round(kAyClock / (16.0 * hz)), 1, 4095);
            return kAyClock / (16.0 * tp);
        }
        case OscAyBuzz: {  // 16-bit envelope period, one ramp = clock / (256 EP)
            double ep = clampd(std::round(kAyClock / (256.0 * hz)), 1, 65535);
            return kAyClock / (256.0 * ep);
        }
        default: return hz;
    }
}

// Volume ----------------------------------------------------------------------------------------

inline float nesPulseDac(float v) { return v <= 0.0f ? 0.0f : 95.88f / (8128.0f / v + 100.0f); }
inline float nesTndDac(float t, float n) {  // triangle and noise share a DAC
    float s = t / 8227.0f + n / 12241.0f;
    return s <= 0.0f ? 0.0f : 159.79f / (1.0f / s + 100.0f);
}

// The gain a chip's volume register gives nearest to g (0..1): 16 linear steps through the NES
// DAC curve, the Game Boy wave channel's four volume shifts, the AY's logarithmic 3 dB steps, and
// the NES triangle and AY envelope, which have no volume at all (on or off).
inline float steppedGain(int type, float g) {
    if (g <= 0.0f) return 0.0f;
    switch (type) {
        case OscNesPulse: {
            float v = std::round(clampf(g, 0.0f, 1.0f) * 15.0f);
            return nesPulseDac(v) / nesPulseDac(15.0f);
        }
        case OscNesNoise: {
            float v = std::round(clampf(g, 0.0f, 1.0f) * 15.0f);
            return nesTndDac(0, v) / nesTndDac(0, 15.0f);
        }
        case OscGbPulse: return std::round(clampf(g, 0.0f, 1.0f) * 15.0f) / 15.0f;
        case OscGbWave: {  // 100%, 50%, 25%, mute: pick the nearest in level
            if (g > 0.707f) return 1.0f;
            if (g > 0.354f) return 0.5f;
            if (g > 0.125f) return 0.25f;
            return 0.0f;
        }
        case OscPsgSquare: {
            float db = 20.0f * std::log10(g);
            float v = std::round(15.0f + db / 3.0f);
            if (v <= 0.0f) return 0.0f;
            return std::pow(10.0f, 3.0f * (std::min(v, 15.0f) - 15.0f) / 20.0f);
        }
        case OscNesTriangle:
        case OscAyBuzz: return g >= 0.1f ? 1.0f : 0.0f;
        default: return g;
    }
}
inline bool hasSteppedGain(int type) {
    return type == OscNesPulse || type == OscNesNoise || type == OscGbPulse || type == OscGbWave ||
           type == OscPsgSquare || type == OscNesTriangle || type == OscAyBuzz;
}

// Wave tables -----------------------------------------------------------------------------------

constexpr int kStepMax = 64;

// The NES triangle's 32 steps through its DAC (hw 1) or linear (hw 0), centred, peak 1.
inline void nesTriangleTable(float* out, float hw) {
    float lin[32], dac[32];
    for (int i = 0; i < 32; ++i) {
        int v = i < 16 ? 15 - i : i - 16;
        lin[i] = float(v) / 15.0f;
        dac[i] = nesTndDac(float(v), 0) / nesTndDac(15.0f, 0);
    }
    float mean = 0;
    for (int i = 0; i < 32; ++i) mean += out[i] = lerp(lin[i], dac[i], hw);
    mean /= 32.0f;
    float peak = 1e-6f;
    for (int i = 0; i < 32; ++i) peak = std::max(peak, std::fabs(out[i] -= mean));
    for (int i = 0; i < 32; ++i) out[i] /= peak;
}

// Eight Game Boy wave-RAM patterns (32 four-bit samples), centred, peak 1.
inline const float* gbWaveTable(int index) {
    static const std::array<std::array<float, 32>, 8> tables = [] {
        const uint8_t raw[8][32] = {
            // 0 triangle
            {8, 9, 10, 11, 12, 13, 14, 15, 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0, 0, 1, 2, 3, 4, 5, 6, 7},
            // 1 saw
            {0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13, 14, 14, 15, 15},
            // 2 square
            {15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
            // 3 pulse 25%
            {15, 15, 15, 15, 15, 15, 15, 15, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
            // 4 sine (the round bass)
            {8, 9, 11, 12, 13, 14, 15, 15, 15, 15, 15, 14, 13, 12, 11, 9, 8, 6, 4, 3, 2, 1, 0, 0, 0, 0, 0, 1, 2, 3, 4, 6},
            // 5 organ (fundamental plus octave)
            {8, 12, 14, 15, 14, 12, 10, 9, 9, 10, 12, 13, 12, 10, 7, 5, 4, 3, 4, 6, 7, 6, 4, 2, 1, 1, 2, 3, 2, 1, 1, 4},
            // 6 bright (saw with a notch: the buzzy lead)
            {15, 13, 12, 11, 10, 9, 8, 8, 7, 6, 5, 4, 3, 2, 1, 0, 15, 14, 12, 10, 8, 6, 4, 2, 15, 12, 9, 6, 3, 1, 0, 0},
            // 7 hollow (two humps)
            {8, 11, 14, 15, 14, 11, 8, 5, 2, 1, 2, 5, 8, 11, 13, 14, 13, 11, 8, 5, 3, 2, 3, 5, 8, 10, 11, 10, 8, 6, 5, 6}};
        std::array<std::array<float, 32>, 8> t{};
        for (int w = 0; w < 8; ++w) {
            float mean = 0;
            for (int i = 0; i < 32; ++i) mean += float(raw[w][i]);
            mean /= 32.0f;
            float peak = 1e-6f;
            for (int i = 0; i < 32; ++i) peak = std::max(peak, std::fabs(float(raw[w][i]) - mean));
            for (int i = 0; i < 32; ++i) t[w][i] = (float(raw[w][i]) - mean) / peak;
        }
        return t;
    }();
    return tables[std::clamp(index, 0, 7)].data();
}

// The AY/YM envelope used as a waveform ("buzzer"): 32 logarithmic steps (1.5 dB each) as a falling saw,
// a rising saw or a triangle (64 steps). Returns the step count.
inline int ayBuzzTable(int shape, float* out) {
    float level[32];
    for (int i = 0; i < 32; ++i) level[i] = i == 0 ? 0.0f : std::pow(10.0f, -1.5f * float(31 - i) / 20.0f);
    int n = 32;
    if (shape <= 0) {
        for (int i = 0; i < 32; ++i) out[i] = level[31 - i];
    } else if (shape == 1) {
        for (int i = 0; i < 32; ++i) out[i] = level[i];
    } else {
        n = 64;
        for (int i = 0; i < 32; ++i) out[i] = level[31 - i], out[32 + i] = level[i];
    }
    float mean = 0;
    for (int i = 0; i < n; ++i) mean += out[i];
    mean /= float(n);
    float peak = 1e-6f;
    for (int i = 0; i < n; ++i) peak = std::max(peak, std::fabs(out[i] -= mean));
    for (int i = 0; i < n; ++i) out[i] /= peak;
    return n;
}

// The SID's saw AND triangle (its combined waveform), with the edges softened the way the analog chip
// blurs the bits; unipolar 0..1 over 1024 points.
inline const float* sidSawTriTable() {
    static const std::array<float, 1024> table = [] {
        std::array<float, 1024> raw{}, t{};
        for (int i = 0; i < 1024; ++i) {
            uint32_t acc = uint32_t(i) << 14;  // 24-bit accumulator
            uint32_t saw = acc >> 12;
            uint32_t tri = ((acc & 0x800000) ? ~acc : acc) >> 11 & 0xFFF;
            raw[i] = float(saw & tri) / 4095.0f;
        }
        for (int i = 0; i < 1024; ++i) {
            float s = 0;
            for (int k = -3; k <= 3; ++k) s += raw[(i + k + 1024) % 1024];
            t[i] = s / 7.0f;
        }
        return t;
    }();
    return table.data();
}

// Noise ----------------------------------------------------------------------------------------

// A noise source clocked m times a sample, box-filtered over each sample so a fast clock doesn't
// alias into hiss: the output is the average of the held values across the sample.
template <typename Clock>
inline float boxNoise(float& frac, float& held, float m, Clock&& clock) {
    if (m <= 0.0f) return held;
    float left = m, sum = 0;
    int guard = 0;
    while (frac + left >= 1.0f && guard < 256) {
        float seg = 1.0f - frac;
        sum += held * seg;
        left -= seg;
        frac = 0;
        held = clock();
        ++guard;
    }
    if (guard >= 256) {  // absurdly fast: just keep the latest value
        frac = 0;
        return held;
    }
    sum += held * left;
    frac += left;
    return sum / m;
}

struct NesLfsr {
    uint16_t reg = 1;
    float clock(bool shortMode) {
        int fb = (reg ^ (reg >> (shortMode ? 6 : 1))) & 1;
        reg = uint16_t((reg >> 1) | (fb << 14));
        return (reg & 1) ? -1.0f : 1.0f;
    }
};

struct SidLfsr {
    uint32_t reg = 0x7FFFF8u;
    float clock() {
        uint32_t bit = ((reg >> 22) ^ (reg >> 17)) & 1u;
        reg = ((reg << 1) | bit) & 0x7FFFFFu;
        // the eight register bits that reach the waveform output
        uint32_t v = ((reg >> 15) & 0x80) | ((reg >> 14) & 0x40) | ((reg >> 11) & 0x20) | ((reg >> 9) & 0x10) |
                     ((reg >> 8) & 0x08) | ((reg >> 5) & 0x04) | ((reg >> 3) & 0x02) | ((reg >> 2) & 0x01);
        return float(v) / 127.5f - 1.0f;
    }
};

// Output stages --------------------------------------------------------------------------------

// What a console does to its chip on the way out, per oscillator and channel: the NES's two
// high-passes (90 and 440 Hz) and 14 kHz low-pass, the Game Boy's and C64's coupling capacitors, the
// Mega Drive's soft low-pass and 9-bit DAC (with its crossover "ladder" step), a DX7's and an AdLib
// card's coarser converters. Blended with the clean signal by the hardware amount.
struct HardwareStage {
    OnePole hp1, hp2, lp;
    DcBlocker dc;
    int family = -1;
    float makeup = 1;  // level-match: what the output stage takes from this note (set per control block)

    enum Family { None, Nes, Gb, Sid, Psg, FmGenesis_, FmDx_, FmOpl_ };

    static int familyOf(int type, int fmStyle) {
        switch (type) {
            case OscNesPulse: case OscNesTriangle: case OscNesNoise: return Nes;
            case OscGbPulse: case OscGbWave: return Gb;
            case OscSidSaw: case OscSidPulse: case OscSidTriangle: case OscSidNoise: case OscSidCombo: return Sid;
            case OscPsgSquare: case OscAyBuzz: return Psg;
            case OscFm:
                return fmStyle == FmGenesis ? FmGenesis_ : fmStyle == FmDx ? FmDx_ : fmStyle == FmOpl ? FmOpl_ : None;
            default: return None;
        }
    }

    void prepare(float sr) { dc.setSampleRate(sr); }

    void configure(int fam, float sr) {
        if (fam == family) return;
        family = fam;
        hp1.reset(); hp2.reset(); lp.reset();
        switch (fam) {
            case Nes: hp1.set(90.0f, sr); hp2.set(440.0f, sr); lp.set(14000.0f, sr); break;
            case Gb: hp1.set(28.0f, sr); hp2.set(10.0f, sr); lp.set(20000.0f, sr); break;
            case Sid: hp1.set(16.0f, sr); hp2.set(10.0f, sr); lp.set(16000.0f, sr); break;
            case Psg: hp1.set(20.0f, sr); hp2.set(10.0f, sr); lp.set(20000.0f, sr); break;
            case FmGenesis_: hp1.set(10.0f, sr); hp2.set(10.0f, sr); lp.set(6000.0f, sr); break;
            case FmDx_: hp1.set(10.0f, sr); hp2.set(10.0f, sr); lp.set(15000.0f, sr); break;
            case FmOpl_: hp1.set(10.0f, sr); hp2.set(10.0f, sr); lp.set(12000.0f, sr); break;
            default: break;
        }
    }

    void reset() { hp1.reset(); hp2.reset(); lp.reset(); dc.reset(); }

    // The NES's high-passes make low notes much quieter (13 dB on a triangle at A2). Era keeps their thin
    // tone but gives back the level, by the fundamental's loss to the power beta (about how much of the
    // type's energy is in the fundamental), so turning Era doesn't jump in loudness.
    static float levelMatch(int type, float hz) {
        float beta = type == OscNesTriangle ? 0.9f : type == OscNesPulse ? 0.45f : 0.0f;
        if (beta <= 0.0f || hz <= 0.0f) return 1.0f;
        auto hp = [&](float fc) { float r = hz / fc; return r / std::sqrt(1.0f + r * r); };
        return std::min(std::pow(1.0f / std::max(hp(90.0f) * hp(440.0f), 0.02f), beta), 4.5f);  // at most +13 dB
    }

    static inline float quantize(float x, float levels) { return std::round(x * levels) / levels; }

    // hw: 0 = clean, 1 = the hardware
    inline float process(float x, float hw) {
        x = dc.process(x);
        if (family <= None || hw <= 0.0f) return x;
        float y = x;
        switch (family) {
            case FmGenesis_: {
                // 9-bit DAC (about +-1 full scale) and the YM2612's ladder step at the zero crossing
                y = quantize(clampf(y, -1.0f, 1.0f), 255.0f);
                y += y >= 0.0f ? 1.5f / 255.0f : -1.5f / 255.0f;
                break;
            }
            case FmDx_: y = quantize(clampf(y, -1.0f, 1.0f), 1023.0f); break;
            case FmOpl_: y = quantize(clampf(y, -1.0f, 1.0f), 511.0f); break;
            default: break;
        }
        y = lp.lowpass(hp2.highpass(hp1.highpass(y))) * makeup;
        return lerp(x, y, hw);
    }
};

}  // namespace wr
