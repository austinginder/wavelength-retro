// The effects Retro adds to Trance's set: Lo-Fi (bit depth and sample-and-hold rate), Tape (a cassette
// or VHS deck: wow, flutter, worn highs, hiss), and the three stages Era's Modern section drives
// (Doubler, Glue, Air).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "dsp/util.hpp"
#include "fx/eq.hpp"

namespace wr {

inline float fxSane(float v, float lo, float hi, float def) { return std::isfinite(v) ? clampf(v, lo, hi) : def; }

// 4-point Hermite read from a power-of-two ring, delay samples behind pos (>= 2).
inline float ringRead(const float* b, uint32_t mask, uint32_t pos, float delay) {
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

// Lo-Fi: quantize to `bits` (fractional bits sweep smoothly) and hold each sample for 1/rate seconds,
// aliasing and all, like an early sampler or a console's sample channel.
struct Lofi {
    void prepare(float sampleRate) {
        sr = sampleRate;
        mix.setTime(0.02f, sr);
        reset();
    }
    void reset() {
        phase = 1;
        heldL = heldR = 0;
        primed = false;
    }
    void set(float bitsIn, float rateHz, float mixAmt) {
        bits = fxSane(bitsIn, 1, 16, 8);
        inc = fxSane(rateHz, 100, 192000, 48000) / sr;
        mix.set(fxSane(mixAmt, 0, 1, 1));
        if (!primed) {
            mix.reset(mix.target);
            primed = true;
        }
    }
    void process(float* L, float* R, int n) {
        const float levels = std::exp2(bits - 1.0f);
        auto q = [&](float x) { return std::round(clampf(x, -1.0f, 1.0f) * levels) / levels; };
        for (int i = 0; i < n; ++i) {
            phase += inc;
            if (phase >= 1.0f) {
                phase -= std::floor(phase);
                heldL = q(L[i]);
                heldR = q(R[i]);
            }
            float m = mix.next();
            L[i] += (heldL - L[i]) * m;
            R[i] += (heldR - R[i]) * m;
        }
    }

    float sr = 48000, bits = 8, inc = 1, phase = 1, heldL = 0, heldR = 0;
    Smoother mix;
    bool primed = false;
};

// Tape: a modulated delay for wow (slow, up to about 15 cents) and flutter (fast, a fraction of that),
// a high end that wears away with Age (plus a little head bump and saturation), and hiss that fades out
// a second or so after the music, so the plugin can still sleep.
struct Tape {
    void prepare(float sampleRate) {
        sr = sampleRate;
        size_t need = size_t(std::ceil(0.05f * sr)) + 8, size = 1;
        while (size < need) size <<= 1;
        bufL.assign(size, 0.0f);
        bufR.assign(size, 0.0f);
        mask = uint32_t(size - 1);
        envRel = std::exp(-1.0f / (1.2f * sr));
        reset();
    }
    void reset() {
        std::fill(bufL.begin(), bufL.end(), 0.0f);
        std::fill(bufR.begin(), bufR.end(), 0.0f);
        pos = 0;
        wowPhase = flutPhase = 0;
        drift = driftTarget = 0;
        driftCount = 0;
        lpL1.reset(); lpL2.reset(); lpR1.reset(); lpR2.reset(); bumpL.reset(); bumpR.reset();
        hissL.reset(); hissR.reset();
        env = 0;
        rng = Rng(0x7A9E5EEDu);
        primed = false;
    }
    void set(float wowAmt, float flutterAmt, float ageAmt, float hissAmt) {
        wow = fxSane(wowAmt, 0, 1, 0);
        flutter = fxSane(flutterAmt, 0, 1, 0);
        float age = fxSane(ageAmt, 0, 1, 0);
        hiss = fxSane(hissAmt, 0, 1, 0);
        float cut = 20000.0f * std::pow(4500.0f / 20000.0f, age);
        auto lp = SvfMix::lowpass(cut, 1.0f, sr);
        auto bump = SvfMix::lowShelf(110.0f, 2.5f * age, sr);
        if (!primed) {
            lpL1.jump(lp); lpL2.jump(lp); lpR1.jump(lp); lpR2.jump(lp); bumpL.jump(bump); bumpR.jump(bump);
            hissL.jump(SvfMix::highpass(300.0f, 1.0f, sr));
            hissR.jump(SvfMix::highpass(300.0f, 1.0f, sr));
            primed = true;
        } else {
            lpL1.glide(lp, 256); lpL2.glide(lp, 256); lpR1.glide(lp, 256); lpR2.glide(lp, 256);
            bumpL.glide(bump, 256); bumpR.glide(bump, 256);
        }
        drive = 1.0f + 1.5f * age;
    }
    void process(float* L, float* R, int n) {
        const float base = 0.008f * sr;
        const float wowDepth = 0.0028f * sr * wow * wow, flutDepth = 0.00008f * sr * flutter;
        const float wowInc = 0.55f / sr, flutInc = 6.8f / sr;
        const float hissGain = hiss > 0.0f ? dbToGain(-72.0f + 40.0f * hiss) : 0.0f;
        for (int i = 0; i < n; ++i) {
            // slowly wandering speed: a sine plus a smoothed random walk
            if (--driftCount <= 0) {
                driftTarget = rng.bipolar();
                driftCount = int(0.7f * sr);
            }
            drift += (driftTarget - drift) * (3.0f / sr);
            wowPhase += wowInc;
            if (wowPhase >= 1.0f) wowPhase -= 1.0f;
            flutPhase += flutInc;
            if (flutPhase >= 1.0f) flutPhase -= 1.0f;
            float d = base + wowDepth * (0.7f * std::sin(kTwoPi * wowPhase) + 0.5f * drift) +
                      flutDepth * std::sin(kTwoPi * flutPhase);
            bufL[pos] = L[i];
            bufR[pos] = R[i];
            float l = ringRead(bufL.data(), mask, pos, d), r = ringRead(bufR.data(), mask, pos, d);
            pos = (pos + 1) & mask;
            float a = std::max(std::fabs(L[i]), std::fabs(R[i]));
            env = a > env ? a : env * envRel;
            l = fastTanh(drive * bumpL.process(lpL2.process(lpL1.process(l)))) / drive;
            r = fastTanh(drive * bumpR.process(lpR2.process(lpR1.process(r)))) / drive;
            if (hissGain > 0.0f) {
                float g = hissGain * std::min(1.0f, env * 30.0f);
                l += hissL.process(rng.bipolar()) * g;
                r += hissR.process(rng.bipolar()) * g;
            }
            L[i] = l;
            R[i] = r;
        }
    }

    float sr = 48000, wow = 0, flutter = 0, hiss = 0, drive = 1;
    std::vector<float> bufL, bufR;
    uint32_t mask = 0, pos = 0;
    float wowPhase = 0, flutPhase = 0, drift = 0, driftTarget = 0;
    int driftCount = 0;
    float env = 0, envRel = 0.9999f;
    SvfMix lpL1, lpL2, lpR1, lpR2, bumpL, bumpR, hissL, hissR;
    Rng rng{0x7A9E5EEDu};
    bool primed = false;
};

// Doubler: the mid signal pitch-shifted a few cents up on the left and down on the right after a short
// delay (two crossfading taps per side), the classic way a modern mix makes one part sound like two.
struct Doubler {
    void prepare(float sampleRate) {
        sr = sampleRate;
        size_t need = size_t(std::ceil(0.08f * sr)) + 8, size = 1;
        while (size < need) size <<= 1;
        buf.assign(size, 0.0f);
        mask = uint32_t(size - 1);
        window = 0.035f * sr;
        amount.setTime(0.03f, sr);
        reset();
    }
    void reset() {
        std::fill(buf.begin(), buf.end(), 0.0f);
        pos = 0;
        phUp = 0;
        phDown = 0.5f;
        amount.reset(0);
    }
    void set(float amt) { amount.set(fxSane(amt, 0, 1, 0)); }
    bool idle() const { return amount.value < 1e-4f && amount.target < 1e-4f; }
    void process(float* L, float* R, int n) {
        const float shift = std::exp2(9.0f / 1200.0f) - 1.0f;  // 9 cents
        const float step = shift / window;
        const float baseUp = 0.014f * sr, baseDown = 0.014f * sr;
        for (int i = 0; i < n; ++i) {
            buf[pos] = 0.5f * (L[i] + R[i]);
            // pitch up: the delay shrinks; pitch down: it grows. Two taps half a window apart, sin/cos gains.
            phUp += step;
            if (phUp >= 1.0f) phUp -= 1.0f;
            phDown += step;
            if (phDown >= 1.0f) phDown -= 1.0f;
            float up = 0, down = 0;
            for (int k = 0; k < 2; ++k) {
                float fu = phUp + 0.5f * float(k);
                fu -= std::floor(fu);
                up += ringRead(buf.data(), mask, pos, baseUp + window * (1.0f - fu)) * std::sin(kPi * fu);
                float fd = phDown + 0.5f * float(k);
                fd -= std::floor(fd);
                down += ringRead(buf.data(), mask, pos, baseDown + window * fd) * std::sin(kPi * fd);
            }
            pos = (pos + 1) & mask;
            float a = amount.next();
            // the dry side loses a little as the copies come in, so the sum keeps its loudness
            float dry = 1.0f / std::sqrt(1.0f + 0.6f * a * a), wet = 0.75f * a * dry;
            L[i] = L[i] * dry + up * wet;
            R[i] = R[i] * dry + down * wet;
        }
    }

    float sr = 48000, window = 1000;
    std::vector<float> buf;
    uint32_t mask = 0, pos = 0;
    float phUp = 0, phDown = 0.5f;
    Smoother amount;
};

// Glue: gentle saturation into a stereo-linked RMS compressor (soft knee, up to 3:1), the bus
// processing that makes a part sit like a finished record. Automatic make-up holds the long-term level,
// so turning it up changes the feel, not the loudness.
struct Glue {
    void prepare(float sampleRate) {
        sr = sampleRate;
        atk = std::exp(-1.0f / (0.012f * sr));
        rel = std::exp(-1.0f / (0.15f * sr));
        slow = std::exp(-1.0f / (0.8f * sr));
        makeupGlide = 1.0f - std::exp(-1.0f / (0.3f * sr));
        amount.setTime(0.03f, sr);
        reset();
    }
    void reset() {
        rms = inPow = outPow = 0;
        makeup = 1;
        amount.reset(0);
    }
    void set(float amt) { amount.set(fxSane(amt, 0, 1, 0)); }
    bool idle() const { return amount.value < 1e-4f && amount.target < 1e-4f; }
    void process(float* L, float* R, int n) {
        for (int i = 0; i < n; ++i) {
            float a = amount.next();
            float d = 1.0f + 1.5f * a;
            float l = fastTanh(d * L[i]) / d, r = fastTanh(d * R[i]) / d;
            float p = 0.5f * (l * l + r * r);
            rms = p > rms ? p + (rms - p) * atk : p + (rms - p) * rel;
            float db = 10.0f * std::log10(rms + 1e-12f);
            const float thr = -20.0f, knee = 6.0f;
            float ratio = 1.0f + 2.0f * a, over = db - thr, cut = 0;
            if (over > knee * 0.5f) cut = over * (1.0f - 1.0f / ratio);
            else if (over > -knee * 0.5f) {
                float x = over + knee * 0.5f;
                cut = (1.0f - 1.0f / ratio) * x * x / (2.0f * knee);
            }
            float g = dbToGain(-cut);
            l *= g;
            r *= g;
            // make-up: the slow power in over the slow power out, within +-9 dB
            float pin = 0.5f * (L[i] * L[i] + R[i] * R[i]), pout = 0.5f * (l * l + r * r);
            inPow = pin + (inPow - pin) * slow;
            outPow = pout + (outPow - pout) * slow;
            if (inPow > 1e-9f) {
                float want = clampf(std::sqrt(inPow / std::max(outPow, 1e-12f)), 0.35f, 2.8f);
                makeup += (want - makeup) * makeupGlide;
            }
            L[i] += (l * makeup - L[i]) * a;
            R[i] += (r * makeup - R[i]) * a;
        }
    }

    float sr = 48000, atk = 0, rel = 0, slow = 0, makeupGlide = 0, rms = 0, inPow = 0, outPow = 0, makeup = 1;
    Smoother amount;
};

// Air: a high shelf (9 kHz) for a modern top end.
struct Air {
    void prepare(float sampleRate) {
        sr = sampleRate;
        reset();
    }
    void reset() {
        l.reset();
        r.reset();
        l.jump(SvfMix::highShelf(9000.0f, 0.0f, sr));
        r.jump(SvfMix::highShelf(9000.0f, 0.0f, sr));
        gainDb = 0;
    }
    void set(float amt) {
        float db = 6.0f * fxSane(amt, 0, 1, 0);
        if (std::fabs(db - gainDb) < 0.01f) return;
        gainDb = db;
        auto c = SvfMix::highShelf(9000.0f, db, sr);
        l.glide(c, 256);
        r.glide(c, 256);
    }
    bool idle() const { return gainDb < 0.01f && l.idle(); }
    void process(float* L, float* R, int n) {
        for (int i = 0; i < n; ++i) {
            L[i] = l.process(L[i]);
            R[i] = r.process(R[i]);
        }
    }

    float sr = 48000, gainDb = 0;
    SvfMix l, r;
};

}  // namespace wr
