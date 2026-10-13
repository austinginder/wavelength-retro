// Hall reverb: wet high-pass, predelay, allpass diffusion, then an 8-line feedback delay network with per-line
// damping and RT60-derived gains. A permuted Hadamard mix, an allpass inside each line and slow length
// modulation keep the tail smooth rather than metallic. With a gate time set, the wet output is keyed
// by the input and cut that long after it stops: the 80s gated reverb.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "dsp/util.hpp"

namespace wr {

struct Reverb {
    void prepare(float sampleRate) {
        sr = sampleRate;
        modDepth = kModSamples48k * sr / 48000.0f;
        size_t need = size_t(std::ceil(kLineMs[kLines - 1] * 0.001f * kScaleMax * sr + modDepth)) + 8;
        lineSize = 1;
        while (lineSize < need) lineSize <<= 1;
        lineMask = uint32_t(lineSize - 1);
        lines.assign(lineSize * kLines, 0.0f);
        maxLen = float(lineSize) - modDepth - 8.0f;

        need = size_t(std::ceil(kMaxPredelay * sr)) + 8;
        size_t preSize = 1;
        while (preSize < need) preSize <<= 1;
        preMask = uint32_t(preSize - 1);
        preL.assign(preSize, 0.0f);
        preR.assign(preSize, 0.0f);
        maxPre = float(kMaxPredelay * sr);
        preGlide = 1.0f - std::exp(-1.0f / (0.08f * sr));

        for (int c = 0; c < 2; ++c)
            for (int k = 0; k < kDiffusers; ++k) {
                Allpass& ap = diff[c][k];
                ap.buf.assign(size_t(std::max(1L, std::lround(kDiffMs[c][k] * 0.001f * sr))), 0.0f);
                ap.g = kDiffGain[k];
            }
        for (int i = 0; i < kLines; ++i) {
            loopAp[i].buf.assign(size_t(std::max(1L, std::lround(kLoopApMs[i] * 0.001f * sr))), 0.0f);
            loopAp[i].g = kLoopApGain;
            loopApLen[i] = float(loopAp[i].buf.size());
            modInc[i] = kModHz[i] * kCtrl / sr;
            len[i] = kLineMs[i] * 0.001f * sr;  // sane lengths even if process() runs before the first set()
        }

        const float ctrlRate = sr / kCtrl;
        size.setTime(0.15f, ctrlRate);
        decay.setTime(0.1f, ctrlRate);
        damp.setTime(0.05f, ctrlRate);
        lowCut.setTime(0.03f, ctrlRate);
        mix.setTime(0.02f, sr);
        width.setTime(0.03f, sr);
        dcL.setSampleRate(sr);
        dcR.setSampleRate(sr);
        keyRel = std::exp(-1.0f / (0.02f * sr));
        gateOpen = 1.0f - std::exp(-1.0f / (0.001f * sr));
        gateClose = 1.0f - std::exp(-1.0f / (0.012f * sr));
        reset();
    }

    void reset() {
        std::fill(lines.begin(), lines.end(), 0.0f);
        std::fill(preL.begin(), preL.end(), 0.0f);
        std::fill(preR.begin(), preR.end(), 0.0f);
        for (auto& ch : diff)
            for (Allpass& ap : ch) {
                std::fill(ap.buf.begin(), ap.buf.end(), 0.0f);
                ap.idx = 0;
            }
        for (int i = 0; i < kLines; ++i) {
            std::fill(loopAp[i].buf.begin(), loopAp[i].buf.end(), 0.0f);
            loopAp[i].idx = 0;
            damper[i].reset();
            modPhase[i] = float(i) / kLines;
        }
        linePos = prePos = 0;
        hpL.reset(); hpR.reset(); dcL.reset(); dcR.reset();
        key = 0;
        holdLeft = 0;
        gateGain = 1;
        primed = false;
    }

    // size 0..1, decay = RT60 seconds, predelay seconds, damp 0..1, lowCutHz on the wet input, mix, width.
    void set(float sizeAmt, float decaySec, float predelaySec, float dampAmt, float lowCutHz, float mixAmt,
             float widthAmt, float gateSec = 0) {
        gateHold = sane(gateSec, 0, 2, 0) * sr;
        size.set(sane(sizeAmt, 0, 1, 0.5f));
        decay.set(std::log2(sane(decaySec, 0.1f, 60.0f, 3.0f)));
        preTarget = std::clamp(sane(predelaySec, 0, kMaxPredelay, 0) * sr, kMinPre, maxPre);
        damp.set(sane(dampAmt, 0, 1, 0.4f));
        lowCut.set(std::log2(sane(lowCutHz, 10, 20000, 20)));
        mix.set(sane(mixAmt, 0, 1, 0));
        width.set(sane(widthAmt, 0, 1, 1));
        if (!primed) {
            // First set after a reset lands exactly, except mix, which fades in from dry (no step on enable).
            for (Smoother* s : {&size, &decay, &damp, &lowCut, &mix, &width}) s->reset(s->target);
            mix.value = 0;
            preDelay = preTarget;
            const float scale = sizeScale();
            for (int i = 0; i < kLines; ++i) {
                len[i] = kLineMs[i] * 0.001f * sr * scale;
                readEnd[i] = len[i] + modDepth * std::sin(kTwoPi * modPhase[i]);
            }
            primed = true;
        }
    }

    void process(float* L, float* R, int n) {
        if (lines.empty()) return;
        for (int start = 0; start < n; start += kCtrl) {
            const int count = std::min(kCtrl, n - start);
            control(count);
            for (int i = start; i < start + count; ++i) {
                // Wet input: high-pass, predelay (tape-style glide), diffusion.
                preL[prePos] = undenorm(hpL.highpass(clean(L[i])));
                preR[prePos] = undenorm(hpR.highpass(clean(R[i])));
                preDelay += std::clamp((preTarget - preDelay) * preGlide, -0.5f, 0.5f);
                float inL = readPre(preL.data(), preDelay), inR = readPre(preR.data(), preDelay);
                prePos = (prePos + 1) & preMask;
                for (int k = 0; k < kDiffusers; ++k) {
                    inL = diff[0][k].process(inL);
                    inR = diff[1][k].process(inR);
                }
                inL *= inGain;
                inR *= inGain;

                // FDN: read, diffuse, damp, decay gain, Hadamard mix, inject, write to a permuted line.
                float o[kLines], v[kLines];
                for (int k = 0; k < kLines; ++k) {
                    readPos[k] += readInc[k];
                    o[k] = readLine(k, readPos[k]);
                    v[k] = damper[k].lowpass(loopAp[k].process(o[k])) * gain[k];
                }
                hadamard(v);
                float* base = lines.data();
                for (int k = 0; k < kLines; ++k) {
                    // inject L into the even lines and R into the odd ones (the lines each output side
                    // taps), by the line written to, not the Hadamard row it comes from
                    const int line = kPerm[k];
                    const float sign = (k & 2) ? -1.0f : 1.0f;
                    const float x = v[k] + sign * ((line & 1) ? inR : inL);
                    base[size_t(line) * lineSize + linePos] = undenorm(x);
                }
                linePos = (linePos + 1) & lineMask;

                // Each output side taps its own four lines; width via mid/side.
                float wl = dcL.process(0.5f * (o[0] - o[2] + o[4] - o[6]));
                float wr = dcR.process(0.5f * (o[1] - o[3] + o[5] - o[7]));
                if (gateHold > 0.0f) {
                    // keyed by the dry input: open at once, held, then shut in a few milliseconds
                    const float a = std::max(std::fabs(L[i]), std::fabs(R[i]));
                    key = a > key ? a : key * keyRel;
                    if (key > kGateThreshold) holdLeft = gateHold;
                    else if (holdLeft > 0.0f) holdLeft -= 1.0f;
                    const float target = holdLeft > 0.0f ? 1.0f : 0.0f;
                    gateGain += (target - gateGain) * (target > gateGain ? gateOpen : gateClose);
                    wl *= gateGain;
                    wr *= gateGain;
                } else {
                    gateGain = 1;
                }
                const float mid = 0.5f * (wl + wr), side = 0.5f * (wl - wr) * width.next();
                const float mx = mix.next();
                const float dry = std::min(1.0f, 2.0f * (1.0f - mx)), wet = std::min(1.0f, 2.0f * mx);
                L[i] = dry * L[i] + wet * (mid + side);
                R[i] = dry * R[i] + wet * (mid - side);
            }
        }
        if (mix.settled()) mix.value = mix.target;
    }

private:
    static constexpr int kLines = 8;
    static constexpr int kDiffusers = 4;
    static constexpr int kCtrl = 16;
    // Base line lengths (ms), mutually prime-ish; size scales them by kScaleMin..kScaleMax.
    static constexpr float kLineMs[kLines] = {26.3f, 31.7f, 37.1f, 43.9f, 51.7f, 60.7f, 71.9f, 89.3f};
    static constexpr float kScaleMin = 0.35f, kScaleMax = 1.5f;
    static constexpr float kModHz[kLines] = {0.23f, 0.31f, 0.37f, 0.47f, 0.53f, 0.67f, 0.79f, 0.97f};
    static constexpr float kModSamples48k = 12.0f;  // +-0.25 ms: a few cents of drift, enough to blur modes
    // Hadamard alone is its own inverse, so energy keeps returning to the line it left (audible flutter at
    // each line's length); routing its outputs through this permutation breaks those short cycles.
    static constexpr int kPerm[kLines] = {3, 6, 1, 4, 7, 2, 5, 0};
    static constexpr float kLoopApMs[kLines] = {3.1f, 4.3f, 5.3f, 3.7f, 6.1f, 4.7f, 7.3f, 5.9f};
    static constexpr float kLoopApGain = 0.5f;
    static constexpr float kDiffMs[2][kDiffusers] = {{4.77f, 3.59f, 12.73f, 9.31f}, {4.97f, 3.37f, 13.19f, 8.89f}};
    static constexpr float kDiffGain[kDiffusers] = {0.75f, 0.75f, 0.625f, 0.625f};
    static constexpr float kMaxPredelay = 0.25f;
    static constexpr float kMinPre = 2.0f;        // write-then-read Hermite needs two samples behind the head
    static constexpr float kLenSlew = 0.25f;      // max line-length change per sample when size moves
    static constexpr float kInGain = 0.6f;        // calibrated so wet sits near the dry level (see input gain)
    static constexpr float kGateThreshold = 0.004f;  // about -48 dBFS

    struct Allpass {
        std::vector<float> buf;
        size_t idx = 0;
        float g = 0.5f;
        float process(float x) {
            const float d = buf[idx];
            const float w = undenorm(x - g * d);
            buf[idx] = w;
            if (++idx == buf.size()) idx = 0;
            return d + g * w;
        }
    };

    static float sane(float v, float lo, float hi, float def) { return std::isfinite(v) ? clampf(v, lo, hi) : def; }
    static float clean(float v) { return std::fabs(v) < 1e6f ? v : 0.0f; }
    float sizeScale() const { return kScaleMin + (kScaleMax - kScaleMin) * size.value; }

    static float hermite(float xm1, float x0, float x1, float x2, float t) {
        const float c1 = 0.5f * (x1 - xm1);
        const float c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
        const float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
        return ((c3 * t + c2) * t + c1) * t + x0;
    }

    // Read behind the write head; the current sample is not written yet, so delay must be >= 3.
    float readLine(int k, float delay) const {
        const float* b = lines.data() + size_t(k) * lineSize;
        const float rp = float(linePos) - delay;
        const float fl = std::floor(rp);
        const uint32_t i = uint32_t(int32_t(fl)) & lineMask;
        return hermite(b[(i - 1) & lineMask], b[i], b[(i + 1) & lineMask], b[(i + 2) & lineMask], rp - fl);
    }

    // Predelay is written before it is read, so two samples behind the head is the minimum.
    float readPre(const float* b, float delay) const {
        const float rp = float(prePos) - delay;
        const float fl = std::floor(rp);
        const uint32_t i = uint32_t(int32_t(fl)) & preMask;
        return hermite(b[(i - 1) & preMask], b[i], b[(i + 1) & preMask], b[(i + 2) & preMask], rp - fl);
    }

    static void hadamard(float* x) {
        for (int h = 1; h < kLines; h <<= 1)
            for (int i = 0; i < kLines; i += h << 1)
                for (int j = i; j < i + h; ++j) {
                    const float a = x[j], b = x[j + h];
                    x[j] = a + b;
                    x[j + h] = a - b;
                }
        for (int i = 0; i < kLines; ++i) x[i] *= 0.35355339f;  // 1/sqrt(8): orthogonal, energy-preserving
    }

    void control(int count) {
        size.next();
        decay.next();
        damp.next();
        lowCut.next();
        const float lc = std::exp2(lowCut.value);
        hpL.set(lc, 0.7071f, sr);
        hpR.set(lc, 0.7071f, sr);

        // Line lengths follow size (slew-limited: the tail glides in pitch rather than jumping), plus slow
        // modulation; read positions ramp linearly across the chunk.
        const float scale = sizeScale(), slew = kLenSlew * float(count);
        const float rt60 = std::exp2(decay.value) * sr;
        float meanLen = 0;
        for (int k = 0; k < kLines; ++k) {
            const float target = std::min(kLineMs[k] * 0.001f * sr * scale, maxLen);
            len[k] += std::clamp(target - len[k], -slew, slew);
            modPhase[k] += modInc[k] * float(count) / kCtrl;
            modPhase[k] -= std::floor(modPhase[k]);
            readPos[k] = readEnd[k];
            readEnd[k] = std::max(3.0f, len[k] + modDepth * std::sin(kTwoPi * modPhase[k]));
            readInc[k] = (readEnd[k] - readPos[k]) / float(count);
            // The allpass adds its length to the loop on average (its gain is 1 at every frequency).
            gain[k] = std::pow(10.0f, -3.0f * (len[k] + loopApLen[k]) / rt60);
            meanLen += len[k] + loopApLen[k];
        }
        meanLen /= kLines;

        // Steady-state wet power grows with RT60 / mean line length; take a quarter-power of it back out so
        // long decays get bigger without getting much louder.
        inGain = kInGain * std::pow(rt60 / (13.8f * meanLen), -0.25f);
        damper[0].set(18000.0f * std::pow(1500.0f / 18000.0f, damp.value), sr);
        for (int k = 1; k < kLines; ++k) damper[k].g = damper[0].g;
    }

    float sr = 48000;
    std::vector<float> lines, preL, preR;
    size_t lineSize = 0;
    uint32_t lineMask = 0, linePos = 0, preMask = 0, prePos = 0;
    float maxLen = 0, maxPre = kMinPre, modDepth = 0;
    float preDelay = kMinPre, preTarget = kMinPre, preGlide = 0;
    Allpass diff[2][kDiffusers], loopAp[kLines];
    float len[kLines] = {}, readPos[kLines] = {}, readEnd[kLines] = {}, readInc[kLines] = {};
    float gain[kLines] = {}, modPhase[kLines] = {}, modInc[kLines] = {}, loopApLen[kLines] = {};
    float inGain = 0;
    OnePole damper[kLines];  // TPT: the cutoff is the true -3 dB point, so damp 0 is nearly flat
    Smoother size, decay, damp, lowCut, mix, width;  // decay and lowCut smooth in log2 at control rate
    Svf hpL, hpR;
    DcBlocker dcL, dcR;
    float gateHold = 0, holdLeft = 0, key = 0, keyRel = 0, gateGain = 1, gateOpen = 0, gateClose = 0;
    bool primed = false;
};

}  // namespace wr
