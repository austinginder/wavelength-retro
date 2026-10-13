// LFO with seven shapes. Runs at control rate: the caller advances it by a block's worth of phase.
#pragma once

#include "dsp/util.hpp"
#include "params.hpp"

namespace wr {

struct Lfo {
    double phase = 0;  // 0..1
    float held = 0, prevHeld = 0, nextHeld = 0;
    Rng rng;

    explicit Lfo(uint32_t seed = 0x1234567u) : rng(seed) {
        held = rng.bipolar();
        nextHeld = rng.bipolar();
    }

    void restart(double startPhase = 0) { phase = startPhase - std::floor(startPhase); }

    // Advance by `cycles` (may wrap several times); new random values on each wrap.
    void advance(double cycles) {
        phase += cycles;
        if (phase >= 1.0) {
            phase -= std::floor(phase);
            prevHeld = held;
            held = nextHeld;
            nextHeld = rng.bipolar();
        }
    }

    // Jump to an absolute phase (tempo-synced to the song position).
    void setPhase(double p) {
        double wrapped = p - std::floor(p);
        if (wrapped < phase - 0.5) {  // wrapped around: draw the next random value
            prevHeld = held;
            held = nextHeld;
            nextHeld = rng.bipolar();
        }
        phase = wrapped;
    }

    // Bipolar output -1..1.
    float value(int shape) const {
        float p = float(phase);
        switch (shape) {
            case LfoSine: return std::sin(kTwoPi * p);
            case LfoTriangle: {  // starts at 0 rising, like the sine
                float q = p + 0.25f;
                return 1.0f - 4.0f * std::fabs(q - std::floor(q) - 0.5f);
            }
            case LfoSawUp: return 2.0f * p - 1.0f;
            case LfoSawDown: return 1.0f - 2.0f * p;
            case LfoSquare: return p < 0.5f ? 1.0f : -1.0f;
            case LfoSampleHold: return held;
            case LfoSmoothRandom: {
                float t = 0.5f - 0.5f * std::cos(kPi * p);
                return lerp(prevHeld, held, t);
            }
        }
        return 0.0f;
    }
};

}  // namespace wr
