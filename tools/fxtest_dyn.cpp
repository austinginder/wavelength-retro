// Test and render harness for the tone/dynamics effects: distortion, EQ, limiter, trance gate, pump.
// Build: clang++ -std=c++20 -O2 -Wall -Wextra -Isrc tools/fxtest_dyn.cpp -o $OUT/fxtest_dyn
// Run:   $OUT/fxtest_dyn [out-dir] [--calibrate]
// Prints PASS/FAIL lines with measurements and writes example renders (16-bit WAV) to out-dir.
// --calibrate prints a fresh kDistCompDb table measured against the current one.
#include <cctype>
#include <chrono>
#include <complex>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "fx/distortion.hpp"
#include "fx/eq.hpp"
#include "fx/gate.hpp"
#include "fx/limiter.hpp"

using namespace wr;

namespace {

constexpr float kSr = 48000.0f;
constexpr int kBlock = 512;
const char* const kTypeNames[5] = {"Soft", "Hard", "Tube", "Fold", "Crush"};
// The tempo divisions (params.cpp isn't linked here), slowest first.
const float kDivs[] = {32, 16, 8, 4, 3, 2, 4.0f / 3, 1.5f, 1, 2.0f / 3, 0.75f, 0.5f, 1.0f / 3,
                       0.375f, 0.25f, 1.0f / 6, 0.125f, 1.0f / 12, 0.0625f};
constexpr int kNumDivs = int(sizeof kDivs / sizeof kDivs[0]);
int failures = 0;

void report(bool ok, const char* name, const char* fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    std::printf("%s  %-34s %s\n", ok ? "PASS" : "FAIL", name, buf);
    if (!ok) ++failures;
}

void info(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    std::printf("      ");
    std::vprintf(fmt, ap);
    std::printf("\n");
    va_end(ap);
}

double db(double g) { return 20.0 * std::log10(std::max(g, 1e-30)); }

double rms(const float* x, int n) {
    double s = 0;
    for (int i = 0; i < n; ++i) s += double(x[i]) * x[i];
    return std::sqrt(s / std::max(n, 1));
}

// Signals ----------------------------------------------------------------------------------------

using Buf = std::vector<float>;

Buf sine(double hz, double amp, int n) {
    Buf v(n);
    for (int i = 0; i < n; ++i) v[i] = float(amp * std::sin(2.0 * M_PI * hz * i / kSr));
    return v;
}

// PolyBLEP saw (keeps the test signal's own aliasing out of the measurements).
struct Saw {
    double ph = 0;
    float next(double hz) {
        double dt = hz / kSr;
        double y = 2.0 * ph - 1.0;
        if (ph < dt) {
            double t = ph / dt;
            y -= t + t - t * t - 1.0;
        } else if (ph > 1.0 - dt) {
            double t = (ph - 1.0) / dt;
            y -= t * t + t + t + 1.0;
        }
        ph += dt;
        if (ph >= 1.0) ph -= 1.0;
        return float(y);
    }
};

Buf saw(double hz, double amp, int n) {
    Buf v(n);
    Saw s;
    for (int i = 0; i < n; ++i) v[i] = float(amp * s.next(hz));
    return v;
}

Buf noise(double amp, int n, uint32_t seed) {
    Buf v(n);
    Rng r(seed);
    for (int i = 0; i < n; ++i) v[i] = float(amp * r.bipolar());
    return v;
}

// Runs a stereo buffer pair through fn(L, R, n, offset) in blocks of kBlock.
void blocks(Buf& L, Buf& R, const std::function<void(float*, float*, int, int)>& fn, int block = kBlock) {
    int n = int(L.size());
    for (int i = 0; i < n; i += block) fn(L.data() + i, R.data() + i, std::min(block, n - i), i);
}

// Spectrum ---------------------------------------------------------------------------------------

void fft(std::vector<std::complex<double>>& a) {
    size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        std::complex<double> wl = std::polar(1.0, -2.0 * M_PI / double(len));
        for (size_t i = 0; i < n; i += len) {
            std::complex<double> w = 1;
            for (size_t k = 0; k < len / 2; ++k, w *= wl) {
                auto u = a[i + k], v = a[i + k + len / 2] * w;
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
            }
        }
    }
}

// Strongest component that is not a harmonic of f0 (nor DC), in dB relative to the fundamental.
struct Alias {
    double db, hz;
};
Alias strongestAlias(const float* x, double f0, double maxHz = 24000) {
    constexpr int N = 1 << 16;
    std::vector<std::complex<double>> a(N);
    for (int i = 0; i < N; ++i) {
        double t = 2.0 * M_PI * i / N;  // 4-term Blackman-Harris: -92 dB sidelobes
        double w = 0.35875 - 0.48829 * std::cos(t) + 0.14128 * std::cos(2 * t) - 0.01168 * std::cos(3 * t);
        a[i] = x[i] * w;
    }
    fft(a);
    double binHz = kSr / N, fund = 0;
    for (int k = int(f0 / binHz) - 6; k <= int(f0 / binHz) + 6; ++k) fund = std::max(fund, std::abs(a[k]));
    Alias worst{-400, 0};
    for (int k = 1; k < N / 2; ++k) {
        double f = k * binHz;
        if (f < 20 || f > maxHz) continue;
        double d = std::fmod(f, f0);
        if (std::min(d, f0 - d) < 25) continue;  // harmonic (window main lobe is +-3 Hz)
        double m = db(std::abs(a[k]) / fund);
        if (m > worst.db) worst = {m, f};
    }
    return worst;
}

// WAV --------------------------------------------------------------------------------------------

void writeWav(const std::string& path, const Buf& L, const Buf& R) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) {
        std::printf("      cannot write %s\n", path.c_str());
        return;
    }
    auto u32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); };
    auto u16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
    uint32_t frames = uint32_t(L.size()), bytes = frames * 4;
    std::fwrite("RIFF", 1, 4, f);
    u32(36 + bytes);
    std::fwrite("WAVEfmt ", 1, 8, f);
    u32(16);
    u16(1);
    u16(2);
    u32(uint32_t(kSr));
    u32(uint32_t(kSr) * 4);
    u16(4);
    u16(16);
    std::fwrite("data", 1, 4, f);
    u32(bytes);
    Rng dither(7);
    for (uint32_t i = 0; i < frames; ++i)
        for (float v : {L[i], R[i]}) {
            float s = clampf(v * 32767.0f + 0.5f * (dither.bipolar() + dither.bipolar()), -32768.0f, 32767.0f);
            u16(uint16_t(int16_t(std::lrint(s))));
        }
    std::fclose(f);
}

// Distortion -------------------------------------------------------------------------------------

Buf runDist(int type, float drive, float tone, float mix, const Buf& in) {
    Distortion d;
    d.prepare(kSr);
    d.set(type, drive, tone, mix);
    Buf L = in, R = in;
    blocks(L, R, [&](float* l, float* r, int n, int) {
        d.set(type, drive, tone, mix);
        d.process(l, r, n);
    });
    return L;
}

// The dry path's allpass A0(z) A1(z), in double, written independently of the header's structs.
Buf allpassReference(const Buf& in) {
    Buf out(in.size());
    double x1[kHalfbandCoefs] = {}, y1[kHalfbandCoefs] = {};
    for (size_t i = 0; i < in.size(); ++i) {
        double x = in[i];
        for (int k = 0; k < kHalfbandCoefs; ++k) {
            double y = kHalfband[k] * (x - y1[k]) + x1[k];
            x1[k] = x;
            y1[k] = y;
            x = y;
        }
        out[i] = float(x);
    }
    return out;
}

// Level of one frequency in x (Hann-windowed single-bin DFT), linear amplitude.
double toneLevel(const float* x, int n, double hz, double rate) {
    std::complex<double> acc = 0;
    double wsum = 0;
    for (int i = 0; i < n; ++i) {
        double w = 0.5 - 0.5 * std::cos(2.0 * M_PI * i / n);
        acc += x[i] * w * std::polar(1.0, -2.0 * M_PI * hz * i / rate);
        wsum += w;
    }
    return 2.0 * std::abs(acc) / wsum;
}

// The half-bands on their own, at 2x 48 kHz: decimator rejection above 28 kHz, interpolator image
// rejection (the image of f sits at 48 kHz - f) and interpolator passband gain.
void testHalfband() {
    const double hi = 2.0 * kSr;
    const int n = 1 << 15, warm = 4096;
    double worstStop = -400;
    for (double hz : {28000.0, 30000.0, 34000.0, 40000.0, 47000.0}) {
        Downsampler2x d;
        Buf y(n);
        for (int i = 0; i < n + warm; ++i) {
            float a = float(std::sin(2.0 * M_PI * hz * (2 * i) / hi));
            float b = float(std::sin(2.0 * M_PI * hz * (2 * i + 1) / hi));
            float v = d.process(a, b);
            if (i >= warm) y[i - warm] = v;
        }
        worstStop = std::max(worstStop, db(rms(y.data(), n) * std::sqrt(2.0)));
    }
    double worstImage = -400, worstPass = 0;
    for (double hz : {1000.0, 10000.0, 15000.0, 20000.0}) {
        Upsampler2x u;
        Buf y(2 * n);
        for (int i = 0; i < n + warm; ++i) {
            float a, b;
            u.process(float(std::sin(2.0 * M_PI * hz * i / kSr)), a, b);
            if (i < warm) continue;
            y[2 * (i - warm)] = a;
            y[2 * (i - warm) + 1] = b;
        }
        double tone = toneLevel(y.data(), 2 * n, hz, hi), image = toneLevel(y.data(), 2 * n, kSr - hz, hi);
        worstImage = std::max(worstImage, db(image / tone));
        worstPass = std::max(worstPass, std::fabs(db(tone)));
    }
    report(worstStop < -70 && worstImage < -70 && worstPass < 0.01, "half-band filters (2x 48 kHz)",
           "decimator >= 28 kHz: %.1f dB, interpolator images of 1..20 kHz: %.1f dB, passband %.4f dB", worstStop,
           worstImage, worstPass);
}

void testDistMixZero() {
    int n = int(kSr);
    Buf in = noise(0.5, n, 11);
    Buf ref = allpassReference(in);
    double worstErr = 0, worstRaw = 0;
    for (int t = 0; t < 5; ++t) {
        Buf out = runDist(t, 1.0f, 0.2f, 0.0f, in);
        for (int i = 0; i < n; ++i) {
            worstErr = std::max(worstErr, double(std::fabs(out[i] - ref[i])));
            worstRaw = std::max(worstRaw, double(std::fabs(out[i] - in[i])));
        }
    }
    double worstDb = 0;
    for (double hz : {50.0, 1000.0, 10000.0, 20000.0}) {
        Buf s = sine(hz, 0.5, n);
        Buf out = runDist(DistSoft, 1.0f, 0.5f, 0.0f, s);
        worstDb = std::max(worstDb, std::fabs(db(rms(out.data() + n / 2, n / 2) / rms(s.data() + n / 2, n / 2))));
    }
    report(worstErr < 1e-5 && worstDb < 0.01, "dist mix 0 transparent",
           "max |out - allpass(in)| = %.2e, |gain| at 50 Hz..20 kHz <= %.4f dB (all types, drive 1)", worstErr,
           worstDb);
    info("dry is phase-aligned to the oversampled wet path (allpass, ~2.7 samples LF group delay);");
    info("vs the raw input sample by sample: max |out - in| = %.3f on 0.5-peak noise", worstRaw);
}

void testDistAliasing() {
    int n = 8192 + (1 << 16);
    Buf in = sine(5000.0, 0.5, n);  // -6 dBFS
    for (int t : {DistSoft, DistFold, DistHard, DistTube}) {
        Buf os = runDist(t, 1.0f, 0.5f, 1.0f, in);
        DistParams p = distParams(t, 1.0f);
        Buf naive(n);
        for (int i = 0; i < n; ++i) naive[i] = distShape(t, in[i] * p.pre, p.bias, p.tanhBias) * p.comp;
        Alias a = strongestAlias(os.data() + 8192, 5000), b = strongestAlias(naive.data() + 8192, 5000);
        Alias a16 = strongestAlias(os.data() + 8192, 5000, 16000);
        Alias b16 = strongestAlias(naive.data() + 8192, 5000, 16000);
        char name[64], line[256];
        std::snprintf(name, sizeof name, "dist aliasing %s drive 1", kTypeNames[t]);
        std::snprintf(line, sizeof line,
                      "2x %.1f dB @ %.0f Hz vs 1x %+.1f dB @ %.0f Hz; below 16 kHz: 2x %.1f vs 1x %+.1f dB", a.db,
                      a.hz, b.db, b.hz, a16.db, b16.db);
        if (t == DistSoft || t == DistFold)  // the two the spec asks for; the others for reference
            report(a.db < b.db - 6.0 && a16.db < b16.db - 6.0, name, "%s", line);
        else
            info("(%s) %s", kTypeNames[t], line);
    }
    info("5 kHz sine at -6 dBFS; strongest non-harmonic component re the fundamental, 20 Hz..24 kHz");
}

// Output level relative to the input at drive k / steps, k = 0..steps, for one input level.
std::vector<double> distLevels(int type, double peak, int steps = 16) {
    int n = int(kSr * 1.5);
    Buf in = saw(110.0, peak, n);
    double dry = rms(in.data() + n / 2, n / 2);
    std::vector<double> out;
    for (int k = 0; k <= steps; ++k) {
        Buf y = runDist(type, float(k) / steps, 0.5f, 1.0f, in);
        out.push_back(db(rms(y.data() + n / 2, n / 2) / dry));
    }
    return out;
}

void testDistLoudness() {
    for (int t = 0; t < 5; ++t) {
        auto lv = distLevels(t, 0.25);  // -12 dBFS peak
        double lo = *std::min_element(lv.begin(), lv.end()), hi = *std::max_element(lv.begin(), lv.end());
        char name[64], line[256];
        std::snprintf(name, sizeof name, "dist loudness %s", kTypeNames[t]);
        std::snprintf(line, sizeof line, "-12 dBFS saw, drive 0..1 in 1/16: range %.2f dB (%+.2f .. %+.2f dB re dry)",
                      hi - lo, lo, hi);
        report(hi - lo <= 3.0, name, "%s", line);
    }
    for (double peak : {1.0, 0.0625}) {
        std::string s;
        for (int t = 0; t < 5; ++t) {
            auto lv = distLevels(t, peak);
            char b[64];
            std::snprintf(b, sizeof b, "%s %+.1f/%+.1f  ", kTypeNames[t], *std::min_element(lv.begin(), lv.end()),
                          *std::max_element(lv.begin(), lv.end()));
            s += b;
        }
        info("%s dBFS saw, min/max dB re dry over drive: %s", peak == 1.0 ? "  0" : "-24", s.c_str());
    }
}

double median(std::vector<double> v) {
    std::sort(v.begin(), v.end());
    return v.empty() ? 0 : v[v.size() / 2];
}

// Click detector: the largest second difference. A step of size D scores D; a sine of amplitude A
// at f only A (2 pi f / fs)^2.
double maxD2(const Buf& y, int from, int to) {
    double m = 0;
    for (int i = std::max(from, 2); i < to; ++i) m = std::max(m, std::fabs(double(y[i]) - 2.0 * y[i - 1] + y[i - 2]));
    return m;
}

// Runs `in` with settings A, then B from sample `at` on (block-aligned). Returns the click score in the
// 60 ms after the jump relative to the steady states on both sides (1 = nothing sharper than either
// steady state), and the same score for a hard splice of two instances that never change (what an
// unsmoothed jump would sound like).
using Runner = std::function<void(float*, float*, int, int)>;  // what blocks() runs
std::pair<double, double> jumpScore(const Buf& in, const std::function<Runner(int)>& make) {
    int n = int(in.size()), at = 28 * kBlock, win = int(0.06 * kSr), settle = int(0.15 * kSr);
    auto run = [&](int mode) {  // 0: A only, 1: B only, 2: A then B
        Buf L = in, R = in;
        Runner fx = make(mode);
        blocks(L, R, fx);
        return L;
    };
    Buf y = run(2), a = run(0), b = run(1), hard = a;
    std::copy(b.begin() + at, b.end(), hard.begin() + at);
    double steady = std::max(maxD2(y, at - 2 * settle, at), maxD2(y, at + settle, n));
    return {maxD2(y, at, at + win) / steady, maxD2(hard, at, at + win) / steady};
}

void testJumps() {
    int n = int(kSr * 0.6);
    Buf in = sine(150.0, 0.25, n);
    struct Case {
        const char* what;
        int ta, tb;
        float da, db, ca, cb, ma, mb;
    };
    std::vector<Case> cases;
    for (int a = 0; a < 5; ++a)
        for (int b = 0; b < 5; ++b)
            if (a != b) cases.push_back({"type", a, b, 0.5f, 0.5f, 0.5f, 0.5f, 1, 1});
    cases.push_back({"drive 0->1 Soft", 0, 0, 0, 1, 0.5f, 0.5f, 1, 1});
    cases.push_back({"drive 1->0 Fold", 3, 3, 1, 0, 0.5f, 0.5f, 1, 1});
    cases.push_back({"drive 0->1 Crush", 4, 4, 0, 1, 0.5f, 0.5f, 1, 1});
    cases.push_back({"tone 0->1", 0, 0, 0.5f, 0.5f, 0, 1, 1, 1});
    cases.push_back({"tone 1->0", 1, 1, 0.5f, 0.5f, 1, 0, 1, 1});
    cases.push_back({"mix 0->1", 0, 0, 1, 1, 0.5f, 0.5f, 0, 1});
    cases.push_back({"mix 1->0", 3, 3, 1, 1, 0.5f, 0.5f, 1, 0});
    double worst = 0;
    std::vector<double> hard;
    std::string worstWhat;
    for (const Case& c : cases) {
        auto [score, hardScore] = jumpScore(in, [&](int mode) -> Runner {
            auto d = std::make_shared<Distortion>();
            d->prepare(kSr);
            return [d, c, mode](float* l, float* r, int m, int off) {
                bool b = mode == 1 || (mode == 2 && off >= 28 * kBlock);
                d->set(b ? c.tb : c.ta, b ? c.db : c.da, b ? c.cb : c.ca, b ? c.mb : c.ma);
                d->process(l, r, m);
            };
        });
        std::string what = c.what;
        if (what == "type") what = std::string(kTypeNames[c.ta]) + "->" + kTypeNames[c.tb];
        if (getenv("FXTEST_VERBOSE")) info("%-18s %.2f (hard %.2f)", what.c_str(), score, hardScore);
        if (score > worst) {
            worst = score;
            worstWhat = what;
        }
        hard.push_back(hardScore);
    }
    report(worst < 1.5, "dist jumps click-free", "worst click score %.2f (%s) over %zu jumps; unsmoothed: median %.1f",
           worst, worstWhat.c_str(), cases.size(), median(hard));

    Buf in2 = sine(150.0, 0.25, n), hi = sine(2000.0, 0.06, n);
    for (int i = 0; i < n; ++i) in2[i] += hi[i];
    struct EqCase {
        const char* what;
        float a[4], b[4];
    };
    const EqCase eqCases[] = {
        {"low cut off->1k", {10, 0, 0, 22000}, {1000, 0, 0, 22000}},
        {"low cut 1k->off", {1000, 0, 0, 22000}, {10, 0, 0, 22000}},
        {"high cut off->1k", {10, 0, 0, 22000}, {10, 0, 0, 1000}},
        {"high cut 1k->off", {10, 0, 0, 1000}, {10, 0, 0, 22000}},
        {"low shelf -12->+12", {10, -12, 0, 22000}, {10, 12, 0, 22000}},
        {"high shelf +12->-12", {10, 0, 12, 22000}, {10, 0, -12, 22000}},
    };
    worst = 0;
    hard.clear();
    for (const EqCase& c : eqCases) {
        auto [score, hardScore] = jumpScore(in2, [&](int mode) -> Runner {
            auto e = std::make_shared<Eq>();
            e->prepare(kSr);
            return [e, c, mode](float* l, float* r, int m, int off) {
                const float* p = mode == 1 || (mode == 2 && off >= 28 * kBlock) ? c.b : c.a;
                e->set(p[0], p[1], p[2], p[3]);
                e->process(l, r, m);
            };
        });
        if (getenv("FXTEST_VERBOSE")) info("%-18s %.2f (hard %.2f)", c.what, score, hardScore);
        if (score > worst) {
            worst = score;
            worstWhat = c.what;
        }
        hard.push_back(hardScore);
    }
    report(worst < 1.5, "eq jumps click-free", "worst click score %.2f (%s) over 6 jumps; unsmoothed: median %.1f",
           worst, worstWhat.c_str(), median(hard));
}

void calibrate() {
    std::printf("constexpr float kDistCompDb[5][9] = {\n");
    for (int t = 0; t < 5; ++t) {
        auto lv = distLevels(t, 0.25, 8);
        std::printf("    {");
        for (int k = 0; k <= 8; ++k) std::printf("%s%.2ff", k ? ", " : "", kDistCompDb[t][k] - lv[k]);
        std::printf("},  // %s\n", kTypeNames[t]);
    }
    std::printf("};\n");
    for (double peak : {1.0, 0.5, 0.25, 0.125, 0.0625}) {
        std::printf("uncompensated dB re dry at %+.0f dBFS:\n", db(peak));
        for (int t = 0; t < 5; ++t) {
            auto lv = distLevels(t, peak, 8);
            std::printf("  %-5s", kTypeNames[t]);
            for (int k = 0; k <= 8; ++k) std::printf(" %7.2f", lv[k] - kDistCompDb[t][k]);
            std::printf("\n");
        }
    }
}

// EQ ---------------------------------------------------------------------------------------------

double eqGainDb(float lc, float lo, float hi, float hc, double hz) {
    int n = int(kSr * 0.6);
    Buf in = sine(hz, 0.25, n), L = in, R = in;
    Eq eq;
    eq.prepare(kSr);
    eq.set(lc, lo, hi, hc);
    blocks(L, R, [&](float* l, float* r, int m, int) {
        eq.set(lc, lo, hi, hc);
        eq.process(l, r, m);
    });
    int tail = int(kSr * 0.25);  // whole cycles don't matter at this length
    return db(rms(L.data() + n - tail, tail) / rms(in.data() + n - tail, tail));
}

// -3 dB point of a cut stage, by bisection in log frequency (low cut: response rises with f).
double minus3(bool lowCut, float fc) {
    double lo = fc / 4.0, hi = std::min(fc * 4.0, 23500.0);
    for (int it = 0; it < 30; ++it) {
        double mid = std::sqrt(lo * hi);
        double g = lowCut ? eqGainDb(fc, 0, 0, 22000, mid) : eqGainDb(10, 0, 0, fc, mid);
        bool above = g > -3.0103;
        if (lowCut == above)
            hi = mid;
        else
            lo = mid;
    }
    return std::sqrt(lo * hi);
}

void testEq() {
    // Neutral, including after gliding back from non-neutral settings.
    int n = int(kSr * 2);
    Buf in = noise(0.8, n, 5), L = in, R = noise(0.8, n, 6), Rin = R;
    Eq eq;
    eq.prepare(kSr);
    double errFresh = 0, errReturn = 0;
    blocks(L, R, [&](float* l, float* r, int m, int off) {
        bool moved = off >= n / 4 && off < n / 2;
        if (moved)
            eq.set(300, 6, -6, 5000);
        else
            eq.set(10, 0, 0, 22000);
        eq.process(l, r, m);
        for (int i = 0; i < m; ++i) {
            double e = std::max(std::fabs(l[i] - in[off + i]), std::fabs(r[i] - Rin[off + i]));
            if (off < n / 4) errFresh = std::max(errFresh, e);
            if (off >= 3 * n / 4) errReturn = std::max(errReturn, e);
        }
    });
    report(errFresh == 0 && errReturn == 0, "eq neutral transparent",
           "max |out - in| = %g (fresh), %g (0.5 s after returning from 300 Hz/+6/-6/5 kHz)", errFresh, errReturn);

    double worstPct = 0;
    std::string s;
    for (float fc : {30.0f, 100.0f, 300.0f, 1000.0f}) {
        double f = minus3(true, fc), pct = 100.0 * (f / fc - 1.0);
        worstPct = std::max(worstPct, std::fabs(pct));
        char b[64];
        std::snprintf(b, sizeof b, "%g->%.1f  ", fc, f);
        s += b;
    }
    double slope = eqGainDb(1000, 0, 0, 22000, 250) - eqGainDb(1000, 0, 0, 22000, 125);
    report(worstPct <= 5.0, "eq low cut -3 dB points", "%s(worst %.2f%%), 125->250 Hz below 1k: %.1f dB/oct",
           s.c_str(), worstPct, slope);

    worstPct = 0;
    s.clear();
    for (float fc : {1000.0f, 5000.0f, 12000.0f, 20000.0f}) {
        double f = minus3(false, fc), pct = 100.0 * (f / fc - 1.0);
        worstPct = std::max(worstPct, std::fabs(pct));
        char b[64];
        std::snprintf(b, sizeof b, "%g->%.0f  ", fc, f);
        s += b;
    }
    slope = eqGainDb(10, 0, 0, 1000, 4000) - eqGainDb(10, 0, 0, 1000, 8000);
    report(worstPct <= 5.0, "eq high cut -3 dB points", "%s(worst %.2f%%), 4->8 kHz above 1k: %.1f dB/oct",
           s.c_str(), worstPct, slope);

    for (float g : {12.0f, -12.0f}) {
        double a = eqGainDb(10, g, 0, 22000, 20), b = eqGainDb(10, g, 0, 22000, 220),
               c = eqGainDb(10, g, 0, 22000, 2200);
        bool ok = std::fabs(a - g) < 0.5 && std::fabs(b - g / 2) < 0.5 && std::fabs(c) < 0.5;
        report(ok, g > 0 ? "eq low shelf +12 dB" : "eq low shelf -12 dB",
               "20 Hz %+.2f, 220 Hz %+.2f, 2.2 kHz %+.2f dB", a, b, c);
    }
    for (float g : {12.0f, -12.0f}) {
        double a = eqGainDb(10, 0, g, 22000, 400), b = eqGainDb(10, 0, g, 22000, 4000),
               c = eqGainDb(10, 0, g, 22000, 20000);
        bool ok = std::fabs(a) < 0.5 && std::fabs(b - g / 2) < 0.5 && std::fabs(c - g) < 1.0;
        report(ok, g > 0 ? "eq high shelf +12 dB" : "eq high shelf -12 dB",
               "400 Hz %+.2f, 4 kHz %+.2f, 20 kHz %+.2f dB", a, b, c);
    }
}

// Limiter ----------------------------------------------------------------------------------------

void testLimiter() {
    int n = int(kSr * 10);
    Limiter lim;
    lim.prepare(kSr);
    Buf L = noise(3.98, n, 21), R = noise(3.98, n, 22);  // +12 dBFS peak
    double peak = 0, gr = 0;
    blocks(L, R, [&](float* l, float* r, int m, int) {
        lim.process(l, r, m);
        gr = std::max(gr, double(lim.gainReductionDb()));
        for (int i = 0; i < m; ++i) peak = std::max(peak, double(std::max(std::fabs(l[i]), std::fabs(r[i]))));
    });
    report(peak <= 0.999, "limiter ceiling on +12 dB noise", "peak %.5f (%.3f dBFS), max reduction %.1f dB", peak,
           db(peak), gr);

    // -6 dBFS material, straight after the hot noise has released.
    Buf a = sine(220.0, 0.25, n), b = noise(0.25, n, 23), Lq(n), Rq(n);
    for (int i = 0; i < n; ++i) Lq[i] = Rq[i] = a[i] + b[i];
    Buf Lin = Lq;
    double err = 0, grq = 0;
    int settle = int(kSr * 1.0);
    blocks(Lq, Rq, [&](float* l, float* r, int m, int off) {
        lim.process(l, r, m);
        if (off < settle) return;
        grq = std::max(grq, double(lim.gainReductionDb()));
        for (int i = 0; i < m; ++i) err = std::max(err, double(std::fabs(l[i] - Lin[off + i])));
    });
    report(err <= 1e-6 && grq == 0, "limiter transparent at -6 dBFS",
           "max |out - in| = %g, reduction %.3f dB (1 s after +12 dB noise)", err, grq);
}

// Trance gate ------------------------------------------------------------------------------------

const bool kClassic[kGateSteps] = {1, 0, 1, 1, 0, 1, 1, 0, 1, 0, 1, 1, 0, 1, 0, 1};

// Gain curve of the gate on a constant input, with irregular block sizes and a non-zero start.
Buf gateCurve(const bool* steps, float length, float atk, float rel, int n, double startBeat, double bpm) {
    TranceGate g;
    g.prepare(kSr);
    Buf L(n, 1.0f), R(n, 1.0f);
    double bps = bpm / 60.0 / kSr;
    const int sizes[] = {512, 100, 333, 1, 512, 64, 257};
    int k = 0;
    for (int i = 0; i < n;) {
        int m = std::min(sizes[k++ % 7], n - i);
        g.set(steps, 16, 0.25f, length, atk, rel, 1.0f);
        g.process(L.data() + i, R.data() + i, m, startBeat + i * bps, bps);
        i += m;
    }
    return L;
}

void testGate() {
    double bpm = 140, start = 1.37;  // start mid-step: beat 1.37 = step 5 (+0.48)
    int n = int(kSr * 4);
    Buf g = gateCurve(kClassic, 0.5f, 0.0f, 0.0f, n, start, bpm);
    double stepSamples = 0.25 * 60.0 / bpm * kSr;  // 5142.857
    double startStep = start / 0.25;
    // Expected: on-steps open at their start and close half a step later.
    std::vector<int> expRise, expFall, gotRise, gotFall;
    for (int k = int(std::ceil(startStep)); (k - startStep) * stepSamples < n - 10; ++k) {
        if (!kClassic[k % 16]) continue;
        expRise.push_back(int(std::ceil((k - startStep) * stepSamples)));
        expFall.push_back(int(std::ceil((k + 0.5 - startStep) * stepSamples)));
    }
    for (int i = 1; i < n; ++i) {
        if (g[i - 1] <= 1e-6f && g[i] > 1e-6f) gotRise.push_back(i);
        if (g[i - 1] >= 1 - 1e-6f && g[i] < 1 - 1e-6f) gotFall.push_back(i);
    }
    // the first on-step is already half over at the start (beat 1.37 = step 5 + 0.48 < length 0.5)
    if (!gotFall.empty() && gotFall.front() < expFall.front() - int(stepSamples / 2)) gotFall.erase(gotFall.begin());
    int worst = 0;
    bool countOk = gotRise.size() == expRise.size() && gotFall.size() == expFall.size();
    for (size_t i = 0; countOk && i < expRise.size(); ++i)
        worst = std::max({worst, std::abs(gotRise[i] - expRise[i]), std::abs(gotFall[i] - expFall[i])});
    report(countOk && worst <= 1, "gate edges 1/16 @ 140 BPM, len 0.5",
           "%zu opens + %zu closes, max |measured - expected| = %d samples", gotRise.size(), gotFall.size(), worst);
    std::string s;
    for (size_t i = 0; i < std::min<size_t>(4, expRise.size()); ++i)
        s += "open " + std::to_string(gotRise[i]) + "/" + std::to_string(expRise[i]) + ", close " +
             std::to_string(gotFall[i]) + "/" + std::to_string(expFall[i]) + "; ";
    info("measured/expected: %s...", s.c_str());

    // Legato: steps 1 and 2 on (with the default 2 ms / 15 ms edges), length 1.
    bool two[kGateSteps] = {1, 1};
    Buf h = gateCurve(two, 1.0f, 0.002f, 0.015f, int(stepSamples * 3), 0.0, bpm);
    int b = int(std::ceil(stepSamples));
    float minAround = 1;
    for (int i = b - 200; i < b + 200; ++i) minAround = std::min(minAround, h[i]);
    float endOfPair = h[int(2 * stepSamples) - 1], after = h[int(2.5 * stepSamples)];
    float expected = std::exp(-0.5f * float(stepSamples) / (0.015f * kSr));  // one release time constant
    report(minAround >= 0.9999f && endOfPair >= 0.9999f && std::fabs(after - expected) < 1e-3f,
           "gate legato across on-steps",
           "min gain around the step 1|2 boundary %.6f, end of step 2 %.6f, mid step 3 %.4f (expect %.4f)",
           minAround, endOfPair, after, expected);
}

// Pump -------------------------------------------------------------------------------------------

// The documented curve, re-derived here (not shared with the header).
double pumpExpected(double t, double period, double depth, double release) {
    double a = std::min(0.002, period / 4);
    if (t < a) return 1 - depth * (1 - std::cos(M_PI * t / a)) / 2;
    double w = std::min(std::max(release * (period - a), 0.002), period - a);
    double r = (t - a) / w;
    return r >= 1 ? 1.0 : 1 - depth * (1 - r) * (1 - r);
}

void testPump() {
    double bpm = 140, bps = bpm / 60.0 / kSr, period = 60.0 / bpm;  // 1/4 note
    int n = int(kSr * 3);
    Pump p;
    p.prepare(kSr);
    Buf L(n, 1.0f), R(n, 1.0f);
    blocks(L, R, [&](float* l, float* r, int m, int off) {
        p.set(1.0f, 0.7f, 0.55f);
        p.process(l, r, m, off * bps, bps);
    });
    double worst = 0, worstLR = 0;
    std::string s;
    for (double ph : {0.0, 0.001, 0.0023, 0.004, 0.0047, 0.02, 0.1, 0.25, 0.4, 0.5, 0.56, 0.75, 0.99}) {
        int i = int(std::ceil((2.0 + ph) * period * kSr));  // third period
        double pos = i * bps, t = (pos - std::floor(pos)) * period;
        double e = pumpExpected(t, period, 0.7, 0.55);
        worst = std::max(worst, std::fabs(L[i] - e));
        if (ph == 0.0023 || ph == 0.1 || ph == 0.25 || ph == 0.5 || ph == 0.75) {
            char b[64];
            std::snprintf(b, sizeof b, "%.4f: %.4f/%.4f  ", ph, L[i], e);
            s += b;
        }
    }
    for (int i = 0; i < n; ++i) worstLR = std::max(worstLR, double(std::fabs(L[i] - R[i])));
    report(worst < 1e-4 && worstLR == 0, "pump curve vs formula (1/4, 0.7)",
           "max |gain - formula| = %.2e over 13 phases, L == R", worst);
    info("phase: measured/expected  %s", s.c_str());
    float lo = *std::min_element(L.begin() + int(period * kSr), L.end());
    info("deepest gain %.4f (1 - depth = 0.3000)", lo);
}

// Stress -----------------------------------------------------------------------------------------

struct Stress {
    double maxAbs = 0;
    bool finite = true;
    void scan(const float* l, const float* r, int n) {
        for (int i = 0; i < n; ++i) {
            if (!std::isfinite(l[i]) || !std::isfinite(r[i])) finite = false;
            maxAbs = std::max(maxAbs, double(std::max(std::fabs(l[i]), std::fabs(r[i]))));
        }
    }
};

float pick(Rng& r, float lo, float hi) {
    float u = r.unipolar();
    if (u < 0.1f) return lo;  // extremes are where things break
    if (u > 0.9f) return hi;
    return lo + (hi - lo) * r.unipolar();
}

// 60 s of noise at random levels, random block sizes, random parameter jumps every block.
template <typename Fx>
Stress stress(uint32_t seed, Fx&& fx) {
    Rng r(seed);
    Stress st;
    float L[kBlock], R[kBlock];
    int total = int(kSr * 60);
    double beat = 0, bpm = 140;
    for (int done = 0; done < total;) {
        int n = 1 + int(r.unipolar() * kBlock);
        n = std::min(n, kBlock);
        float amp = dbToGain(pick(r, -60.0f, 18.0f));
        for (int i = 0; i < n; ++i) {
            L[i] = amp * r.bipolar();
            R[i] = r.unipolar() < 0.5f ? L[i] : amp * r.bipolar();
        }
        if (r.unipolar() < 0.02f) bpm = pick(r, 40.0f, 300.0f);
        if (r.unipolar() < 0.01f) beat = pick(r, -8.0f, 4000.0f);  // transport jump / loop
        double bps = bpm / 60.0 / kSr;
        fx(r, L, R, n, beat, bps);
        st.scan(L, R, n);
        beat += n * bps;
        done += n;
    }
    return st;
}

void testStress() {
    Distortion d;
    d.prepare(kSr);
    Stress sd = stress(1, [&](Rng& r, float* l, float* rr, int n, double, double) {
        d.set(int(r.unipolar() * 5.99f), pick(r, 0, 1), pick(r, 0, 1), pick(r, 0, 1));
        d.process(l, rr, n);
    });
    report(sd.finite && sd.maxAbs < 64, "stress distortion 60 s", "finite, max |y| = %.2f (input up to +18 dBFS)",
           sd.maxAbs);

    Eq e;
    e.prepare(kSr);
    Stress se = stress(2, [&](Rng& r, float* l, float* rr, int n, double, double) {
        e.set(std::exp2(pick(r, std::log2(10.0f), std::log2(1000.0f))), pick(r, -12, 12), pick(r, -12, 12),
              std::exp2(pick(r, std::log2(1000.0f), std::log2(22000.0f))));
        e.process(l, rr, n);
    });
    report(se.finite && se.maxAbs < 64, "stress eq 60 s", "finite, max |y| = %.2f", se.maxAbs);

    Limiter lim;
    lim.prepare(kSr);
    Stress sl = stress(3, [&](Rng&, float* l, float* rr, int n, double, double) { lim.process(l, rr, n); });
    report(sl.finite && sl.maxAbs <= 0.999, "stress limiter 60 s", "finite, max |y| = %.5f", sl.maxAbs);

    TranceGate g;
    g.prepare(kSr);
    double maxIn = 0;
    Stress sg = stress(4, [&](Rng& r, float* l, float* rr, int n, double beat, double bps) {
        bool steps[kGateSteps];
        for (bool& s : steps) s = r.unipolar() < 0.6f;
        g.set(steps, 1 + int(r.unipolar() * 15.99f), kDivs[int(r.unipolar() * (kNumDivs - 0.01f))],
              pick(r, 0.05f, 1), pick(r, 0, 0.05f), pick(r, 0, 0.25f), pick(r, 0, 1));
        for (int i = 0; i < n; ++i) maxIn = std::max(maxIn, double(std::max(std::fabs(l[i]), std::fabs(rr[i]))));
        g.process(l, rr, n, beat, bps);
    });
    report(sg.finite && sg.maxAbs <= maxIn, "stress trance gate 60 s", "finite, never louder than input (%.2f <= %.2f)",
           sg.maxAbs, maxIn);

    Pump p;
    p.prepare(kSr);
    maxIn = 0;
    Stress sp = stress(5, [&](Rng& r, float* l, float* rr, int n, double beat, double bps) {
        p.set(kDivs[int(r.unipolar() * (kNumDivs - 0.01f))], pick(r, 0, 1), pick(r, 0.05f, 1));
        for (int i = 0; i < n; ++i) maxIn = std::max(maxIn, double(std::max(std::fabs(l[i]), std::fabs(rr[i]))));
        p.process(l, rr, n, beat, bps);
    });
    report(sp.finite && sp.maxAbs <= maxIn, "stress pump 60 s", "finite, never louder than input (%.2f <= %.2f)",
           sp.maxAbs, maxIn);
}

// CPU --------------------------------------------------------------------------------------------

double msPerSecond(const std::function<void(float*, float*, int, double, double)>& fx) {
    int seconds = 20, n = int(kSr) * seconds;
    Buf L = noise(0.5, n, 9), R = noise(0.5, n, 10);
    double bps = 140.0 / 60.0 / kSr, best = 1e9;
    for (int rep = 0; rep < 3; ++rep) {
        Buf l = L, r = R;
        auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < n; i += kBlock) fx(l.data() + i, r.data() + i, std::min(kBlock, n - i), i * bps, bps);
        double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        best = std::min(best, ms / seconds);
        if (!std::isfinite(l[n / 2])) std::printf("?");  // keep the work observable
    }
    return best;
}

void testCpu() {
    std::string s;
    for (int t = 0; t < 5; ++t) {
        Distortion d;
        d.prepare(kSr);
        d.set(t, 0.6f, 0.3f, 0.8f);
        double ms = msPerSecond([&](float* l, float* r, int n, double, double) {
            d.set(t, 0.6f, 0.3f, 0.8f);
            d.process(l, r, n);
        });
        char b[48];
        std::snprintf(b, sizeof b, "%s %.3f  ", kTypeNames[t], ms);
        s += b;
    }
    Distortion dm;
    dm.prepare(kSr);
    float drv = 0;
    double msMod = msPerSecond([&](float* l, float* r, int n, double, double) {
        drv = drv > 1 ? 0 : drv + 0.01f;  // drive modulated every block
        dm.set(DistFold, drv, 0.7f, 1);
        dm.process(l, r, n);
    });
    Eq e;
    e.prepare(kSr);
    double msEq = msPerSecond([&](float* l, float* r, int n, double, double) {
        e.set(80, 3, -2, 15000);
        e.process(l, r, n);
    });
    Limiter lim;
    lim.prepare(kSr);
    double msLim = msPerSecond([&](float* l, float* r, int n, double, double) { lim.process(l, r, n); });
    TranceGate g;
    g.prepare(kSr);
    double msGate = msPerSecond([&](float* l, float* r, int n, double beat, double bps) {
        g.set(kClassic, 16, 0.25f, 0.75f, 0.002f, 0.015f, 1);
        g.process(l, r, n, beat, bps);
    });
    Pump p;
    p.prepare(kSr);
    double msPump = msPerSecond([&](float* l, float* r, int n, double beat, double bps) {
        p.set(1, 0.7f, 0.55f);
        p.process(l, r, n, beat, bps);
    });
    std::printf("CPU   ms per second of 48 kHz stereo (lower is better)\n");
    info("distortion: %s(Fold, drive modulated per block: %.3f)", s.c_str(), msMod);
    info("eq %.3f   limiter %.3f   trance gate %.3f   pump %.3f", msEq, msLim, msGate, msPump);
}

// Renders ----------------------------------------------------------------------------------------

// Detuned saw chord (A minor, three saws per note spread across the stereo field), 8 s.
void chord(Buf& L, Buf& R) {
    int n = int(kSr * 8);
    L.assign(n, 0);
    R.assign(n, 0);
    const int notes[] = {57, 60, 64, 69, 72};
    const float cents[] = {-11, 0, 12};
    for (int k = 0; k < 5; ++k)
        for (int v = 0; v < 3; ++v) {
            Saw s;
            s.ph = (k * 3 + v) * 0.137;
            float hz = noteToHz(float(notes[k]) + cents[v] / 100.0f), pan = 0.5f + 0.35f * (v - 1);
            for (int i = 0; i < n; ++i) {
                float x = s.next(hz);
                L[i] += x * (1 - pan);
                R[i] += x * pan;
            }
        }
    OnePole lpL, lpR;  // soften to a pad
    lpL.set(5000, kSr);
    lpR.set(5000, kSr);
    float peak = 0;
    for (int i = 0; i < n; ++i) {
        float t = i / kSr, env = std::min(1.0f, t / 0.05f) * std::min(1.0f, (8.0f - t) / 0.3f);
        L[i] = lpL.lowpass(L[i]) * env;
        R[i] = lpR.lowpass(R[i]) * env;
        peak = std::max({peak, std::fabs(L[i]), std::fabs(R[i])});
    }
    for (int i = 0; i < n; ++i) {
        L[i] *= 0.5f / peak;  // -6 dBFS
        R[i] *= 0.5f / peak;
    }
}

// Rolling trance bass: off-beat 16ths, A F C G, 8 s at 140 BPM.
void bassline(Buf& L, Buf& R) {
    int n = int(kSr * 8);
    L.assign(n, 0);
    double stepSamples = 0.25 * 60.0 / 140.0 * kSr;
    const int roots[] = {33, 29, 36, 31};
    Saw s;
    Svf f;
    f.set(900, 0.9f, kSr);
    for (int i = 0; i < n; ++i) {
        int step = int(i / stepSamples);
        double inStep = i - step * stepSamples;
        float hz = noteToHz(float(roots[(step / 32) % 4]));
        float env = std::exp(-float(inStep) / (0.06f * kSr)) * std::min(1.0f, float(inStep) / 48);
        if (step % 4 == 0) env = 0;  // rest on the beat
        L[i] = f.lowpass(s.next(hz)) * env * 0.6f;
    }
    float peak = 0;
    for (float v : L) peak = std::max(peak, std::fabs(v));
    for (float& v : L) v *= 0.5f / peak;
    R = L;
}

void renders(const std::string& dir) {
    double bps = 140.0 / 60.0 / kSr;
    Buf cL, cR;
    chord(cL, cR);
    writeWav(dir + "/chord_dry.wav", cL, cR);
    {
        Buf L = cL, R = cR;
        TranceGate g;
        g.prepare(kSr);
        blocks(L, R, [&](float* l, float* r, int n, int off) {
            g.set(kClassic, 16, 0.25f, 0.75f, 0.002f, 0.015f, 1.0f);
            g.process(l, r, n, off * bps, bps);
        });
        writeWav(dir + "/chord_gate.wav", L, R);
    }
    {
        Buf L = cL, R = cR;
        Pump p;
        p.prepare(kSr);
        blocks(L, R, [&](float* l, float* r, int n, int off) {
            p.set(1.0f, 0.7f, 0.55f);
            p.process(l, r, n, off * bps, bps);
        });
        writeWav(dir + "/chord_pump.wav", L, R);
    }
    Buf bL, bR;
    bassline(bL, bR);
    writeWav(dir + "/bass_dry.wav", bL, bR);
    std::string peaks;
    for (int t = 0; t < 5; ++t) {
        Buf L = bL, R = bR;
        Distortion d;
        Limiter lim;
        d.prepare(kSr);
        lim.prepare(kSr);
        double gr = 0;
        blocks(L, R, [&](float* l, float* r, int n, int) {
            d.set(t, 0.6f, 0.5f, 1.0f);
            d.process(l, r, n);
            lim.process(l, r, n);
            gr = std::max(gr, double(lim.gainReductionDb()));
        });
        std::string name = kTypeNames[t];
        for (char& c : name) c = char(std::tolower(c));
        writeWav(dir + "/bass_dist_" + name + ".wav", L, R);
        char b[64];
        double rel = db(rms(L.data(), int(L.size())) / rms(bL.data(), int(bL.size())));
        std::snprintf(b, sizeof b, "%s %+.1f dB (lim %.1f)  ", kTypeNames[t], rel, gr);
        peaks += b;
    }
    std::printf("WAV   %s/{chord_dry,chord_gate,chord_pump,bass_dry,bass_dist_<type>}.wav\n", dir.c_str());
    info("bass at drive 0.6, RMS re dry: %s", peaks.c_str());
}

}  // namespace

int main(int argc, char** argv) {
    std::string dir = ".";
    bool cal = false;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--calibrate"))
            cal = true;
        else
            dir = argv[i];
    }
    if (cal) {
        calibrate();
        return 0;
    }
    testHalfband();
    testDistMixZero();
    testDistAliasing();
    testDistLoudness();
    testEq();
    testJumps();
    testLimiter();
    testGate();
    testPump();
    testStress();
    testCpu();
    renders(dir);
    std::printf("%s: %d failure%s\n", failures ? "FAILED" : "ALL PASS", failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}
