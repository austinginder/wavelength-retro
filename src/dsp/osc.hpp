// The unison oscillator: up to 9 detuned, panned copies of one oscillator type. Analog waves use
// polyBLEP, the chips use their own waveforms (dsp/chips.hpp) and FM runs the 4-operator stack
// (dsp/fm.hpp) per copy. The spread follows the JP-8000's uneven voice offsets.
#pragma once

#include <array>

#include "dsp/chips.hpp"
#include "dsp/fm.hpp"
#include "dsp/util.hpp"
#include "params.hpp"

namespace wr {

constexpr int kMaxUnison = 9;

inline float polyBlep(float t, float dt) {
    if (t < dt) {
        t /= dt;
        return t + t - t * t - 1.0f;
    }
    if (t > 1.0f - dt) {
        t = (t - 1.0f) / dt;
        return t * t + t + t + 1.0f;
    }
    return 0.0f;
}

inline float wrap01(float p) { return p - std::floor(p); }

// Band-limited saw at phase p (0..1) with increment dt.
inline float blepSaw(float p, float dt) { return 2.0f * p - 1.0f - polyBlep(p, dt); }
// A DC-free pulse that is high for the last `duty` of the cycle.
inline float blepPulse(float p, float dt, float duty) { return blepSaw(p, dt) - blepSaw(wrap01(p + duty), dt); }

inline float triangleWave(float p) { return 1.0f - 4.0f * std::fabs(p - 0.5f); }

// Pulse duty from the 0..1 PW knob: 50% (square) down to 4%.
inline float pulseDuty(float pw) { return 0.5f - 0.46f * clampf(pw, 0.0f, 1.0f); }
inline float chipDuty(int shape) {
    static const float duty[4] = {0.125f, 0.25f, 0.5f, 0.75f};
    return duty[std::clamp(shape, 0, 3)];
}

// Spread position (-1..1) of unison voice i of n. Seven voices use the JP-8000's measured offsets
// (normalised), which are slightly uneven and give the supersaw its shimmer.
inline float unisonPosition(int i, int n) {
    static const float jp[7] = {-1.0f, -0.5716f, -0.1775f, 0.0f, 0.1810f, 0.5650f, 0.9767f};
    if (n <= 1) return 0.0f;
    if (n == 7) return jp[i];
    float x = -1.0f + 2.0f * float(i) / float(n - 1);
    // a touch of fixed unevenness so the beating never lines up
    static const float jitter[kMaxUnison] = {0.0f, 0.06f, -0.04f, 0.03f, 0.0f, -0.05f, 0.04f, -0.02f, 0.0f};
    return clampf(x + (std::fabs(x) < 1.0f ? jitter[i] * (1.0f - std::fabs(x)) : 0.0f), -1.0f, 1.0f);
}

// Outer-voice detune in semitones for the 0..1 knob: gentle at first, wide at the top.
inline float detuneSemis(float d) { return 0.6f * d + 1.4f * d * d * d; }

// What one oscillator plays this control block (filled by the voice).
struct OscFrame {
    int type = OscSaw;
    float duty = 0.5f;          // pulse types
    int shape = 0;              // chip selector (already clamped to the type's range)
    const float* table = nullptr;  // stepped types
    int tableSize = 0;
    float noiseMul = 1;         // noise clock = increment x noiseMul
    bool shortNoise = false;
    const FmFrame* fm = nullptr;
    const float* fmEnv = nullptr;  // operator envelope levels this sample
};

struct UnisonOsc {
    std::array<float, kMaxUnison> phase{}, ratio{}, gainL{}, gainR{};
    std::array<float, kMaxUnison> noiseFrac{}, noiseHeld{};
    std::array<NesLfsr, kMaxUnison> nes{};
    std::array<SidLfsr, kMaxUnison> sid{};
    std::array<FmVoiceState, kMaxUnison> fm{};
    int count = 1;
    int centre = 0;  // index of the voice that carries the fundamental at full level
    bool wrapped = false;  // the centre voice wrapped this sample (sync source)
    float wrapTau = 0;     // samples since that wrap

    // Start phases: retrigged notes start from fixed spread phases (punchy, repeatable); free-running
    // notes start anywhere; the chips and FM key on from phase 0 like the hardware, every copy together
    // (their detune spreads them; spread phases would put short pulse notes out of phase left and right).
    void start(bool retrig, Rng& rng, bool keyOn = false) {
        static const float fixed[kMaxUnison] = {0.0f, 0.37f, 0.71f, 0.13f, 0.52f, 0.89f, 0.26f, 0.64f, 0.08f};
        for (int i = 0; i < kMaxUnison; ++i) {
            phase[i] = keyOn ? 0.0f : retrig ? fixed[i] : rng.unipolar();
            noiseFrac[i] = 0;
            noiseHeld[i] = 0;
            nes[i].reg = uint16_t(1 + (rng.nextU32() & 0x3FFF));
            sid[i].reg = 0x7FFFF8u ^ (rng.nextU32() & 0x7FFF00u);
            fm[i].reset(keyOn || retrig ? 0.0f : rng.unipolar());
        }
    }

    // Recomputes the per-voice pitch ratios and pan/level gains. blend = level of the side voices.
    // mirror swaps the stereo layout: alternate notes use it, so retriggered unisons (whose fixed start
    // phases put the same small imbalance on the same side every note) average out across a phrase.
    void configure(int n, float detune, float blend, float width, bool mirror = false) {
        count = std::clamp(n, 1, kMaxUnison);
        centre = count / 2;
        float spread = detuneSemis(clampf(detune, 0.0f, 1.0f));
        float sideLevel = clampf(blend, 0.0f, 1.0f);
        // the centre voice (odd counts) or the innermost pair (even counts) at full level, the rest at blend
        const int full = count == 1 ? 1 : (count & 1) ? 1 : 2;
        // power-normalise: unison voices are uncorrelated, so they sum by power
        float norm = 1.0f / std::sqrt(float(full) + float(count - full) * sideLevel * sideLevel);
        for (int i = 0; i < count; ++i) {
            float x = unisonPosition(i, count);
            ratio[i] = std::exp2(spread * x / 12.0f);
            bool inner = (count & 1) ? i == centre : (i == count / 2 - 1 || i == count / 2);
            float level = (count == 1 || inner) ? 1.0f : sideLevel;
            // voices pair up with their mirror (same |detune|) and each pair splits left/right, alternating
            // which side gets the flat one, so both sides carry the same spread and the same power
            int partner = count - 1 - i;
            float side = (std::min(i, partner) & 1) ? 1.0f : -1.0f;
            if (i > partner) side = -side;
            float pan = (count == 1 || i == partner) ? 0.0f : clampf(width, 0.0f, 1.0f) * std::fabs(x) * side;
            if (mirror) pan = -pan;
            float angle = (pan + 1.0f) * kPi * 0.25f;
            gainL[i] = level * norm * std::cos(angle) * 1.41421356f;
            gainR[i] = level * norm * std::sin(angle) * 1.41421356f;
        }
    }

    // One copy's sample at phase p with increment dt.
    inline float sample(const OscFrame& f, int i, float p, float dt) {
        switch (f.type) {
            case OscSaw: case OscSidSaw: return blepSaw(p, dt);
            case OscPulse: case OscSidPulse: case OscNesPulse: case OscGbPulse: case OscPsgSquare:
                return blepPulse(p, dt, f.duty);
            case OscTriangle: case OscSidTriangle: return triangleWave(p);
            case OscSine: return fastSin(p);
            case OscNesTriangle: case OscGbWave: case OscAyBuzz: return steppedSample(f.table, f.tableSize, p, dt);
            case OscNesNoise: {
                bool sm = f.shortNoise;
                NesLfsr& r = nes[i];
                return boxNoise(noiseFrac[i], noiseHeld[i], dt * f.noiseMul, [&] { return r.clock(sm); });
            }
            case OscSidNoise: {
                SidLfsr& r = sid[i];
                return boxNoise(noiseFrac[i], noiseHeld[i], dt * f.noiseMul, [&] { return r.clock(); });
            }
            case OscSidCombo: return sidCombo(f, p, dt);
            case OscFm: return fmTick(*f.fm, fm[i], dt, f.fmEnv);
        }
        return 0.0f;
    }

    // The SID's combined waveforms, bipolar: saw AND triangle (blurred), or a saw / triangle that only
    // sounds while the pulse is high.
    static inline float sidCombo(const OscFrame& f, float p, float dt) {
        const float th = 1.0f - f.duty;  // pulse is high from th to the end of the cycle
        auto sawTri = [](float x) {
            const float* t = sidSawTriTable();
            float fi = x * 1024.0f;
            int i = int(fi) & 1023;
            float fr = fi - std::floor(fi);
            return t[i] + (t[(i + 1) & 1023] - t[i]) * fr;
        };
        float y;
        switch (f.shape) {
            case 0: return (sawTri(p) - 0.12f) * 3.0f;  // saw + triangle: quiet and thin, as on the chip
            case 1: {                                  // pulse + triangle
                float tri = 1.0f - std::fabs(2.0f * p - 1.0f);
                y = p >= th ? tri : 0.0f;
                y += edge(p, th, dt, 1.0f - std::fabs(2.0f * th - 1.0f));
                return 2.0f * y - 0.5f;
            }
            case 2: {  // pulse + saw
                y = p >= th ? p : 0.0f;
                y += edge(p, th, dt, th);
                y += edge(p, 1.0f, dt, -1.0f);
                return 2.0f * y - 0.6f;
            }
            default: {  // all three
                y = p >= th ? sawTri(p) : 0.0f;
                return (y - 0.06f) * 4.0f;
            }
        }
    }
    // polyBLEP correction for a step of height h at phase e (also its copy one cycle on).
    static inline float edge(float p, float e, float dt, float h) {
        if (dt <= 0.0f) return 0.0f;
        float d = p - e;
        if (d < -0.5f) d += 1.0f;
        if (d > 0.5f) d -= 1.0f;
        float tau = d / dt;
        return (tau > -1.0f && tau < 1.0f) ? h * blepResidual(tau) : 0.0f;
    }

    // Renders one sample. baseInc = cycles per sample of the unshifted pitch; pm = phase modulation in
    // cycles (FM from Osc A). sync: reset every copy's phase when the sync source wrapped tau samples ago
    // (tau < 0: no sync). Returns the mono centre signal (used as the FM and ring source).
    inline float tick(const OscFrame& f, float baseInc, float pm, float syncTau, float& outL, float& outR) {
        float sumL = 0, sumR = 0, mono = 0;
        wrapped = false;
        const bool phaseBased = f.type != OscNesNoise && f.type != OscSidNoise && f.type != OscFm;
        for (int i = 0; i < count; ++i) {
            float dt = std::min(baseInc * ratio[i], 0.49f);
            float p = phase[i];
            float jump = 0;
            if (syncTau >= 0.0f && phaseBased) {
                // the source wrapped syncTau samples ago: this copy restarted from 0 then, and the step it
                // made there gets the after-edge half of a polyBLEP
                float at = wrap01(p - dt * syncTau);
                jump = sample(f, i, 0.0f, dt) - sample(f, i, at, dt);
                p = wrap01(dt * syncTau);
            }
            float s = sample(f, i, pm != 0.0f ? wrap01(p + pm) : p, dt);
            if (jump != 0.0f) s += jump * blepResidual(syncTau);
            sumL += s * gainL[i];
            sumR += s * gainR[i];
            if (i == centre) mono = s;
            p += dt;
            if (p >= 1.0f) {
                p -= 1.0f;
                if (i == centre) {
                    wrapped = true;
                    wrapTau = dt > 0.0f ? p / dt : 0.0f;
                }
            }
            phase[i] = p;
        }
        outL = sumL;
        outR = sumR;
        return mono;
    }

    float centrePhase() const { return phase[centre]; }
};

}  // namespace wr
