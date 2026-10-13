// Small DSP helpers shared by the voice and the effects.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace wr {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;

inline float dbToGain(float db) { return std::pow(10.0f, db * 0.05f); }
inline float gainToDb(float g) { return 20.0f * std::log10(std::max(g, 1e-9f)); }
inline float noteToHz(float note) { return 440.0f * std::exp2((note - 69.0f) / 12.0f); }
inline float clampf(float v, float lo, float hi) { return std::min(std::max(v, lo), hi); }
inline float lerp(float a, float b, float t) { return a + (b - a) * t; }

// Rational tanh approximation: accurate to ~1e-3 in [-3, 3], saturates to +-1 beyond.
inline float fastTanh(float x) {
    x = clampf(x, -3.0f, 3.0f);
    float x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}

// Flush denormals to zero in feedback paths.
inline float undenorm(float v) { return std::fabs(v) < 1e-15f ? 0.0f : v; }

// One-pole smoother for parameter changes (time constant in seconds).
struct Smoother {
    float value = 0, target = 0, coef = 0;
    void setTime(float seconds, float sampleRate) {
        coef = seconds <= 0 ? 0.0f : std::exp(-1.0f / (seconds * sampleRate));
    }
    void reset(float v) { value = target = v; }
    void set(float v) { target = v; }
    float next() { return value = target + (value - target) * coef; }
    bool settled() const { return std::fabs(value - target) < 1e-6f; }
};

// Fast xorshift noise, white in [-1, 1).
struct Rng {
    uint32_t state = 0x9E3779B9u;
    explicit Rng(uint32_t seed = 0x9E3779B9u) : state(seed ? seed : 1u) {}
    uint32_t nextU32() {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return state;
    }
    float bipolar() { return float(int32_t(nextU32())) * (1.0f / 2147483648.0f); }
    float unipolar() { return float(nextU32() >> 8) * (1.0f / 16777216.0f); }
};

// Topology-preserving-transform state-variable filter (Zavalishin). Stable under fast
// modulation; gives lowpass, bandpass, highpass and notch from one state.
struct Svf {
    float ic1 = 0, ic2 = 0;
    float g = 0, k = 1, a1 = 0, a2 = 0, a3 = 0;
    void set(float cutoffHz, float q, float sampleRate) {
        cutoffHz = clampf(cutoffHz, 5.0f, sampleRate * 0.49f);
        g = std::tan(kPi * cutoffHz / sampleRate);
        k = 1.0f / std::max(q, 0.05f);
        a1 = 1.0f / (1.0f + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
    }
    void reset() { ic1 = ic2 = 0; }
    // Returns low, band, high through references.
    inline void tick(float v0, float& low, float& band, float& high) {
        float v3 = v0 - ic2;
        float v1 = a1 * ic1 + a2 * v3;
        float v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = undenorm(2 * v1 - ic1);
        ic2 = undenorm(2 * v2 - ic2);
        low = v2;
        band = v1;
        high = v0 - k * v1 - v2;
    }
    inline float lowpass(float x) { float l, b, h; tick(x, l, b, h); return l; }
    inline float highpass(float x) { float l, b, h; tick(x, l, b, h); return h; }
    inline float bandpass(float x) { float l, b, h; tick(x, l, b, h); return b; }
};

// One-pole lowpass / highpass (TPT form).
struct OnePole {
    float s = 0, g = 0;
    void set(float cutoffHz, float sampleRate) {
        cutoffHz = clampf(cutoffHz, 1.0f, sampleRate * 0.49f);
        float w = std::tan(kPi * cutoffHz / sampleRate);
        g = w / (1.0f + w);
    }
    void reset() { s = 0; }
    inline float lowpass(float x) {
        float v = (x - s) * g;
        float y = v + s;
        s = undenorm(y + v);
        return y;
    }
    inline float highpass(float x) { return x - lowpass(x); }
};

// DC blocker (~10 Hz at 48 kHz).
struct DcBlocker {
    float x1 = 0, y1 = 0, r = 0.9987f;
    void setSampleRate(float sr) { r = 1.0f - (kTwoPi * 10.0f / sr); }
    void reset() { x1 = y1 = 0; }
    inline float process(float x) {
        float y = x - x1 + r * y1;
        x1 = x;
        y1 = undenorm(y);
        return y;
    }
};

}  // namespace wr
