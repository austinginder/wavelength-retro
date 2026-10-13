// The FM engine: four operators in one of the YM2612's eight algorithms (also the shapes of 4-op DX
// patches), operator 1 with self-feedback, and the OPL2's four operator waveforms. Phase modulation
// like the real chips, sines from a table.
#pragma once

#include <array>
#include <cmath>

#include "dsp/util.hpp"
#include "params.hpp"

namespace wr {

constexpr int kSineBits = 11;
constexpr int kSineSize = 1 << kSineBits;

inline const float* sineTable() {
    static const std::array<float, kSineSize + 1> t = [] {
        std::array<float, kSineSize + 1> a{};
        for (int i = 0; i <= kSineSize; ++i) a[i] = float(std::sin(2.0 * 3.14159265358979323846 * i / kSineSize));
        return a;
    }();
    return t.data();
}

// sin(2 pi x) for any x, linearly interpolated from the table.
inline float fastSin(float x) {
    x -= std::floor(x);
    float f = x * float(kSineSize);
    int i = int(f);
    if (i >= kSineSize) i = kSineSize - 1;
    float t = f - float(i);
    const float* s = sineTable();
    return s[i] + (s[i + 1] - s[i]) * t;
}

// The OPL2 operator waves: sine, the positive half only, both halves positive, and the rising
// quarter of each half (the "pulse sine").
inline float fmWave(int wave, float x) {
    x -= std::floor(x);
    switch (wave) {
        case FmHalfSine: return x < 0.5f ? fastSin(x) : 0.0f;
        case FmAbsSine: return std::fabs(fastSin(x));
        case FmQuarterSine: {
            float q = x < 0.5f ? x : x - 0.5f;
            return q < 0.25f ? fastSin(q) : 0.0f;
        }
        default: return fastSin(x);
    }
}

// Algorithm wiring, 0-based (the editor shows 1..8). mod[op] lists which operators feed op; carriers
// are summed to the output.
struct FmAlgorithmDef {
    uint8_t carriers;      // bit per operator
    uint8_t mods[kFmOps];  // bit per modulating operator
};
inline const FmAlgorithmDef& fmAlgorithm(int a) {
    static const FmAlgorithmDef defs[kFmAlgorithms] = {
        {0b1000, {0, 0b0001, 0b0010, 0b0100}},  // 1 -> 2 -> 3 -> 4
        {0b1000, {0, 0, 0b0011, 0b0100}},       // (1 + 2) -> 3 -> 4
        {0b1000, {0, 0, 0b0010, 0b0101}},       // (1 + (2 -> 3)) -> 4
        {0b1000, {0, 0b0001, 0, 0b0110}},       // ((1 -> 2) + 3) -> 4
        {0b1010, {0, 0b0001, 0, 0b0100}},       // (1 -> 2) + (3 -> 4)
        {0b1110, {0, 0b0001, 0b0001, 0b0001}},  // 1 -> (2, 3, 4)
        {0b1110, {0, 0b0001, 0, 0}},            // (1 -> 2) + 3 + 4
        {0b1111, {0, 0, 0, 0}},                 // 1 + 2 + 3 + 4
    };
    return defs[std::clamp(a, 0, kFmAlgorithms - 1)];
}

// Operator level (0..1) to amplitude: about 48 dB of range, exponential like the chips' attenuators.
inline float fmLevelAmp(float level) {
    if (level <= 0.0f) return 0.0f;
    return std::pow(10.0f, (std::min(level, 1.0f) - 1.0f) * 2.4f);
}

constexpr float kFmModCycles = 1.3f;  // phase deviation (cycles) of a full-level modulator
constexpr float kFmFbCycles = 0.75f;  // operator 1 feedback at full

// Per-control-block settings shared by every unison copy of one note.
struct FmFrame {
    int algorithm = 4;
    float ratio[kFmOps] = {1, 1, 1, 1};
    float amp[kFmOps] = {};  // level and velocity as amplitude; the envelope multiplies per sample
    int wave[kFmOps] = {};
    float feedback = 0;      // cycles
    float outGain = 1;       // 1 / sqrt(carriers)
};

// One unison copy's operator phases.
struct FmVoiceState {
    float phase[kFmOps] = {};
    float fb1 = 0, fb2 = 0;
    void reset(float startPhase) {
        for (float& p : phase) p = startPhase;
        fb1 = fb2 = 0;
    }
};

// One sample of the 4-op stack at base increment inc; env holds the operator envelopes now.
inline float fmTick(const FmFrame& f, FmVoiceState& st, float inc, const float* env) {
    const FmAlgorithmDef& alg = fmAlgorithm(f.algorithm);
    float out[kFmOps];
    float sum = 0;
    for (int op = 0; op < kFmOps; ++op) {
        float opInc = inc * f.ratio[op];
        float a = f.amp[op] * env[op];
        float mod = 0;
        uint8_t m = alg.mods[op];
        for (int k = 0; k < op; ++k)
            if (m & (1u << k)) mod += out[k];
        if (op == 0) mod += f.feedback * 0.5f * (st.fb1 + st.fb2);
        float y = 0;
        if (opInc < 0.45f && a > 1e-7f) y = fmWave(f.wave[op], st.phase[op] + mod * kFmModCycles) * a;
        if (op == 0) {
            st.fb2 = st.fb1;
            st.fb1 = a > 1e-7f ? y / a : 0.0f;  // feedback by the operator's wave, scaled by its own control
        }
        out[op] = y;
        if (alg.carriers & (1u << op)) sum += y;
        float p = st.phase[op] + opInc;
        st.phase[op] = p - std::floor(p);
    }
    return sum * f.outGain;
}

}  // namespace wr
