// Tempo-locked amplitude effect: the pump
// (sidechain-style ducking). It derives its position per sample from the block's beat position
// in double precision, so it stays sample-accurate across blocks, loops and tempo changes.
#pragma once

#include <algorithm>
#include <cmath>

#include "dsp/util.hpp"
#include "params.hpp"

namespace wr {

// Smoother step that lands exactly on the target (no denormal tail, exact gain once settled).
inline float gateGlide(Smoother& s) {
    if (s.value != s.target) {
        s.next();
        if (s.settled()) s.value = s.target;
    }
    return s.value;
}

// A broken transport position must not poison the state; the effect then holds still.
inline void gateSanitize(double& beatPos, double& beatsPerSample) {
    if (!(std::fabs(beatPos) < 1e12)) beatPos = 0;
    if (!(std::fabs(beatsPerSample) < 1.0)) beatsPerSample = 0;
}

struct Pump {
    static constexpr double kAttackSec = 0.002, kMinReleaseSec = 0.002;
    static constexpr float kSlewPerSec = 1500.0f;  // full-scale gain change in 0.67 ms at most

    float sr = 48000;
    double periodBeats = 1;
    Smoother depth, release;
    double secPerBeat = 0.5;
    float gain = 1, maxStep = 0.03f;
    bool fresh = true;

    void prepare(float sampleRate) {
        sr = sampleRate;
        depth.setTime(0.01f, sr);
        release.setTime(0.01f, sr);
        maxStep = kSlewPerSec / sr;
        reset();
    }
    void reset() {
        gain = 1;
        fresh = true;
    }

    void set(float periodBeatsIn, float depthIn, float releaseIn) {
        periodBeats = periodBeatsIn > 1e-3f ? double(periodBeatsIn) : 1.0;  // also rejects NaN
        depth.set(clampf(depthIn, 0.0f, 1.0f));
        release.set(clampf(releaseIn, 0.05f, 1.0f));
        if (fresh) {
            depth.reset(depth.target);
            release.reset(release.target);
        }
    }

    static float shape(double t, double period, float amount, float rel) {
        double a = std::min(kAttackSec, 0.25 * period);
        if (t < a) return 1.0f - amount * float(0.5 - 0.5 * std::cos(double(kPi) * t / a));
        double w = std::min(std::max(rel * (period - a), kMinReleaseSec), period - a);  // P - a >= 0.75 P > 0
        double r = (t - a) / w;
        if (r >= 1.0) return 1.0f;
        float u = float(1.0 - r);
        return 1.0f - amount * u * u;
    }

    void process(float* L, float* R, int n, double beatPos, double beatsPerSample) {
        gateSanitize(beatPos, beatsPerSample);
        if (beatsPerSample > 1e-12) secPerBeat = 1.0 / (beatsPerSample * sr);  // keep the last tempo if stopped
        double period = periodBeats * secPerBeat;
        for (int i = 0; i < n; ++i) {
            double p = (beatPos + i * beatsPerSample) / periodBeats;
            double t = (p - std::floor(p)) * period;
            float g = shape(t, period, gateGlide(depth), gateGlide(release));
            // The shape itself never moves faster than the slew limit; jumps (period or transport
            // changes) get a short ramp instead of a click.
            if (fresh) {
                gain = g;
                fresh = false;
            }
            gain += clampf(g - gain, -maxStep, maxStep);
            L[i] *= gain;
            R[i] *= gain;
        }
    }
};

}  // namespace wr
