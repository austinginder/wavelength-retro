// Output safety limiter, always last in the chain. No lookahead (no latency): an instant-attack,
// stereo-linked peak follower with an ~80 ms release sets gain = ceiling / peak, then a soft clip
// pins |y| <= 0.999. Below the ceiling the gain is exactly 1 and samples pass bit for bit.
#pragma once

#include <algorithm>
#include <cmath>

#include "dsp/util.hpp"

namespace wr {

struct Limiter {
    static constexpr float kCeiling = 0.96605088f;  // -0.3 dBFS
    static constexpr float kClip = 0.999f;
    static constexpr float kReleaseSec = 0.08f;

    float env = 0, relCoef = 0, grDb = 0;

    void prepare(float sampleRate) {
        relCoef = std::exp(-1.0f / (kReleaseSec * sampleRate));
        reset();
    }
    void reset() { env = grDb = 0; }

    void process(float* L, float* R, int n) {
        float minGain = 1.0f;
        for (int i = 0; i < n; ++i) {
            float l = sanitize(L[i]), r = sanitize(R[i]);
            // The follower includes the current sample, so |x| * gain <= ceiling already;
            // the clip only catches rounding and is the identity below the ceiling.
            env = std::max(std::max(std::fabs(l), std::fabs(r)), undenorm(env * relCoef));
            float g = env > kCeiling ? kCeiling / env : 1.0f;
            minGain = std::min(minGain, g);
            L[i] = softClip(l * g);
            R[i] = softClip(r * g);
        }
        grDb = -gainToDb(minGain);
    }

    // Deepest gain reduction in the last block, as a positive number of dB (0 = untouched).
    float gainReductionDb() const { return grDb; }

    // NaN and Inf become silence (the comparison is false for NaN).
    static float sanitize(float x) { return std::fabs(x) <= 1e30f ? x : 0.0f; }

    // Identity up to the ceiling, then a tanh knee that approaches kClip with matching slope.
    static float softClip(float x) {
        float a = std::fabs(x);
        if (a <= kCeiling) return x;
        constexpr float span = kClip - kCeiling;
        return std::copysign(std::min(kCeiling + span * std::tanh((a - kCeiling) / span), kClip), x);
    }
};

}  // namespace wr
