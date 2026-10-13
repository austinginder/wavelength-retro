// Master EQ: 12 dB/oct Butterworth low cut, low shelf (220 Hz), high shelf (4 kHz), 12 dB/oct
// Butterworth high cut. Every stage is one TPT state-variable filter whose coefficients glide per
// sample, so parameters can move freely without zipper. Neutral settings are exact unity: idle
// stages are skipped entirely.
#pragma once

#include <algorithm>
#include <cmath>

#include "dsp/util.hpp"

namespace wr {

// TPT state-variable filter (Zavalishin/Simper) with the output mixed from input, band and low:
// y = m0 * in + m1 * band + m2 * low. One structure covers both cuts, both shelves and the fades in
// and out of bypass; (m0, m1, m2) = (1, 0, 0) passes the input bit for bit.
struct SvfMix {
    struct Coefs {
        float a1 = 0, a2 = 0, a3 = 0, m0 = 1, m1 = 0, m2 = 0;
    };
    static constexpr float kButterworthK = 1.41421356f;  // 1/Q: flattest passband, no shelf overshoot

    float ic1 = 0, ic2 = 0;
    Coefs c, step, target;
    int left = 0;  // samples of glide remaining

    static float warp(float hz, float sampleRate) {
        return std::tan(kPi * clampf(hz, 5.0f, sampleRate * 0.49f) / sampleRate);
    }
    static Coefs make(float g, float m0, float m1, float m2) {
        Coefs r;
        r.a1 = 1.0f / (1.0f + g * (g + kButterworthK));
        r.a2 = g * r.a1;
        r.a3 = g * r.a2;
        r.m0 = m0;
        r.m1 = m1;
        r.m2 = m2;
        return r;
    }
    // Cuts; amount 0..1 fades from the plain input to the full filter.
    static Coefs highpass(float hz, float amount, float sampleRate) {
        return make(warp(hz, sampleRate), 1.0f, -amount * kButterworthK, -amount);
    }
    static Coefs lowpass(float hz, float amount, float sampleRate) {
        return make(warp(hz, sampleRate), 1.0f - amount, 0.0f, amount);
    }
    // Shelves: g is scaled by sqrt(A) so the corner (half the gain in dB) stays at hz.
    static Coefs lowShelf(float hz, float gainDb, float sampleRate) {
        float A = std::pow(10.0f, gainDb / 40.0f);
        return make(warp(hz, sampleRate) / std::sqrt(A), 1.0f, kButterworthK * (A - 1.0f), A * A - 1.0f);
    }
    static Coefs highShelf(float hz, float gainDb, float sampleRate) {
        float A = std::pow(10.0f, gainDb / 40.0f);
        return make(warp(hz, sampleRate) * std::sqrt(A), A * A, kButterworthK * (1.0f - A) * A, 1.0f - A * A);
    }

    void reset() { ic1 = ic2 = 0; }
    bool idle() const { return left == 0 && c.m0 == 1.0f && c.m1 == 0.0f && c.m2 == 0.0f; }
    void jump(const Coefs& to) {
        c = target = to;
        left = 0;
    }
    // Linear glide to `to` over `samples`; ends exactly on it.
    void glide(const Coefs& to, int samples) {
        float inv = 1.0f / float(samples);
        target = to;
        step = {(to.a1 - c.a1) * inv, (to.a2 - c.a2) * inv, (to.a3 - c.a3) * inv,
                (to.m0 - c.m0) * inv, (to.m1 - c.m1) * inv, (to.m2 - c.m2) * inv};
        left = samples;
    }

    inline float process(float v0) {
        if (left > 0) {
            if (--left == 0) {
                c = target;
            } else {
                c.a1 += step.a1;
                c.a2 += step.a2;
                c.a3 += step.a3;
                c.m0 += step.m0;
                c.m1 += step.m1;
                c.m2 += step.m2;
            }
        }
        float v3 = v0 - ic2;
        float v1 = c.a1 * ic1 + c.a2 * v3;
        float v2 = ic2 + c.a2 * ic1 + c.a3 * v3;
        ic1 = undenorm(2 * v1 - ic1);
        ic2 = undenorm(2 * v2 - ic2);
        return c.m0 * v0 + c.m1 * v1 + c.m2 * v2;
    }
};

struct Eq {
    static constexpr float kLowShelfHz = 220.0f, kHighShelfHz = 4000.0f;
    static constexpr int kSub = 16;  // parameter smoothing step; coefficients glide across it

    float sr = 48000;
    SvfMix lowCut[2], lowShelf[2], highShelf[2], highCut[2];
    // Cutoffs glide in octaves, gains in dB; the cut stages fade in and out of bypass.
    Smoother lcOct, hcOct, lowDb, highDb, lcOn, hcOn;
    bool fresh = true;

    void prepare(float sampleRate) {
        sr = sampleRate;
        for (Smoother* s : {&lcOct, &hcOct, &lowDb, &highDb, &lcOn, &hcOn}) s->setTime(0.02f, sr / kSub);
        reset();
    }

    void reset() {
        clearState();
        fresh = true;  // the next set() lands on its values instead of gliding to them
    }

    void clearState() {
        for (int c = 0; c < 2; ++c)
            for (SvfMix* f : {&lowCut[c], &lowShelf[c], &highShelf[c], &highCut[c]}) f->reset();
    }

    void set(float lowCutHz, float lowGainDb, float highGainDb, float highCutHz) {
        bool lcBypass = !(lowCutHz > 10.5f);  // also catches NaN
        bool hcBypass = !(highCutHz < 21900.0f);
        lcOct.set(std::log2(clampf(lcBypass ? 10.0f : lowCutHz, 10.0f, 1000.0f)));
        hcOct.set(std::log2(clampf(hcBypass ? 21900.0f : highCutHz, 1000.0f, 21900.0f)));
        lowDb.set(std::isfinite(lowGainDb) ? clampf(lowGainDb, -12.0f, 12.0f) : 0.0f);
        highDb.set(std::isfinite(highGainDb) ? clampf(highGainDb, -12.0f, 12.0f) : 0.0f);
        lcOn.set(lcBypass ? 0.0f : 1.0f);
        hcOn.set(hcBypass ? 0.0f : 1.0f);
        if (fresh) {
            for (Smoother* s : {&lcOct, &hcOct, &lowDb, &highDb, &lcOn, &hcOn}) s->reset(s->target);
            for (int c = 0; c < 2; ++c) {
                lowCut[c].jump(lowCutCoefs());
                lowShelf[c].jump(lowShelfCoefs());
                highShelf[c].jump(highShelfCoefs());
                highCut[c].jump(highCutCoefs());
            }
            fresh = false;
        }
    }

    void process(float* L, float* R, int n) {
        float* io[2] = {L, R};
        for (int i0 = 0; i0 < n; i0 += kSub) {
            int m = std::min(kSub, n - i0);
            bool lc = advance(lcOct), hc = advance(hcOct);
            lc = advance(lcOn) || lc;
            hc = advance(hcOn) || hc;
            if (lc) retarget(lowCut, lowCutCoefs());
            if (advance(lowDb)) retarget(lowShelf, lowShelfCoefs());
            if (advance(highDb)) retarget(highShelf, highShelfCoefs());
            if (hc) retarget(highCut, highCutCoefs());
            // Both channels share coefficients, so they idle together. An idle stage restarts from
            // silence; its glide away from unity hides that.
            SvfMix* stages[4] = {lowCut, lowShelf, highShelf, highCut};
            bool on[4];
            for (int s = 0; s < 4; ++s) {
                on[s] = !stages[s][0].idle();
                if (!on[s]) {
                    stages[s][0].reset();
                    stages[s][1].reset();
                }
            }
            // Sample-major over both channels and all stages: the recurrences overlap in the pipeline.
            for (int i = i0; i < i0 + m; ++i) {
                float l = io[0][i], r = io[1][i];
                for (int s = 0; s < 4; ++s)
                    if (on[s]) {
                        l = stages[s][0].process(l);
                        r = stages[s][1].process(r);
                    }
                io[0][i] = l;
                io[1][i] = r;
            }
        }
        // A non-finite input poisons the filter states for good; start them over.
        for (int c = 0; c < 2; ++c)
            if (!std::isfinite(lowCut[c].ic2 + lowShelf[c].ic2 + highShelf[c].ic2 + highCut[c].ic2)) clearState();
    }

    SvfMix::Coefs lowCutCoefs() const { return SvfMix::highpass(std::exp2(lcOct.value), lcOn.value, sr); }
    SvfMix::Coefs lowShelfCoefs() const { return SvfMix::lowShelf(kLowShelfHz, lowDb.value, sr); }
    SvfMix::Coefs highShelfCoefs() const { return SvfMix::highShelf(kHighShelfHz, highDb.value, sr); }
    SvfMix::Coefs highCutCoefs() const { return SvfMix::lowpass(std::exp2(hcOct.value), hcOn.value, sr); }

    static void retarget(SvfMix* f, const SvfMix::Coefs& to) {
        f[0].glide(to, kSub);
        f[1].glide(to, kSub);
    }

    // One smoother step; snaps when close so neutral settings land exactly. False once settled.
    static bool advance(Smoother& s) {
        if (s.value == s.target) return false;
        s.next();
        if (s.settled()) s.value = s.target;
        return true;
    }
};

}  // namespace wr
