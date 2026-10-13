// Trance delay: ping-pong, stereo or mono lines with band-limited, gently saturated feedback,
// tape-style time glide, slow wow and input ducking. Times arrive in seconds (the engine resolves sync).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "dsp/util.hpp"
#include "params.hpp"

namespace wr {

struct Delay {
    void prepare(float sampleRate) {
        sr = sampleRate;
        modDepth = kModSec * sr;
        // Longest time plus wow depth plus the interpolator's look-around.
        size_t need = size_t(std::ceil(kMaxTime * sr + modDepth)) + 8, size = 1;
        while (size < need) size <<= 1;
        lineL.assign(size, 0.0f);
        lineR.assign(size, 0.0f);
        mask = uint32_t(size - 1);
        maxRead = double(kMaxTime * sr + modDepth);
        glideCoef = std::exp(-1.0 / (kGlideSec * double(sr)));

        fb.setTime(0.03f, sr);
        mix.setTime(0.02f, sr);
        width.setTime(0.03f, sr);
        mod.setTime(0.05f, sr);
        duck.setTime(0.03f, sr);
        lowCut.setTime(0.03f, sr / kCtrl);
        highCut.setTime(0.03f, sr / kCtrl);
        envAtk = 1.0f - std::exp(-1.0f / (0.010f * sr));
        envRel = 1.0f - std::exp(-1.0f / (0.250f * sr));
        modeStep = 1.0f / (kModeFadeSec * sr);
        reset();
    }

    void reset() {
        std::fill(lineL.begin(), lineL.end(), 0.0f);
        std::fill(lineR.begin(), lineR.end(), 0.0f);
        pos = 0;
        hpL.reset(); lpL.reset(); hpR.reset(); lpR.reset();
        env = 0;
        wowPhase = 0;
        wowPrev = wowNext = 0;
        rng = Rng(0x51ED2705u);
        rndValue = rndTarget = 0;
        rndCount = 0;
        modeGain = 1;
        primed = false;
    }

    void set(int mode, float timeL, float timeR, float feedback, float lowCutHz, float highCutHz,
             float mixAmt, float widthAmt, float modAmt, float duckAmt) {
        tgtMode = (mode == DelayStereo || mode == DelayMono) ? mode : DelayPingPong;
        tgtL = timeToSamples(timeL);
        tgtR = timeToSamples(timeR);
        fb.set(sane(feedback, 0, 1, 0) * kMaxLoopGain);
        lowCut.set(std::log2(sane(lowCutHz, 10, 24000, 20)));
        highCut.set(std::log2(sane(highCutHz, 10, 24000, 20000)));
        mix.set(sane(mixAmt, 0, 1, 0));
        width.set(sane(widthAmt, 0, 1, 1));
        mod.set(sane(modAmt, 0, 1, 0) * modDepth);
        duck.set(sane(duckAmt, 0, 1, 0));
        if (!primed) {
            // First set after a reset lands exactly, except mix, which fades in from dry (no step on enable).
            for (Smoother* s : {&fb, &lowCut, &highCut, &mix, &width, &mod, &duck}) s->reset(s->target);
            mix.value = 0;
            curMode = tgtMode;
            updateFilters();
            dL = std::max(tgtL - loopDelay, kMinRead);
            dR = curMode == DelayStereo ? std::max(tgtR - loopDelay, kMinRead) : tgtR;
            primed = true;
        }
    }

    void process(float* L, float* R, int n) {
        if (lineL.empty()) return;
        float* bl = lineL.data();
        float* br = lineR.data();
        for (int start = 0; start < n; start += kCtrl) {
            const int len = std::min(kCtrl, n - start);
            control(len);
            float wow = wowPrev;
            const float wowInc = (wowNext - wowPrev) / float(len);
            // Lines whose input is filtered read early by the filters' delay, so echoes stay on the grid.
            const double targetL = std::max(tgtL - loopDelay, kMinRead);
            const double targetR = curMode == DelayStereo ? std::max(tgtR - loopDelay, kMinRead) : tgtR;
            for (int i = start; i < start + len; ++i) {
                const float xl = clean(L[i]), xr = clean(R[i]);
                dL = glide(dL, targetL);
                dR = glide(dR, targetR);
                const float m = mod.next() * wow;  // opposite phase L/R widens the wow
                wow += wowInc;
                const float oL = read(bl, std::clamp(dL + double(m), kMinRead, maxRead));
                const float oR = read(br, std::clamp(dR - double(m), kMinRead, maxRead));
                const float g = fb.next();

                float wl, wr, inL, inR;
                if (curMode == DelayPingPong) {
                    // Each hop loses sqrt(feedback), so every echo is quieter than the one before while a
                    // full L-R round trip loses the feedback amount (the stereo mode's decay per line).
                    // It also halves the left lean of alternating echoes compared with a full loss per hop.
                    const float hop = std::sqrt(std::max(g, 0.0f));
                    inL = loop(hpL, lpL, 0.5f * (xl + xr) + hop * oR);
                    inR = undenorm(hop * oL);
                    // The left line carries the louder half of every echo pair, so ping-pong leans left
                    // by 10*log10(1/g) dB. Easing the left echoes by g^(1/4) halves that lean while every
                    // echo stays quieter than the one before (a full balance would make them pairs). It fades
                    // in over feedback 0..0.25, since at 0 the single left echo is all there is.
                    wl = oL * lerp(1.0f, std::sqrt(hop), std::min(1.0f, 4.0f * std::max(g, 0.0f)));
                    wr = oR;
                } else if (curMode == DelayStereo) {
                    inL = loop(hpL, lpL, xl + g * oL);
                    inR = loop(hpR, lpR, xr + g * oR);
                    wl = oL;
                    wr = oR;
                } else {
                    inL = loop(hpL, lpL, 0.5f * (xl + xr) + g * oL);
                    inR = 0;
                    wl = wr = oL;
                }

                // Mode changes rewire the loop: fade writes and output to zero, switch, fade back in.
                if (curMode != tgtMode) {
                    modeGain -= modeStep;
                    if (modeGain <= 0) {
                        modeGain = 0;
                        curMode = tgtMode;
                        hpR.reset(); lpR.reset();
                    }
                } else if (modeGain < 1) {
                    modeGain = std::min(1.0f, modeGain + modeStep);
                }
                bl[pos] = inL * modeGain;
                br[pos] = inR * modeGain;
                pos = (pos + 1) & mask;

                // Duck: up to -20 dB of wet while the dry input is loud, so echoes bloom in the gaps.
                const float a = std::max(std::fabs(xl), std::fabs(xr));
                env += (a > env ? envAtk : envRel) * (a - env);
                const float e2 = env * env;
                const float k = modeGain * std::exp2(-kDuckOct * duck.next() * e2 / (e2 + kDuckRef * kDuckRef));
                wl *= k;
                wr *= k;
                const float mid = 0.5f * (wl + wr), side = 0.5f * (wl - wr) * width.next();
                const float mx = mix.next();
                const float dry = std::min(1.0f, 2.0f * (1.0f - mx)), wet = std::min(1.0f, 2.0f * mx);
                L[i] = dry * L[i] + wet * (mid + side);
                R[i] = dry * R[i] + wet * (mid - side);
            }
        }
        // Let settled smoothers land exactly (mix 0 must be bit-transparent once settled).
        if (mix.settled()) mix.value = mix.target;
    }

private:
    static constexpr float kMaxTime = 4.0f;
    static constexpr float kModSec = 0.003f;      // wow depth at mod 1
    static constexpr float kWowHz = 0.4f;
    static constexpr double kGlideSec = 0.07;     // one-pole on the read time
    static constexpr double kMaxSlew = 0.5;       // read-time change per sample: tape pitch stays within -12..+7 st
    static constexpr double kMinRead = 3.0;       // Hermite needs two written samples ahead of the read point
    static constexpr float kMaxLoopGain = 1.0f;
    static constexpr float kHeadroom = 2.0f;      // saturation: -0.7 dB at full scale, bounds the loop at +-2
    static constexpr float kDuckRef = 0.1f;       // envelope at which half the duck range applies (-20 dBFS)
    static constexpr float kDuckOct = 3.3219281f; // 20 dB as a power of two
    static constexpr float kModeFadeSec = 0.01f;
    static constexpr int kCtrl = 32;              // control-rate interval (filters, wow)

    static float sane(float v, float lo, float hi, float def) { return std::isfinite(v) ? clampf(v, lo, hi) : def; }
    static float clean(float v) { return std::fabs(v) < 1e6f ? v : 0.0f; }  // keeps NaN/Inf out of the loop

    double timeToSamples(float sec) const {
        return std::clamp(double(sane(sec, 0, kMaxTime, 0.375f)) * double(sr), kMinRead, double(kMaxTime * sr));
    }

    double glide(double d, double target) const {
        return d + std::clamp((target - d) * (1.0 - glideCoef), -kMaxSlew, kMaxSlew);
    }

    // 4-point Hermite read `delay` samples behind the write head (delay >= kMinRead).
    float read(const float* buf, double delay) const {
        const double rp = double(pos) - delay;
        const double fl = std::floor(rp);
        const float t = float(rp - fl);
        const uint32_t i = uint32_t(int64_t(fl)) & mask;
        const float xm1 = buf[(i - 1) & mask], x0 = buf[i], x1 = buf[(i + 1) & mask], x2 = buf[(i + 2) & mask];
        const float c1 = 0.5f * (x1 - xm1);
        const float c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
        const float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
        return ((c3 * t + c2) * t + c1) * t + x0;
    }

    // Feedback path: band-limit, then soft-clip with headroom so feedback 1 sustains without running away.
    static float loop(Svf& hp, Svf& lp, float v) {
        v = lp.lowpass(hp.highpass(v));
        return undenorm(kHeadroom * fastTanh(v * (1.0f / kHeadroom)));
    }

    void updateFilters() {
        const float lo = std::exp2(lowCut.value), hi = std::exp2(highCut.value);
        hpL.set(lo, 0.7071f, sr); hpR.set(lo, 0.7071f, sr);
        lpL.set(hi, 0.7071f, sr); lpR.set(hi, 0.7071f, sr);
        // Group delay (samples) of the high-pass + low-pass pair at the centre of the passband's musical part
        // (clamped to 200 Hz..5 kHz): the analog 2-pole delay k*w*(w^2+W^2)/((w^2-W^2)^2+(k*W*w)^2) in
        // prewarped units, times the bilinear slope 1+tan^2. Both 2-pole shapes share it.
        const float k = 1.0f / 0.7071f;
        const float centre = std::sqrt(clampf(lo, 200.0f, 5000.0f) * clampf(hi, 200.0f, 5000.0f));
        const float G = std::tan(kPi * std::min(centre, 0.45f * sr) / sr), G2 = G * G;
        auto tau = [&](float fc) {
            const float g = std::tan(kPi * clampf(fc, 5.0f, 0.49f * sr) / sr), d = g * g - G2;
            return k * g * (g * g + G2) * (1.0f + G2) / (2.0f * (d * d + k * k * G2 * g * g));
        };
        loopDelay = double(tau(lo) + tau(hi));
    }

    void control(int len) {
        lowCut.next();
        highCut.next();
        updateFilters();
        // Wow: slow sine plus a little smoothed randomness, interpolated across the chunk.
        wowPrev = wowNext;
        wowPhase += double(len * kWowHz / sr);
        wowPhase -= std::floor(wowPhase);
        if ((rndCount -= len) <= 0) {
            rndTarget = rng.bipolar();
            rndCount = int(0.35f * sr);
        }
        rndValue += (rndTarget - rndValue) * std::min(1.0f, float(len) / (0.25f * sr));
        wowNext = 0.8f * std::sin(kTwoPi * float(wowPhase)) + 0.2f * rndValue;
    }

    float sr = 48000;
    std::vector<float> lineL, lineR;
    uint32_t mask = 0, pos = 0;
    double maxRead = 0, glideCoef = 0, loopDelay = 0;
    double dL = 0, dR = 0, tgtL = 0, tgtR = 0;
    int curMode = DelayPingPong, tgtMode = DelayPingPong;
    float modeGain = 1, modeStep = 0;
    Smoother fb, mix, width, mod, duck, lowCut, highCut;  // cutoffs smooth in log2(Hz) at control rate
    Svf hpL, lpL, hpR, lpR;
    float modDepth = 0, env = 0, envAtk = 0, envRel = 0;
    double wowPhase = 0;
    float wowPrev = 0, wowNext = 0, rndValue = 0, rndTarget = 0;
    int rndCount = 0;
    Rng rng;
    bool primed = false;
};

}  // namespace wr
