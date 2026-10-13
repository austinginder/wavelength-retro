// Distortion for gritty leads, acid lines, psy basses and hoovers. Soft, Hard, Tube and Fold shape at
// 2x through polyphase IIR half-bands; Crush stays at the base rate (its aliasing is the point).
// Make-up gain is a fixed per-type curve over drive, the tone control is a low-pass below 0.5 and a
// high shelf above, and the dry path gets the oversampler's allpass phase so partial mixes don't comb.
#pragma once

#include <algorithm>
#include <cmath>

#include "dsp/util.hpp"
#include "fx/eq.hpp"
#include "params.hpp"

namespace wr {

// Elliptic half-band H(z) = (A0(z^2) + z^-1 A1(z^2)) / 2 built from first-order allpasses
// (Valenzuela-Constantinides). At 2x 48 kHz: flat to 22 kHz, >= 96 dB down from 28 kHz.
// Even-index coefficients form A0, odd-index ones A1.
constexpr int kHalfbandCoefs = 6;
constexpr float kHalfband[kHalfbandCoefs] = {0.0441933818f, 0.1642268396f, 0.3308067610f,
                                             0.5151584521f, 0.7021120239f, 0.8949148845f};

// Both branches, stepped once per base-rate sample (z^2 at 2x is z at 1x).
struct HalfbandBranches {
    float x1[kHalfbandCoefs] = {}, y1[kHalfbandCoefs] = {};
    void reset() {
        std::fill(x1, x1 + kHalfbandCoefs, 0.0f);
        std::fill(y1, y1 + kHalfbandCoefs, 0.0f);
    }
    inline void tick(float& a, float& b) {
        for (int i = 0; i < kHalfbandCoefs; i += 2) {
            float ya = undenorm(kHalfband[i] * (a - y1[i]) + x1[i]);
            float yb = undenorm(kHalfband[i + 1] * (b - y1[i + 1]) + x1[i + 1]);
            x1[i] = a;
            y1[i] = a = ya;
            x1[i + 1] = b;
            y1[i + 1] = b = yb;
        }
    }
};

// One sample in, two out (gain 1).
struct Upsampler2x {
    HalfbandBranches br;
    void reset() { br.reset(); }
    inline void process(float x, float& out0, float& out1) {
        out0 = out1 = x;
        br.tick(out0, out1);
    }
};

// Two samples in, one out. Up then down with nothing between is exactly the allpass A0(z) A1(z):
// unity magnitude, ~2.7 samples of group delay at low frequencies.
struct Downsampler2x {
    HalfbandBranches br;
    void reset() { br.reset(); }
    inline float process(float in0, float in1) {
        float a = in1, b = in0;
        br.tick(a, b);
        return 0.5f * (a + b);
    }
};

// A0(z) A1(z) on its own, for the dry path.
struct HalfbandAllpass {
    float x1[kHalfbandCoefs] = {}, y1[kHalfbandCoefs] = {};
    void reset() {
        std::fill(x1, x1 + kHalfbandCoefs, 0.0f);
        std::fill(y1, y1 + kHalfbandCoefs, 0.0f);
    }
    inline float process(float x) {
        for (int i = 0; i < kHalfbandCoefs; ++i) {
            float y = undenorm(kHalfband[i] * (x - y1[i]) + x1[i]);
            x1[i] = x;
            y1[i] = x = y;
        }
        return x;
    }
};

// Static curves (the test harness also runs them without oversampling) --------------------------

// Clip at 1 with a quadratic knee over 0.9..1.1 (continuous slope).
inline float distHard(float x) {
    constexpr float kKnee = 0.1f;
    float a = std::fabs(x);
    if (a <= 1.0f - kKnee) return x;
    float d = a - (1.0f - kKnee);
    return std::copysign(a >= 1.0f + kKnee ? 1.0f : a - d * d * (0.25f / kKnee), x);
}

// sin(pi/2 x): a triangle fold into [-1, 1] then an odd polynomial (error < 4e-6).
inline float distFold(float x) {
    float p = (x + 1.0f) * 0.25f;
    p -= std::floor(p);
    float t = 1.0f - std::fabs(4.0f * p - 2.0f);
    float t2 = t * t;
    return t * (1.5707963f + t2 * (-0.6459641f + t2 * (0.0796926f + t2 * (-0.0046818f + t2 * 0.0001604f))));
}

// Asymmetric: the positive half saturates first, giving even harmonics (DC is removed later).
inline float distTube(float x, float bias, float tanhBias) { return fastTanh(x + bias) - tanhBias; }

inline float distShape(int type, float x, float bias, float tanhBias) {
    switch (type) {
        case DistHard: return distHard(x);
        case DistTube: return distTube(x, bias, tanhBias);
        case DistFold: return distFold(x);
        default: return fastTanh(x);
    }
}

// Make-up gain in dB at drive 0, 1/8, ..., 1 per type: output RMS matches the input's for a 110 Hz
// saw at -12 dBFS peak (tools/fxtest_dyn --calibrate). A saturated output's level no longer follows
// the input, so hotter material comes out quieter than it went in at high drive and quieter
// material louder. Crush keeps its level by itself and gets none.
constexpr float kDistCompDb[5][9] = {
    {0.11f, -4.22f, -8.28f, -11.72f, -14.12f, -15.41f, -16.04f, -16.37f, -16.56f},  // Soft
    {-0.26f, -4.51f, -8.77f, -12.93f, -14.94f, -15.78f, -16.21f, -16.44f, -16.57f},  // Hard
    {-5.45f, -9.14f, -12.23f, -14.45f, -15.64f, -16.16f, -16.43f, -16.57f, -16.65f},  // Tube
    {-3.77f, -6.64f, -9.37f, -11.84f, -13.77f, -14.66f, -13.88f, -13.48f, -13.91f},  // Fold
    {0, 0, 0, 0, 0, 0, 0, 0, 0},                                                    // Crush
};

inline float distCompDb(int type, float drive) {
    float p = clampf(drive, 0.0f, 1.0f) * 8.0f;
    int i = std::min(int(p), 7);
    return lerp(kDistCompDb[type][i], kDistCompDb[type][i + 1], p - float(i));
}

// Everything the drive knob sets, for one type.
struct DistParams {
    float pre = 1, comp = 1, bias = 0, tanhBias = 0;  // shaping types
    float step = 0, invStep = 0, hold = 1;              // Crush: quantiser step, hold length (samples)
};

// Drive maps to +0..36 dB of pre-gain, except Fold, which stops at +24 dB: past ~8 folds per half
// cycle the folder output is wideband noise that no 2x oversampler keeps in band.
inline DistParams distParams(int type, float drive) {
    DistParams p;
    p.comp = dbToGain(distCompDb(type, drive));
    if (type == DistCrush) {
        float bits = 12.0f - 9.0f * drive;
        p.step = std::exp2(1.0f - bits);  // full scale [-1, 1] in 2^bits levels
        p.invStep = std::exp2(bits - 1.0f);
        p.hold = std::exp2(4.0f * drive);  // 1x .. 16x sample-and-hold
    } else {
        p.pre = dbToGain((type == DistFold ? 24.0f : 36.0f) * drive);
        if (type == DistTube) {
            p.bias = 0.15f + 0.6f * drive;
            p.tanhBias = fastTanh(p.bias);
        }
    }
    return p;
}

// Bit depth and sample-rate reduction. Mid-tread rounding so silence stays silent; the hold length
// is fractional, so the reduced rate glides with drive instead of stepping.
struct Crusher {
    float held = 0, phase = 16;
    float inc = 1;  // 48 kHz samples per sample, so the reduced rate is the same at any sample rate
    void reset() {
        held = 0;
        phase = 16;  // take the first sample immediately
    }
    inline float process(float x, const DistParams& p) {
        phase += inc;
        if (phase >= p.hold) {
            phase -= p.hold;
            if (phase >= p.hold) phase = 0;
            held = std::floor(x * p.invStep + 0.5f) * p.step;
        }
        return held;
    }
};

struct Distortion {
    static constexpr int kSub = 16;           // tone coefficient update interval
    static constexpr float kFadeSec = 0.01f;  // crossfade between types

    struct Channel {
        Upsampler2x up;
        Downsampler2x down;
        HalfbandAllpass align;
        Crusher crush;
        Svf dc;               // 25 Hz high-pass: removes DC and the bias that follows note envelopes
        SvfMix pre, post;     // per-type voicing around the shaper
        SvfMix tone;
        void reset() {
            up.reset();
            down.reset();
            align.reset();
            crush.reset();
            dc.reset();
            pre.reset();
            post.reset();
            tone.reset();
        }
    };

    float sr = 48000;
    Channel ch[2];
    Smoother drive, tone, mix;
    int type = DistSoft, prevType = DistSoft, wantType = DistSoft;
    float fade = 1, fadeStep = 1;
    DistParams cur, prev;
    bool fresh = true;

    void prepare(float sampleRate) {
        sr = sampleRate;
        drive.setTime(0.01f, sr);
        mix.setTime(0.01f, sr);
        tone.setTime(0.02f, sr / kSub);
        fadeStep = 1.0f / (kFadeSec * sr);
        for (Channel& c : ch) {
            c.dc.set(25.0f, 0.7071f, sr);
            c.crush.inc = 48000.0f / sr;
        }
        reset();
    }

    void reset() {
        for (Channel& c : ch) c.reset();
        fade = 1;
        fresh = true;
    }

    void set(int typeIn, float driveIn, float toneIn, float mixIn) {
        auto unit = [](float v) { return v >= 0.0f ? std::min(v, 1.0f) : 0.0f; };  // NaN -> 0
        wantType = std::clamp(typeIn, int(DistSoft), int(DistCrush));
        drive.set(unit(driveIn));
        tone.set(unit(toneIn));
        mix.set(unit(mixIn));
        if (fresh) {
            type = prevType = wantType;
            fade = 1;
            drive.reset(drive.target);
            tone.reset(tone.target);
            mix.reset(mix.target);
            cur = distParams(type, drive.value);
            for (Channel& c : ch) {
                c.tone.jump(toneCoefs(tone.value, sr));
                c.pre.jump(preCoefs(type, sr));
                c.post.jump(postCoefs(type, sr));
            }
            fresh = false;
        }
    }

    void process(float* L, float* R, int n) {
        float* io[2] = {L, R};
        for (int i0 = 0; i0 < n; i0 += kSub) {
            if (Eq::advance(tone)) {
                SvfMix::Coefs to = toneCoefs(tone.value, sr);
                for (Channel& c : ch) {
                    if (c.tone.idle()) c.tone.reset();
                    c.tone.glide(to, kSub);
                }
            }
            for (int i = i0, end = std::min(i0 + kSub, n); i < end; ++i) {
                if (fade >= 1.0f && wantType != type) startFade();
                bool fading = fade < 1.0f;
                if (Eq::advance(drive) || fading) {
                    cur = distParams(type, drive.value);
                    if (fading) prev = distParams(prevType, drive.value);
                }
                float f = 1.0f;  // weight of the current type
                if (fading) f = fade = std::min(1.0f, fade + fadeStep);
                Eq::advance(mix);
                bool osCur = type != DistCrush, osPrev = fading && prevType != DistCrush;
                bool crCur = !osCur, crPrev = fading && prevType == DistCrush;
                for (int c = 0; c < 2; ++c) {
                    Channel& s = ch[c];
                    float x = io[c][i];
                    float dry = s.align.process(x);
                    float wetOs = 0, wetCr = 0;
                    if (osCur || osPrev) {
                        float e, o;
                        s.up.process(s.pre.idle() ? x : s.pre.process(x), e, o);
                        if (osCur && osPrev) {
                            e = lerp(shape(prevType, prev, e), shape(type, cur, e), f);
                            o = lerp(shape(prevType, prev, o), shape(type, cur, o), f);
                        } else {
                            int t = osCur ? type : prevType;
                            const DistParams& p = osCur ? cur : prev;
                            e = shape(t, p, e);
                            o = shape(t, p, o);
                        }
                        wetOs = s.down.process(e, o);
                        if (!s.post.idle()) wetOs = s.post.process(wetOs);
                    }
                    if (crCur || crPrev) {
                        // Crush works on the aligned dry signal, so every type shares one phase.
                        const DistParams& p = crCur ? cur : prev;
                        wetCr = s.crush.process(dry, p) * p.comp;
                    }
                    float wet;
                    if (!fading) wet = osCur ? wetOs : wetCr;
                    else if (osCur && osPrev) wet = wetOs;
                    else wet = osCur ? lerp(wetCr, wetOs, f) : lerp(wetOs, wetCr, f);
                    wet = s.dc.highpass(wet);
                    if (!s.tone.idle()) wet = s.tone.process(wet);
                    io[c][i] = dry + (wet - dry) * mix.value;
                }
            }
        }
        // A non-finite input poisons the filter states for good; start them over.
        for (Channel& c : ch)
            if (!std::isfinite(c.align.y1[0] + c.up.br.y1[0] + c.down.br.y1[0] + c.dc.ic1 + c.tone.ic2 +
                               c.pre.ic2 + c.post.ic2))
                c.reset();
    }

    static inline float shape(int t, const DistParams& p, float x) {
        return distShape(t, x * p.pre, p.bias, p.tanhBias) * p.comp;
    }

    // One type change at a time; a request that arrives mid-fade starts when this one ends.
    void startFade() {
        prevType = type;
        type = wantType;
        fade = 0;
        prev = cur;
        cur = distParams(type, drive.value);
        const int fadeSamples = std::max(1, int(kFadeSec * sr));
        for (Channel& c : ch) {
            if (c.pre.idle()) c.pre.reset();  // an idle filter's state is stale
            if (c.post.idle()) c.post.reset();
            c.pre.glide(preCoefs(type, sr), fadeSamples);
            c.post.glide(postCoefs(type, sr), fadeSamples);
            if (prevType == DistCrush) {  // the oversampled path sat idle: drop its stale state
                c.up.reset();
                c.down.reset();
            }
            if (type == DistCrush) c.crush.reset();
        }
    }

    // Voicing, so the types differ in more than their curve: Hard emphasises the highs into the
    // clipper and gives half back (a bright, biting fuzz); Tube drives the lows harder and rounds off
    // the top (fat and warm, with its even harmonics). Soft and Fold are left as they are.
    static SvfMix::Coefs preCoefs(int t, float sampleRate) {
        if (t == DistHard) return SvfMix::highShelf(1500.0f, 10.0f, sampleRate);
        if (t == DistTube) return SvfMix::lowShelf(220.0f, 8.0f, sampleRate);
        return SvfMix::highShelf(1500.0f, 0.0f, sampleRate);
    }
    static SvfMix::Coefs postCoefs(int t, float sampleRate) {
        if (t == DistHard) return SvfMix::highShelf(1500.0f, -5.0f, sampleRate);
        if (t == DistTube) return SvfMix::highShelf(3000.0f, -7.0f, sampleRate);
        return SvfMix::highShelf(1500.0f, 0.0f, sampleRate);
    }

    // Tone: below 0.5 a Butterworth low-pass sweeping 1.2 -> 20 kHz that fades into the unfiltered
    // signal over the last fifth of its travel (so 0.5 is exactly flat); above, a 3 kHz high shelf
    // up to +6 dB.
    static SvfMix::Coefs toneCoefs(float t, float sampleRate) {
        if (t > 0.5f) return SvfMix::highShelf(3000.0f, (t - 0.5f) * 12.0f, sampleRate);
        float s = 2.0f * t;
        float hz = std::min(1200.0f * std::pow(20000.0f / 1200.0f, s), 0.45f * sampleRate);
        float u = clampf((s - 0.8f) * 5.0f, 0.0f, 1.0f);
        return SvfMix::lowpass(hz, 1.0f - u * u * (3.0f - 2.0f * u), sampleRate);
    }
};

}  // namespace wr
