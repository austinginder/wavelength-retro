// Stereo chorus: two modulated taps per channel (quadrature LFO phases across L/R, slightly detuned rates so
// the movement never repeats exactly). The wet path is high-passed so the low end stays mono and focused.
// Ensemble mode is the Juno-60's: the mono sum through one short delay per side, swept in opposite
// directions by a triangle LFO and darkened like a bucket brigade. String mode is a string machine's
// ensemble (Solina, ARP Omni): three taps a third of a cycle apart, a slow sweep with a faster shimmer
// on top, spread across the stereo field.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "dsp/util.hpp"

namespace wr {

struct Chorus {
    void prepare(float sampleRate) {
        sr = sampleRate;
        size_t need = size_t(std::ceil((kCentreMs + kSweepMs) * 0.001f * sr)) + 8, size = 1;
        while (size < need) size <<= 1;
        bufL.assign(size, 0.0f);
        bufR.assign(size, 0.0f);
        mask = uint32_t(size - 1);
        centre = kCentreMs * 0.001f * sr;
        sweep = kSweepMs * 0.001f * sr;
        hpL.set(kWetLowCut, 0.7071f, sr);
        hpR.set(kWetLowCut, 0.7071f, sr);
        lpL.set(kEnsembleTone, 0.7071f, sr);
        lpR.set(kEnsembleTone, 0.7071f, sr);
        centreE = kEnsembleCentreMs * 0.001f * sr;
        sweepE = kEnsembleSweepMs * 0.001f * sr;
        modeStep = 1.0f / (0.01f * sr);
        rate.setTime(0.05f, sr / kCtrl);
        depth.setTime(0.05f, sr / kCtrl);
        mix.setTime(0.02f, sr);
        reset();
    }

    void reset() {
        std::fill(bufL.begin(), bufL.end(), 0.0f);
        std::fill(bufR.begin(), bufR.end(), 0.0f);
        pos = 0;
        hpL.reset();
        hpR.reset();
        lpL.reset();
        lpR.reset();
        mode = wantMode;
        modeGain = 1;
        for (int k = 0; k < kTaps; ++k) phase[k] = kPhase[k];
        primed = false;
    }

    // mode 0 = classic chorus, 1 = ensemble (Juno)
    void set(float rateHz, float depthAmt, float mixAmt, int modeIn = 0) {
        wantMode = std::clamp(modeIn, 0, 2);
        if (!primed) mode = wantMode;
        rate.set(std::log2(sane(rateHz, 0.01f, 20.0f, 0.4f)));
        depth.set(sane(depthAmt, 0, 1, 0.5f));
        mix.set(sane(mixAmt, 0, 1, 0));
        if (!primed) {
            // First set after a reset lands exactly, except mix, which fades in from dry (no step on enable).
            rate.reset(rate.target);
            depth.reset(depth.target);
            mix.value = 0;
            for (int k = 0; k < kTaps; ++k) tapEnd[k] = tapDelay(k);
            primed = true;
        }
    }

    void process(float* L, float* R, int n) {
        if (bufL.empty()) return;
        float* bl = bufL.data();
        float* br = bufR.data();
        for (int start = 0; start < n; start += kCtrl) {
            const int count = std::min(kCtrl, n - start);
            control(count);
            for (int i = start; i < start + count; ++i) {
                // a mode change fades the wet out, switches, and fades it back in (10 ms each way)
                if (mode != wantMode) {
                    modeGain -= modeStep;
                    if (modeGain <= 0) {
                        modeGain = 0;
                        mode = wantMode;
                        lpL.reset();
                        lpR.reset();
                        for (int k = 0; k < kTaps; ++k) tap[k] = tapEnd[k] = tapDelay(k);
                    }
                } else if (modeGain < 1) {
                    modeGain = std::min(1.0f, modeGain + modeStep);
                }
                for (int k = 0; k < kTaps; ++k) tap[k] += tapInc[k];
                float wl, wr;
                if (mode == 1) {
                    bl[pos] = 0.5f * (clean(L[i]) + clean(R[i]));
                    br[pos] = 0;
                    wl = hpL.highpass(lpL.lowpass(read(bl, tap[0])));
                    wr = hpR.highpass(lpR.lowpass(read(bl, tap[2])));
                } else if (mode == 2) {
                    // three taps 120 degrees apart: left gets 0 and 1, right 1 and 2, so the middle tap
                    // is shared and the image stays coherent
                    bl[pos] = 0.5f * (clean(L[i]) + clean(R[i]));
                    br[pos] = 0;
                    const float t0 = read(bl, tap[0]), t1 = read(bl, tap[1]), t2 = read(bl, tap[2]);
                    wl = hpL.highpass(lpL.lowpass(0.6f * (t0 + 0.7f * t1)));
                    wr = hpR.highpass(lpR.lowpass(0.6f * (t2 + 0.7f * t1)));
                } else {
                    bl[pos] = clean(L[i]);
                    br[pos] = clean(R[i]);
                    // Two taps per side at opposite LFO phases; 1/sqrt(2) keeps the wet near unity power.
                    wl = hpL.highpass(0.70710678f * (read(bl, tap[0]) + read(bl, tap[1])));
                    wr = hpR.highpass(0.70710678f * (read(br, tap[2]) + read(br, tap[3])));
                }
                wl *= modeGain;
                wr *= modeGain;
                pos = (pos + 1) & mask;
                const float mx = mix.next();
                const float dry = std::min(1.0f, 2.0f * (1.0f - mx)), wet = std::min(1.0f, 2.0f * mx);
                L[i] = dry * L[i] + wet * wl;
                R[i] = dry * R[i] + wet * wr;
            }
        }
        if (mix.settled()) mix.value = mix.target;
    }

private:
    static constexpr int kTaps = 4;  // L: 0, 1; R: 2, 3
    static constexpr int kCtrl = 16;
    static constexpr float kCentreMs = 9.0f;
    static constexpr float kSweepMs = 5.5f;   // peak-to-peak at depth 1: 6.25..11.75 ms
    static constexpr float kWetLowCut = 120.0f;
    static constexpr float kEnsembleCentreMs = 3.5f;  // Juno-60: about 1.66 .. 5.35 ms
    static constexpr float kEnsembleSweepMs = 3.7f;
    static constexpr float kEnsembleTone = 7500.0f;   // the bucket brigade's dull top
    static constexpr float kStringCentreMs = 6.0f;
    static constexpr float kPhase[kTaps] = {0.0f, 0.5f, 0.25f, 0.75f};
    static constexpr float kRateMul[kTaps] = {1.0f, 1.037f, 0.968f, 1.021f};

    static float sane(float v, float lo, float hi, float def) { return std::isfinite(v) ? clampf(v, lo, hi) : def; }
    static float clean(float v) { return std::fabs(v) < 1e6f ? v : 0.0f; }

    float tapDelay(int k) const {
        if (mode == 2) {
            if (k > 2) return centre;
            // a slow sweep plus a shimmer at about 6x its rate, each tap a third of a cycle on
            const float ph = phase[0] + float(k) / 3.0f, sh = phase[3] * 6.0f + float(k) / 3.0f;
            return kStringCentreMs * 0.001f * sr *
                   (1.0f + depth.value * (0.45f * std::sin(kTwoPi * ph) + 0.12f * std::sin(kTwoPi * sh)));
        }
        if (mode == 1) {  // one triangle LFO, opposite directions left and right
            float t = 1.0f - 4.0f * std::fabs(phase[0] - 0.5f);
            float d = 0.5f * sweepE * depth.value * t;
            return k < 2 ? centreE + d : centreE - d;
        }
        return centre + 0.5f * sweep * depth.value * std::sin(kTwoPi * phase[k]);
    }

    void control(int count) {
        rate.next();
        depth.next();
        const float inc = std::exp2(rate.value) * float(count) / sr;
        for (int k = 0; k < kTaps; ++k) {
            phase[k] += inc * kRateMul[k];
            phase[k] -= std::floor(phase[k]);
            tap[k] = tapEnd[k];
            tapEnd[k] = tapDelay(k);
            tapInc[k] = (tapEnd[k] - tap[k]) / float(count);
        }
    }

    // 4-point Hermite read; the current sample is already written, so delay must be >= 2.
    float read(const float* b, float delay) const {
        const float rp = float(pos) - delay;
        const float fl = std::floor(rp);
        const float t = rp - fl;
        const uint32_t i = uint32_t(int32_t(fl)) & mask;
        const float xm1 = b[(i - 1) & mask], x0 = b[i], x1 = b[(i + 1) & mask], x2 = b[(i + 2) & mask];
        const float c1 = 0.5f * (x1 - xm1);
        const float c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
        const float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
        return ((c3 * t + c2) * t + c1) * t + x0;
    }

    float sr = 48000;
    std::vector<float> bufL, bufR;
    uint32_t mask = 0, pos = 0;
    float centre = 0, sweep = 0;
    float phase[kTaps] = {}, tap[kTaps] = {}, tapEnd[kTaps] = {}, tapInc[kTaps] = {};
    Smoother rate, depth, mix;  // rate smooths in log2(Hz); rate and depth tick at control rate
    Svf hpL, hpR, lpL, lpR;
    float centreE = 0, sweepE = 0, modeGain = 1, modeStep = 0;
    int mode = 0, wantMode = 0;
    bool primed = false;
};

}  // namespace wr
