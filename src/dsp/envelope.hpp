// Analog-style ADSR: exponential segments that aim past their target (convex attack, natural
// decays), retriggered from the current level so stolen or legato voices never click.
#pragma once

#include "dsp/util.hpp"

namespace wr {

struct Adsr {
    enum Stage { Idle, Attack, Decay, Sustain, Release };
    Stage stage = Idle;
    float level = 0;
    float attackCoef = 0, attackBase = 0;
    float decayCoef = 0, decayBase = 0;
    float releaseCoef = 0, releaseBase = 0;
    float sustain = 1;
    float sampleRate = 48000;
    float sustainGlide = 0.002f;  // per sample at 48 kHz (~10 ms)

    static constexpr float kAttackOvershoot = 0.3f;   // larger = straighter attack
    static constexpr float kDecayTarget = 0.0001f;    // decays reach ~-80 dB in their stage time

    static float coef(float seconds, float ratio, float sr) {
        return std::exp(-std::log((1.0f + ratio) / ratio) / std::max(seconds * sr, 1.0f));
    }

    void set(float a, float d, float s, float r, float sr) {
        sampleRate = sr;
        a = std::max(a, 0.0005f);
        d = std::max(d, 0.001f);
        r = std::max(r, 0.002f);
        sustain = clampf(s, 0.0f, 1.0f);
        attackCoef = coef(a, kAttackOvershoot, sr);
        attackBase = (1.0f + kAttackOvershoot) * (1.0f - attackCoef);
        decayCoef = coef(d, kDecayTarget, sr);
        decayBase = (sustain - kDecayTarget) * (1.0f - decayCoef);
        releaseCoef = coef(r, kDecayTarget, sr);
        releaseBase = -kDecayTarget * (1.0f - releaseCoef);
        sustainGlide = 1.0f - std::pow(1.0f - 0.002f, 48000.0f / std::max(sr, 1.0f));
    }

    void gate(bool on) {
        if (on) stage = Attack;
        else if (stage != Idle) stage = Release;
    }
    void reset() { stage = Idle; level = 0; }
    bool active() const { return stage != Idle; }

    inline float next() {
        switch (stage) {
            case Idle: break;
            case Attack:
                level = attackBase + level * attackCoef;
                if (level >= 1.0f) {
                    level = 1.0f;
                    stage = Decay;
                }
                break;
            case Decay:
                level = decayBase + level * decayCoef;
                if (level <= sustain) stage = Sustain;
                break;
            case Sustain: level += (sustain - level) * sustainGlide; break;  // glides when sustain moves
            case Release:
                level = releaseBase + level * releaseCoef;
                if (level <= 0.0f) {
                    level = 0.0f;
                    stage = Idle;
                }
                break;
        }
        return level;
    }
};

}  // namespace wr
