// Six-stage stereo phaser: first-order TPT allpasses swept exponentially around 1 kHz (200 Hz..5 kHz at full
// depth), R channel's LFO 90 degrees ahead, feedback from the last stage back to the input.
#pragma once

#include <algorithm>
#include <cmath>

#include "dsp/util.hpp"

namespace wr {

struct Phaser {
    void prepare(float sampleRate) {
        sr = sampleRate;
        rate.setTime(0.05f, sr / kCtrl);
        depth.setTime(0.05f, sr / kCtrl);
        feedback.setTime(0.03f, sr);
        mix.setTime(0.02f, sr);
        fbHpL.set(kFbLowCut, sr);
        fbHpR.set(kFbLowCut, sr);
        reset();
    }

    void reset() {
        for (int k = 0; k < kStages; ++k) sL[k] = sR[k] = 0;
        fbL = fbR = 0;
        fbHpL.reset();
        fbHpR.reset();
        phase = 0;
        primed = false;
    }

    void set(float rateHz, float depthAmt, float feedbackAmt, float mixAmt) {
        rate.set(std::log2(sane(rateHz, 0.005f, 20.0f, 0.2f)));
        depth.set(sane(depthAmt, 0, 1, 0.6f));
        feedback.set(sane(feedbackAmt, 0, 1, 0) * kMaxFeedback);
        mix.set(sane(mixAmt, 0, 1, 0));
        if (!primed) {
            // First set after a reset lands exactly, except mix, which fades in from dry (no step on enable).
            for (Smoother* s : {&rate, &depth, &feedback, &mix}) s->reset(s->target);
            mix.value = 0;
            coefL = coefFor(phase);
            coefR = coefFor(phase + 0.25f);
            primed = true;
        }
    }

    void process(float* L, float* R, int n) {
        for (int start = 0; start < n; start += kCtrl) {
            const int count = std::min(kCtrl, n - start);
            // Sweep at control rate; the allpass coefficient ramps linearly across the chunk.
            rate.next();
            depth.next();
            phase += std::exp2(rate.value) * float(count) / sr;
            phase -= std::floor(phase);
            const float incL = (coefFor(phase) - coefL) / float(count);
            const float incR = (coefFor(phase + 0.25f) - coefR) / float(count);
            for (int i = start; i < start + count; ++i) {
                coefL += incL;
                coefR += incR;
                const float g = feedback.next();
                const float yl = chain(sL, coefL, clean(L[i]) + g * fbL);
                const float yr = chain(sR, coefR, clean(R[i]) + g * fbR);
                // The feedback path is high-passed (no bass build-up) and soft-limited (bounded resonance).
                fbL = undenorm(kFbHeadroom * fastTanh(fbHpL.highpass(yl) * (1.0f / kFbHeadroom)));
                fbR = undenorm(kFbHeadroom * fastTanh(fbHpR.highpass(yr) * (1.0f / kFbHeadroom)));
                // Keep the wet's average power constant as feedback raises the resonant peaks.
                const float comp = std::sqrt(1.0f - g * g);
                const float wl = comp * yl, wr = comp * yr;
                const float mx = mix.next();
                const float dry = std::min(1.0f, 2.0f * (1.0f - mx)), wet = std::min(1.0f, 2.0f * mx);
                L[i] = dry * L[i] + wet * wl;
                R[i] = dry * R[i] + wet * wr;
            }
        }
        if (mix.settled()) mix.value = mix.target;
    }

private:
    static constexpr int kStages = 6;
    static constexpr int kCtrl = 16;
    static constexpr float kCentreHz = 1000.0f;    // geometric centre of 200 Hz..5 kHz
    static constexpr float kSweepRatio = 5.0f;     // full depth reaches centre * 5^(+-1)
    static constexpr float kMaxFeedback = 0.85f;
    static constexpr float kFbLowCut = 80.0f;
    static constexpr float kFbHeadroom = 4.0f;

    static float sane(float v, float lo, float hi, float def) { return std::isfinite(v) ? clampf(v, lo, hi) : def; }
    static float clean(float v) { return std::fabs(v) < 1e6f ? v : 0.0f; }

    // TPT one-pole gain G = g / (1 + g) for the stage cutoff at this LFO phase (sine sweep in log frequency).
    float coefFor(float ph) const {
        const float hz = kCentreHz * std::pow(kSweepRatio, depth.value * std::sin(kTwoPi * ph));
        const float g = std::tan(kPi * std::min(hz, 0.45f * sr) / sr);
        return g / (1.0f + g);
    }

    // Six first-order allpasses (2 * lowpass - input) sharing one coefficient.
    static float chain(float* s, float G, float x) {
        for (int k = 0; k < kStages; ++k) {
            const float v = (x - s[k]) * G;
            const float lp = v + s[k];
            s[k] = undenorm(lp + v);
            x = 2.0f * lp - x;
        }
        return x;
    }

    float sr = 48000;
    float sL[kStages] = {}, sR[kStages] = {};
    float fbL = 0, fbR = 0, coefL = 0, coefR = 0;
    float phase = 0;
    OnePole fbHpL, fbHpR;
    Smoother rate, depth, feedback, mix;  // rate smooths in log2(Hz); rate and depth tick at control rate
    bool primed = false;
};

}  // namespace wr
