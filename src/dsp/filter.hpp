// The voice filters, after the synths they come from: a zero-delay-feedback 4-pole ladder (Moog,
// Prophet, Jupiter), the Juno's softer OTA ladder, the Oberheim SEM's 12 dB state-variable filter, the
// Korg MS-20's screaming Sallen-Key, the C64 SID's mild 12 dB multimode, and a formant filter. One
// instance per channel.
#pragma once

#include "dsp/util.hpp"
#include "params.hpp"

namespace wr {

// Vowel: three formant band-passes (alto formants, Csound's table) morphing u -> o -> a -> e -> i as the
// cutoff rises from 200 Hz to 4 kHz, so a sweep "says" the vowels and calls sound sung, not filtered.
struct Formants {
    static constexpr int kVowels = 5;
    // per vowel: F1..F3 in Hz, gains in dB, bandwidths in Hz
    static constexpr float freq[kVowels][3] = {
        {325, 700, 2530}, {450, 800, 2830}, {800, 1150, 2800}, {400, 1600, 2700}, {350, 1700, 2700}};
    static constexpr float gainDb[kVowels][3] = {{0, -12, -30}, {0, -9, -16}, {0, -4, -20}, {0, -24, -30}, {0, -20, -30}};
    static constexpr float width[kVowels][3] = {{50, 60, 170}, {70, 80, 100}, {80, 90, 120}, {60, 80, 120}, {50, 100, 120}};

    float a1[3] = {}, a2[3] = {}, a3[3] = {}, k[3] = {}, gain[3] = {};

    // position 0..4 between the vowels; res 0..1 sharpens the formants
    void set(float position, float res, float sampleRate) {
        position = clampf(position, 0.0f, float(kVowels - 1));
        int i = std::min(int(position), kVowels - 2);
        float t = position - float(i);
        float sharpen = 0.6f + 1.2f * res;
        for (int b = 0; b < 3; ++b) {
            float f = lerp(freq[i][b], freq[i + 1][b], t);
            float bw = lerp(width[i][b], width[i + 1][b], t);
            float g = std::tan(kPi * clampf(f, 20.0f, sampleRate * 0.45f) / sampleRate);
            k[b] = bw / (f * sharpen);
            a1[b] = 1.0f / (1.0f + g * (g + k[b]));
            a2[b] = g * a1[b];
            a3[b] = g * a2[b];
            gain[b] = dbToGain(lerp(gainDb[i][b], gainDb[i + 1][b], t));
        }
    }
    // cutoff 200 Hz .. 4 kHz -> vowel position 0..4
    static float position(float cutoffHz) { return 4.0f * std::log2(std::max(cutoffHz, 1.0f) / 200.0f) / std::log2(20.0f); }
};

struct VoiceFilter {
    // ladder state
    float s1 = 0, s2 = 0, s3 = 0, s4 = 0;
    // svf state
    float ic1 = 0, ic2 = 0;
    // Korg 35 (MS-20) state: two low-passes and the high-pass in the feedback path
    float k1 = 0, k2 = 0, kh = 0;
    // formant states
    float f1[3] = {}, f2[3] = {};

    void reset() {
        s1 = s2 = s3 = s4 = ic1 = ic2 = k1 = k2 = kh = 0;
        for (int b = 0; b < 3; ++b) f1[b] = f2[b] = 0;
    }

    inline float vowel(float x, const Formants& fm, float drive) {
        float in = drive > 1.0f ? fastTanh(x * drive) / std::sqrt(drive) * 1.2f : x;
        float out = 0;
        for (int b = 0; b < 3; ++b) {
            float v3 = in - f2[b];
            float v1 = fm.a1[b] * f1[b] + fm.a2[b] * v3;
            float v2 = f2[b] + fm.a2[b] * f1[b] + fm.a3[b] * v3;
            f1[b] = undenorm(2.0f * v1 - f1[b]);
            f2[b] = undenorm(2.0f * v2 - f2[b]);
            out += fm.k[b] * v1 * fm.gain[b];  // k * band = unity gain at the formant
        }
        return out * 3.2f;  // narrow formants pass less energy than a low-pass: keep the level comparable
    }

    // g = tan(pi * fc / fs), interpolated per sample by the caller. res 0..1, drive = linear pre-gain.
    inline float process(int type, float x, float g, float res, float drive) {
        switch (type) {
            case FltOff: return x;
            case FltLadder: return ladder(x, g, res, drive, false);
            case FltJuno: return ladder(x, g, res, drive, true);
            case FltMs20LP: return korg35(x, g, res, drive);
            case FltMs20HP: return svf(FltSemHP, x, g, 0.15f + 0.85f * res, drive * 1.6f, 1.35f);
            case FltSidLP: return sid(FltSemLP, x, g, res, drive);
            case FltSidBP: return sid(FltSemBP, x, g, res, drive);
            case FltSidHP: return sid(FltSemHP, x, g, res, drive);
            default: return svf(type, x, g, res, drive, 1.0f);
        }
    }

    // Moog-style ladder solved with zero-delay feedback (Zavalishin), saturation on the loop input.
    // Juno: the IR3109's OTA ladder, which loses less low end as the resonance rises and saturates
    // in the feedback path instead, so it rings cleaner and rounder.
    inline float ladder(float x, float g, float res, float drive, bool juno) {
        float G = g / (1.0f + g);
        float b = 1.0f / (1.0f + g);
        float k = juno ? res * 3.95f : res * 4.1f;
        float S = (G * G * G * s1 + G * G * s2 + G * s3 + s4) * b;
        float G4 = G * G * G * G;
        float in = x * drive * (1.0f + (juno ? 0.25f : 0.45f) * k);  // passband loss compensation
        float y4est = (G4 * in + S) / (1.0f + k * G4);
        float u = juno ? fastTanh(0.8f * in) * 1.25f - k * fastTanh(y4est) : fastTanh(in - k * y4est);
        float v = (u - s1) * G, y1 = v + s1; s1 = undenorm(y1 + v);
        v = (y1 - s2) * G; float y2 = v + s2; s2 = undenorm(y2 + v);
        v = (y2 - s3) * G; float y3 = v + s3; s3 = undenorm(y3 + v);
        v = (y3 - s4) * G; float y4 = v + s4; s4 = undenorm(y4 + v);
        // the loop saturates, so the output doesn't grow with drive: compensate by its square root
        return y4 / std::sqrt(std::max(drive, 1.0f));
    }

    // The Korg 35 low-pass (MS-20): two one-poles with a high-passed positive feedback loop through a
    // saturator (Pirkle's TPT form). Self-oscillates near the top of the resonance range.
    inline float korg35(float x, float g, float res, float drive) {
        float G = g / (1.0f + g);
        float K = 0.01f + 1.97f * res;
        float lp2beta = (K - K * G) / (1.0f + g), hpbeta = -1.0f / (1.0f + g);
        float alpha0 = 1.0f / (1.0f - K * G + K * G * G);
        float in = x * drive;
        // LPF1
        float v = (in - k1) * G, y1 = v + k1;
        k1 = undenorm(y1 + v);
        float s35 = hpbeta * kh + lp2beta * k2;
        float u = fastTanh(alpha0 * (y1 + s35) * 1.1f) / 1.1f;
        // LPF2
        v = (u - k2) * G;
        float lp2 = v + k2;
        k2 = undenorm(lp2 + v);
        float y = K * lp2;
        // HPF in the feedback path
        v = (y - kh) * G;
        float lp = v + kh;
        kh = undenorm(lp + v);
        return y / K / std::sqrt(std::max(drive, 1.0f));
    }

    // TPT state-variable filter. qScale > 1 sharpens the resonance (the MS-20 high-pass).
    inline float svf(int type, float x, float g, float res, float drive, float qScale) {
        // res 0..1 -> Q 0.5..~22 (self-resonant at the top)
        float q = (0.5f + res * res * 21.5f) * qScale;
        float k = 1.0f / q;
        float a1 = 1.0f / (1.0f + g * (g + k));
        float a2 = g * a1, a3 = g * a2;
        float in = drive > 1.0f ? fastTanh(x * drive) / std::sqrt(drive) * 1.2f : x;
        float v3 = in - ic2;
        float v1 = a1 * ic1 + a2 * v3;
        float v2 = ic2 + a2 * ic1 + a3 * v3;
        // soft-limit the band state so high resonance growls instead of exploding
        ic1 = undenorm(2.0f * fastTanh(v1 * 0.5f) * 2.0f - ic1);
        ic2 = undenorm(2.0f * v2 - ic2);
        switch (type) {
            case FltSemLP: return v2;
            case FltSemBP: return v1 * (0.6f + k * 0.8f);
            case FltSemHP: return in - k * v1 - v2;
            case FltSemNotch: return in - k * v1;
        }
        return v2;
    }

    // The 6581 SID filter: 12 dB, with resonance that never gets sharp (Q about 0.7 to 3) and the chip's
    // asymmetric distortion when driven.
    inline float sid(int type, float x, float g, float res, float drive) {
        float q = 0.707f + res * res * 2.3f;
        float k = 1.0f / q;
        float a1 = 1.0f / (1.0f + g * (g + k));
        float a2 = g * a1, a3 = g * a2;
        float d = 1.0f + 0.6f * (drive - 1.0f);
        float in = fastTanh(x * d * 0.9f + 0.08f) - fastTanh(0.08f);
        in /= std::max(0.9f * d, 1.0f) * 0.9f;
        float v3 = in - ic2;
        float v1 = a1 * ic1 + a2 * v3;
        float v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = undenorm(2.0f * v1 - ic1);
        ic2 = undenorm(2.0f * v2 - ic2);
        switch (type) {
            case FltSemLP: return v2;
            case FltSemBP: return v1 * (0.7f + k * 0.6f);
            default: return in - k * v1 - v2;
        }
    }
};

// tan() for the cutoff, clamped below Nyquist.
inline float filterG(float cutoffHz, float sampleRate) {
    cutoffHz = clampf(cutoffHz, 8.0f, sampleRate * 0.46f);
    return std::tan(kPi * cutoffHz / sampleRate);
}

}  // namespace wr
