// The chorus's Ensemble (Juno) mode: transparent at mix 0, stable under hot noise, symmetric left and
// right, and switching modes mid-stream doesn't click.
#include <cmath>
#include <cstdio>
#include <vector>

#include "fx/chorus.hpp"

int main() {
    const float sr = 48000;
    int bad = 0;
    auto check = [&](bool ok, const char* what, double value) {
        std::printf("%s  %-44s %.4g\n", ok ? "PASS" : "FAIL", what, value);
        bad += !ok;
    };
    wr::Rng rng(7);
    // 1. mix 0 passes the input through
    {
        wr::Chorus c;
        c.prepare(sr);
        double worst = 0;
        std::vector<float> L(256), R(256);
        for (int b = 0; b < 200; ++b) {
            c.set(0.6f, 0.8f, 0.0f, 1);
            for (int i = 0; i < 256; ++i) L[i] = R[i] = rng.bipolar() * 0.5f;
            std::vector<float> l0 = L, r0 = R;
            c.process(L.data(), R.data(), 256);
            for (int i = 0; i < 256; ++i) worst = std::max(worst, double(std::fabs(L[i] - l0[i]) + std::fabs(R[i] - r0[i])));
        }
        check(worst < 1e-6, "ensemble mix 0 is transparent (max diff)", worst);
    }
    // 2. 60 s of hot noise with random jumps: finite and bounded
    {
        wr::Chorus c;
        c.prepare(sr);
        double peak = 0;
        bool finite = true;
        std::vector<float> L(512), R(512);
        for (int b = 0; b < int(60 * sr / 512); ++b) {
            c.set(0.05f + rng.unipolar() * 5, rng.unipolar(), rng.unipolar(), rng.unipolar() < 0.5f ? 0 : 1);
            for (int i = 0; i < 512; ++i) L[i] = rng.bipolar() * 4, R[i] = rng.bipolar() * 4;
            c.process(L.data(), R.data(), 512);
            for (int i = 0; i < 512; ++i) {
                finite &= std::isfinite(L[i]) && std::isfinite(R[i]);
                peak = std::max(peak, double(std::max(std::fabs(L[i]), std::fabs(R[i]))));
            }
        }
        check(finite && peak < 16, "60 s hot noise, random jumps: bounded peak", peak);
    }
    // 3. symmetric: a mono sine comes out equally loud left and right over whole LFO cycles
    {
        wr::Chorus c;
        c.prepare(sr);
        double el = 0, er = 0;
        std::vector<float> L(480), R(480);
        int n = 0;
        for (int b = 0; b < 1000; ++b) {  // 10 s, five cycles at 0.5 Hz
            c.set(0.5f, 1.0f, 1.0f, 1);
            for (int i = 0; i < 480; ++i, ++n) L[i] = R[i] = 0.5f * std::sin(wr::kTwoPi * 1000.0f * n / sr);
            c.process(L.data(), R.data(), 480);
            if (b > 100)
                for (int i = 0; i < 480; ++i) el += L[i] * L[i], er += R[i] * R[i];
        }
        double balance = 10 * std::log10(el / er);
        check(std::fabs(balance) < 0.2, "ensemble L/R balance on a mono sine (dB)", balance);
        // the two sides are different signals (opposite sweeps), not a copy
    }
    // 4. switching mode mid-stream on a sine doesn't click
    {
        wr::Chorus c;
        c.prepare(sr);
        std::vector<float> L(256), R(256);
        int n = 0;
        double worstJump = 0, cleanJump = 2 * wr::kPi * 440.0 / sr * 0.5 * 2.5;  // allowance over a clean sine
        float prevL = 0;
        for (int b = 0; b < 400; ++b) {
            c.set(0.8f, 0.7f, 0.5f, (b / 40) % 2);
            for (int i = 0; i < 256; ++i, ++n) L[i] = R[i] = 0.5f * std::sin(wr::kTwoPi * 440.0f * n / sr);
            c.process(L.data(), R.data(), 256);
            for (int i = 0; i < 256; ++i) {
                if (b > 2) worstJump = std::max(worstJump, double(std::fabs(L[i] - prevL)));
                prevL = L[i];
            }
        }
        check(worstJump < cleanJump, "mode switches every ~0.2 s: max step vs limit", worstJump / cleanJump);
    }
    return bad ? 1 : 0;
}
