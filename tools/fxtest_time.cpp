// Test and render harness for the time-based effects (delay, reverb, chorus, phaser). Standalone:
//   clang++ -std=c++20 -O2 -Wall -Wextra -Isrc tools/fxtest_time.cpp -o $OUT/fxtest_time
//   $OUT/fxtest_time [wavDir]      (WAVs default to the binary's directory; exit code = failed checks)
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "fx/chorus.hpp"
#include "fx/delay.hpp"
#include "fx/phaser.hpp"
#include "fx/reverb.hpp"

using namespace wr;

namespace {

int failures = 0, checks = 0;

void check(bool pass, const char* fmt, ...) {
    ++checks;
    if (!pass) ++failures;
    std::printf("%s  ", pass ? "PASS" : "FAIL");
    va_list args;
    va_start(args, fmt);
    std::vprintf(fmt, args);
    va_end(args);
    std::printf("\n");
}

void info(const char* fmt, ...) {
    std::printf("info  ");
    va_list args;
    va_start(args, fmt);
    std::vprintf(fmt, args);
    va_end(args);
    std::printf("\n");
}

struct Stereo {
    std::vector<float> l, r;
    explicit Stereo(size_t n = 0) : l(n, 0.0f), r(n, 0.0f) {}
    size_t size() const { return l.size(); }
};

Stereo noise(size_t n, uint32_t seed) {
    Stereo s(n);
    Rng rng(seed);
    for (size_t i = 0; i < n; ++i) {
        s.l[i] = rng.bipolar();
        s.r[i] = rng.bipolar();
    }
    return s;
}

Stereo sine(size_t n, float hz, float amp, float sr) {
    Stereo s(n);
    for (size_t i = 0; i < n; ++i) s.l[i] = s.r[i] = amp * std::sin(kTwoPi * hz * float(double(i) / sr));
    return s;
}

// Parameter ranges drive the random-jump tests. `extreme` is the fixed worst case for the stress test.
struct Range {
    float lo, hi, extreme;
    bool log = false, integer = false;
};

float pick(const Range& r, Rng& rng, bool biasExtremes) {
    float u = rng.unipolar();
    if (biasExtremes && rng.unipolar() < 0.5f) u = rng.unipolar() < 0.5f ? 0.0f : 1.0f;
    if (r.integer) return std::floor(r.lo + u * (r.hi - r.lo + 0.999f));
    return r.log ? r.lo * std::pow(r.hi / r.lo, u) : r.lo + u * (r.hi - r.lo);
}

struct DelayCase {
    static constexpr const char* kName = "delay";
    static constexpr int kMix = 6;
    static std::vector<Range> ranges() {
        return {{0, 2, 0, false, true},     {0.001f, 4, 0.001f, true}, {0.001f, 4, 0.0013f, true},
                {0, 1, 1},                  {20, 2000, 20, true},      {1000, 20000, 20000, true},
                {0, 1, 0.5f},               {0, 1, 1},                 {0, 1, 1},
                {0, 1, 0}};
    }
    Delay fx;
    void set(const std::vector<float>& p) { fx.set(int(p[0]), p[1], p[2], p[3], p[4], p[5], p[6], p[7], p[8], p[9]); }
};

struct ReverbCase {
    static constexpr const char* kName = "reverb";
    static constexpr int kMix = 5;
    static std::vector<Range> ranges() {
        return {{0, 1, 0}, {0.3f, 30, 30, true}, {0, 0.25f, 0}, {0, 1, 0}, {20, 1000, 20, true}, {0, 1, 0.5f},
                {0, 1, 1}};
    }
    Reverb fx;
    void set(const std::vector<float>& p) { fx.set(p[0], p[1], p[2], p[3], p[4], p[5], p[6]); }
};

struct ChorusCase {
    static constexpr const char* kName = "chorus";
    static constexpr int kMix = 2;
    static std::vector<Range> ranges() { return {{0.05f, 5, 5, true}, {0, 1, 1}, {0, 1, 0.5f}}; }
    Chorus fx;
    void set(const std::vector<float>& p) { fx.set(p[0], p[1], p[2]); }
};

struct PhaserCase {
    static constexpr const char* kName = "phaser";
    static constexpr int kMix = 3;
    static std::vector<Range> ranges() { return {{0.02f, 5, 5, true}, {0, 1, 1}, {0, 1, 1}, {0, 1, 0.5f}}; }
    Phaser fx;
    void set(const std::vector<float>& p) { fx.set(p[0], p[1], p[2], p[3]); }
};

template <class C>
std::vector<float> extremes() {
    std::vector<float> p;
    for (const Range& r : C::ranges()) p.push_back(r.extreme);
    return p;
}

template <class C>
std::vector<float> randomParams(Rng& rng, bool biasExtremes) {
    std::vector<float> p;
    for (const Range& r : C::ranges()) p.push_back(pick(r, rng, biasExtremes));
    return p;
}

float maxAbsDiff(const Stereo& a, const Stereo& b, size_t from = 0) {
    float m = 0;
    for (size_t i = from; i < a.size(); ++i)
        m = std::max({m, std::fabs(a.l[i] - b.l[i]), std::fabs(a.r[i] - b.r[i])});
    return m;
}

float maxDerivative(const Stereo& s, size_t from) {
    float m = 0;
    for (size_t i = std::max<size_t>(from, 1); i < s.size(); ++i)
        m = std::max({m, std::fabs(s.l[i] - s.l[i - 1]), std::fabs(s.r[i] - s.r[i - 1])});
    return m;
}

// Mix 0 is bit-transparent, both from the first set() and after the mix smoother settles back to 0.
template <class C>
void testTransparent() {
    const float sr = 48000;
    Rng rng(0xC0FFEEu);
    float worst = 0;
    for (int trial = 0; trial < 8; ++trial) {
        C c;
        c.fx.prepare(sr);
        std::vector<float> p = randomParams<C>(rng, true);
        p[C::kMix] = 0;
        c.set(p);
        const Stereo in = noise(size_t(sr * 1.5f), 7u + trial);
        Stereo out = in;
        for (size_t i = 0; i < out.size();) {
            const int n = std::min<int>(1 + int(rng.nextU32() % 512), int(out.size() - i));
            c.fx.process(out.l.data() + i, out.r.data() + i, n);
            i += size_t(n);
        }
        worst = std::max(worst, maxAbsDiff(in, out));

        // Mix up to 0.8 for 0.5 s, back to 0: after 0.5 s of settling the output must be the input again.
        Stereo in2 = noise(size_t(sr * 2), 99u + trial), out2 = in2;
        const size_t half = size_t(sr * 0.5f);
        p[C::kMix] = 0.8f;
        c.set(p);
        c.fx.process(out2.l.data(), out2.r.data(), 0);
        for (size_t i = 0; i < out2.size(); i += 256) {
            if (i >= half && p[C::kMix] != 0) {
                p[C::kMix] = 0;
                c.set(p);
            }
            c.fx.process(out2.l.data() + i, out2.r.data() + i, int(std::min<size_t>(256, out2.size() - i)));
        }
        worst = std::max(worst, maxAbsDiff(in2, out2, 2 * half));
    }
    check(worst < 1e-6f, "%-7s mix 0 transparent             max |y-x| = %.3g", C::kName, worst);
}

// 30 s of white noise at the fixed extreme settings, then 30 s with random (extreme-biased) parameter jumps
// every block and random block sizes; then 20 s of silence, which must decay without subnormal output.
template <class C>
void testStability(float sr, float seconds) {
    C c;
    c.fx.prepare(sr);
    c.set(extremes<C>());
    Rng rng(0xBADC0DEu);
    const size_t total = size_t(sr * seconds), halfway = total / 2;
    Stereo buf = noise(total, 1234u);
    bool finite = true;
    float peak = 0;
    for (size_t i = 0; i < total;) {
        int n = 512;
        if (i >= halfway) {
            c.set(randomParams<C>(rng, true));
            n = 1 + int(rng.nextU32() % 512);
        }
        n = std::min<int>(n, int(total - i));
        c.fx.process(buf.l.data() + i, buf.r.data() + i, n);
        for (int k = 0; k < n; ++k) {
            const float a = buf.l[i + k], b = buf.r[i + k];
            finite = finite && std::isfinite(a) && std::isfinite(b);
            peak = std::max({peak, std::fabs(a), std::fabs(b)});
        }
        i += size_t(n);
    }

    // Decay into silence with moderate settings: outputs must reach exact zero or stay normal, never subnormal.
    std::vector<float> p = extremes<C>();
    for (size_t k = 0; k < p.size(); ++k) {
        const Range r = C::ranges()[k];
        p[k] = r.integer ? r.lo : (r.log ? std::sqrt(r.lo * r.hi) : 0.5f * (r.lo + r.hi));
    }
    c.set(p);
    Stereo silent(size_t(sr * 20));
    int subnormals = 0;
    for (size_t i = 0; i < silent.size(); i += 512) {
        const int n = int(std::min<size_t>(512, silent.size() - i));
        c.fx.process(silent.l.data() + i, silent.r.data() + i, n);
    }
    for (size_t i = 0; i < silent.size(); ++i) {
        subnormals += std::fpclassify(silent.l[i]) == FP_SUBNORMAL || std::fpclassify(silent.r[i]) == FP_SUBNORMAL;
        finite = finite && std::isfinite(silent.l[i]) && std::isfinite(silent.r[i]);
    }
    check(finite && peak < 8.0f && subnormals == 0,
          "%-7s %3.0f kHz %2.0f s noise, extreme + jumps   peak %.2f, finite %s, subnormals in decay %d", C::kName,
          sr / 1000, seconds, peak, finite ? "yes" : "NO", subnormals);
}

// Every 64 samples every parameter jumps to a random value across its full range; the output's largest
// sample-to-sample step is compared with the clean sine's. Limits sit above the legitimate worst case (dry
// plus wet, resonance, pitch glide; measured over seeds and 110 Hz..1 kHz tones) and well below a click:
// an unsmoothed mix measures 34..60x, a delay time without glide 12x.
template <class C>
void testClicks(float hz, float limit) {
    const float sr = 48000;
    C c;
    c.fx.prepare(sr);
    Rng rng(0x5EEDu);
    const Stereo in = sine(size_t(sr * 8), hz, 0.5f, sr);
    Stereo out = in;
    for (size_t i = 0; i < out.size(); i += 64) {
        c.set(randomParams<C>(rng, false));
        c.fx.process(out.l.data() + i, out.r.data() + i, int(std::min<size_t>(64, out.size() - i)));
    }
    const float ratio = maxDerivative(out, 0) / maxDerivative(in, 0);
    check(ratio < limit, "%-7s jumps every 64 samples, %3.0f Hz sine  max step %.2fx the input's (limit %.1fx)",
          C::kName, hz, ratio, limit);
}

// The engine bypasses a disabled effect and calls reset() when it comes back on: enabling at mix 1 in the
// middle of a sine (the previous sample went out dry) must not step the output. Snapping mix would drop
// the dry path at once, a step of ~35x; the fade from dry keeps the first 2 ms close to the input.
template <class C>
void testEnable() {
    const float sr = 48000, hz = 220;
    Rng rng(0xE7AB1Eu);
    float worst = 0;
    for (int trial = 0; trial < 8; ++trial) {
        C c;
        c.fx.prepare(sr);
        std::vector<float> p = randomParams<C>(rng, false);
        p[C::kMix] = 1;
        c.set(p);
        Stereo buf(size_t(sr * 0.002f) + 1);
        for (size_t i = 0; i < buf.size(); ++i)
            buf.l[i] = buf.r[i] = 0.5f * std::cos(kTwoPi * hz * float(double(i) / sr));
        const Stereo in = buf;
        c.fx.process(buf.l.data() + 1, buf.r.data() + 1, int(buf.size() - 1));  // sample 0 is the bypassed one
        worst = std::max(worst, maxDerivative(buf, 0) / (0.5f * kTwoPi * hz / sr));
    }
    check(worst < 2.0f, "%-7s enabled at mix 1 mid-sine, first 2 ms       max step %.2fx the sine's (limit 2.0x)",
          C::kName, worst);
}

// Schroeder backward integration of the impulse response energy; RT60 from a line fit between `top` and
// `bottom` dB (T30: -5..-35, T20: -5..-25), extrapolated to 60 dB.
float schroederRt60(const Stereo& ir, float sr, float top, float bottom) {
    std::vector<double> edc(ir.size());
    double acc = 0;
    for (size_t i = ir.size(); i-- > 0;) {
        acc += double(ir.l[i]) * ir.l[i] + double(ir.r[i]) * ir.r[i];
        edc[i] = acc;
    }
    double sx = 0, sy = 0, sxx = 0, sxy = 0;
    int count = 0;
    for (size_t i = 0; i < edc.size(); ++i) {
        const double db = 10.0 * std::log10(edc[i] / edc[0] + 1e-30);
        if (db > top) continue;
        if (db < bottom) break;
        const double x = double(i) / sr;
        sx += x; sy += db; sxx += x * x; sxy += x * db;
        ++count;
    }
    const double slope = (count * sxy - sx * sy) / (count * sxx - sx * sx);
    return float(-60.0 / slope);
}

Stereo reverbImpulse(float sr, float size, float decay, float seconds) {
    Reverb rv;
    rv.prepare(sr);
    rv.set(size, decay, 0, 0, 20, 1, 1);
    Stereo preroll(size_t(sr * 0.25f));  // let mix finish its fade-in from dry
    rv.process(preroll.l.data(), preroll.r.data(), int(preroll.size()));
    Stereo ir(size_t(sr * seconds));
    ir.l[0] = ir.r[0] = 1;
    for (size_t i = 0; i < ir.size(); i += 512)
        rv.process(ir.l.data() + i, ir.r.data() + i, int(std::min<size_t>(512, ir.size() - i)));
    return ir;
}

void testRt60() {
    const float sr = 48000;
    for (float decay : {1.0f, 3.0f, 8.0f}) {
        const Stereo ir = reverbImpulse(sr, 0.5f, decay, 2.0f * decay + 1.0f);
        const float t30 = schroederRt60(ir, sr, -5, -35), t20 = schroederRt60(ir, sr, -5, -25);
        const float err = t30 / decay - 1.0f;
        check(std::fabs(err) < 0.25f, "reverb  RT60 decay %4.1f s (size 0.5, damp 0)  T30 %.2f s (%+.0f%%), T20 %.2f s",
              decay, t30, 100 * err, t20);
    }
    for (float size : {0.0f, 1.0f})
        for (float decay : {1.0f, 10.0f}) {
            const Stereo ir = reverbImpulse(sr, size, decay, 2.0f * decay + 1.0f);
            info("reverb  RT60 decay %4.1f s at size %.0f: T30 %.2f s", decay, size, schroederRt60(ir, sr, -5, -35));
        }
}

// Impulse into a ping-pong delay: echoes must alternate L, R, L, R exactly `time` apart.
void testEchoTimes(float sr) {
    const float time = 0.375f;
    Delay d;
    d.prepare(sr);
    d.set(DelayPingPong, time, time, 0.5f, 20, 20000, 1, 1, 0, 0);
    Stereo buf(size_t(sr * 1.7f));
    buf.l[0] = buf.r[0] = 1;
    for (size_t i = 0; i < buf.size(); i += 512)
        d.process(buf.l.data() + i, buf.r.data() + i, int(std::min<size_t>(512, buf.size() - i)));
    int worst = 0;
    float leak = 0;
    std::string where;
    for (int e = 1; e <= 4; ++e) {
        const double expect = double(time) * sr * e;
        const std::vector<float>& on = (e & 1) ? buf.l : buf.r;
        const std::vector<float>& off = (e & 1) ? buf.r : buf.l;
        size_t best = 0;
        float bestV = 0, offV = 0;
        for (size_t i = size_t(expect) - 200; i < size_t(expect) + 200; ++i) {
            if (std::fabs(on[i]) > bestV) bestV = std::fabs(on[i]), best = i;
            offV = std::max(offV, std::fabs(off[i]));
        }
        worst = std::max(worst, int(std::ceil(std::fabs(double(best) - expect))));
        leak = std::max(leak, offV / bestV);
        char tmp[48];
        std::snprintf(tmp, sizeof tmp, "%s%c@%zu", e > 1 ? " " : "", (e & 1) ? 'L' : 'R', best);
        where += tmp;
    }
    check(worst <= 1 && leak < 0.01f, "delay   ping-pong %.3f s at %.1f kHz          echoes %s (want n*%.1f), off-side %.1g",
          time, sr / 1000, where.c_str(), double(time) * sr, leak);
}

// With the default 200 Hz / 6 kHz loop filters, a 1 kHz tone burst's echoes (energy centroid) stay on the
// grid over 8 echoes: the filters' group delay is compensated in the read time.
void testEchoGrid() {
    const float sr = 48000, time = 0.375f;
    Delay d;
    d.prepare(sr);
    d.set(DelayPingPong, time, time, 0.9f, 200, 6000, 1, 1, 0, 0);
    Stereo buf(size_t(sr * 3.5f));
    for (int i = 0; i < 192; ++i)
        buf.l[i] = buf.r[i] = (0.5f - 0.5f * std::cos(kTwoPi * i / 192.0f)) * std::sin(kTwoPi * 1000.0f * i / sr);
    auto centroid = [](const std::vector<float>& x, size_t at) {
        double sum = 0, weight = 0;
        for (int i = -400; i < 600; ++i) {
            const double v = at + i < x.size() && int(at) + i >= 0 ? x[at + i] : 0.0;
            sum += v * v * i;
            weight += v * v;
        }
        return sum / weight;
    };
    const double own = centroid(buf.l, 0);
    for (size_t i = 0; i < buf.size(); i += 512)
        d.process(buf.l.data() + i, buf.r.data() + i, int(std::min<size_t>(512, buf.size() - i)));
    double worst = 0;
    for (int e = 1; e <= 8; ++e)
        worst = std::max(worst, std::fabs(centroid((e & 1) ? buf.l : buf.r, size_t(double(time) * sr * e)) - own));
    check(worst <= 1.0, "delay   default filters, 1 kHz burst, 8 echoes     worst centroid offset %.2f samples", worst);
}

template <class C>
float cpuMsPerSecond(const std::vector<float>& params) {
    const float sr = 48000;
    const Stereo src = noise(size_t(sr * 10), 42u);
    float best = 1e9f;
    for (int rep = 0; rep < 3; ++rep) {
        C c;
        c.fx.prepare(sr);
        c.set(params);
        Stereo buf = src;
        const auto t0 = std::chrono::steady_clock::now();
        for (size_t i = 0; i < buf.size(); i += 512)
            c.fx.process(buf.l.data() + i, buf.r.data() + i, int(std::min<size_t>(512, buf.size() - i)));
        const auto t1 = std::chrono::steady_clock::now();
        best = std::min(best, float(std::chrono::duration<double, std::milli>(t1 - t0).count() / 10.0));
    }
    return best;
}

// Test phrase: 140 BPM sixteenth-note saw plucks over Am F C G, with rests so echoes and tails show.
float polyBlep(float t, float dt) {
    if (t < dt) { t /= dt; return t + t - t * t - 1.0f; }
    if (t > 1.0f - dt) { t = (t - 1.0f) / dt; return t * t + t + t + 1.0f; }
    return 0.0f;
}

Stereo makePhrase(float sr, float seconds) {
    const double step = 60.0 / 140.0 / 4.0;
    const int chords[4][4] = {{69, 72, 76, 81}, {65, 69, 72, 77}, {67, 72, 76, 79}, {67, 71, 74, 79}};
    const int pattern[16] = {0, -1, 2, 1, -1, 2, -1, 3, 0, -1, 2, 1, -1, 3, -1, 2};
    Stereo out(size_t(sr * seconds));
    for (int bar = 0; bar < 4; ++bar)
        for (int s = 0; s < 16; ++s) {
            if (pattern[s] < 0) continue;
            const float hz = noteToHz(float(chords[bar][pattern[s]]));
            const size_t at = size_t((bar * 16 + s) * step * sr);
            Svf filter;
            float ph[2] = {0.0f, 0.37f};
            const float inc[2] = {hz * std::exp2(8.0f / 1200) / sr, hz * std::exp2(-8.0f / 1200) / sr};
            for (size_t i = 0; i < size_t(0.7f * sr) && at + i < out.size(); ++i) {
                const float t = float(i) / sr;
                float saw = 0;
                for (int k = 0; k < 2; ++k) {
                    saw += 2.0f * ph[k] - 1.0f - polyBlep(ph[k], inc[k]);
                    ph[k] += inc[k];
                    if (ph[k] >= 1.0f) ph[k] -= 1.0f;
                }
                filter.set(250.0f + 7000.0f * std::exp(-t / 0.06f), 0.9f, sr);
                const float amp = (1.0f - std::exp(-t / 0.002f)) * std::exp(-t / 0.15f);
                const float y = filter.lowpass(saw) * amp;
                out.l[at + i] += y;
                out.r[at + i] += y;
            }
        }
    float peak = 0;
    for (float v : out.l) peak = std::max(peak, std::fabs(v));
    for (size_t i = 0; i < out.size(); ++i) out.l[i] = out.r[i] = out.l[i] * (0.5f / peak);
    return out;
}

bool writeWav(const std::string& path, const Stereo& s, float sr) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    auto u32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); };
    auto u16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
    const uint32_t frames = uint32_t(s.size()), data = frames * 8;
    std::fwrite("RIFF", 1, 4, f);
    u32(4 + 26 + 12 + 8 + data);
    std::fwrite("WAVEfmt ", 1, 8, f);
    u32(18);
    u16(3);  // IEEE float
    u16(2);
    u32(uint32_t(sr));
    u32(uint32_t(sr) * 8);
    u16(8);
    u16(32);
    u16(0);
    std::fwrite("fact", 1, 4, f);
    u32(4);
    u32(frames);
    std::fwrite("data", 1, 4, f);
    u32(data);
    for (uint32_t i = 0; i < frames; ++i) {
        std::fwrite(&s.l[i], 4, 1, f);
        std::fwrite(&s.r[i], 4, 1, f);
    }
    return std::fclose(f) == 0;
}

template <class C>
Stereo render(const Stereo& dry, const std::vector<float>& params) {
    C c;
    c.fx.prepare(48000);
    c.set(params);
    Stereo out = dry;
    for (size_t i = 0; i < out.size(); i += 512)
        c.fx.process(out.l.data() + i, out.r.data() + i, int(std::min<size_t>(512, out.size() - i)));
    return out;
}

float rmsDb(const Stereo& s) {
    double acc = 0;
    for (size_t i = 0; i < s.size(); ++i) acc += double(s.l[i]) * s.l[i] + double(s.r[i]) * s.r[i];
    return float(10.0 * std::log10(acc / (2.0 * double(s.size())) + 1e-20));
}

}  // namespace

int main(int argc, char** argv) {
    std::string outDir = argc > 1 ? argv[1] : std::string(argv[0]);
    if (argc <= 1) {
        const size_t slash = outDir.find_last_of('/');
        outDir = slash == std::string::npos ? "." : outDir.substr(0, slash);
    }

    std::printf("-- mix 0 transparency\n");
    testTransparent<DelayCase>();
    testTransparent<ReverbCase>();
    testTransparent<ChorusCase>();
    testTransparent<PhaserCase>();

    std::printf("-- stability: white noise at extreme settings with random jumps\n");
    testStability<DelayCase>(48000, 60);
    testStability<ReverbCase>(48000, 60);
    testStability<ChorusCase>(48000, 60);
    testStability<PhaserCase>(48000, 60);
    for (float sr : {44100.0f, 192000.0f}) {
        testStability<DelayCase>(sr, 10);
        testStability<ReverbCase>(sr, 10);
        testStability<ChorusCase>(sr, 10);
        testStability<PhaserCase>(sr, 10);
    }

    std::printf("-- reverb RT60 (Schroeder)\n");
    testRt60();

    std::printf("-- delay echo timing\n");
    testEchoTimes(48000);
    testEchoTimes(44100);
    testEchoGrid();

    std::printf("-- clicks: parameter jumps every 64 samples\n");
    testClicks<DelayCase>(220, 3);
    testClicks<ReverbCase>(220, 5);
    testClicks<ChorusCase>(220, 3.5f);
    testClicks<PhaserCase>(220, 4);
    testEnable<DelayCase>();
    testEnable<ReverbCase>();
    testEnable<ChorusCase>();
    testEnable<PhaserCase>();

    std::printf("-- CPU (48 kHz stereo, 512-sample blocks)\n");
    const std::vector<float> delayP = {DelayPingPong, 0.3214f, 0.3214f, 0.45f, 200, 6000, 0.3f, 1, 0.1f, 0.5f};
    const std::vector<float> reverbP = {0.7f, 4, 0.02f, 0.4f, 150, 0.35f, 1};
    const std::vector<float> chorusP = {0.4f, 0.5f, 0.5f};
    const std::vector<float> phaserP = {0.2f, 0.7f, 0.6f, 0.5f};
    info("delay  %.2f ms per second of audio", cpuMsPerSecond<DelayCase>(delayP));
    info("reverb %.2f ms per second of audio", cpuMsPerSecond<ReverbCase>(reverbP));
    info("chorus %.2f ms per second of audio", cpuMsPerSecond<ChorusCase>(chorusP));
    info("phaser %.2f ms per second of audio", cpuMsPerSecond<PhaserCase>(phaserP));

    std::printf("-- renders (140 BPM saw plucks) to %s\n", outDir.c_str());
    const Stereo dry = makePhrase(48000, 8.0f);
    struct Job { const char* file; Stereo audio; };
    const Job jobs[] = {{"phrase_dry.wav", dry},
                        {"phrase_delay.wav", render<DelayCase>(dry, delayP)},
                        {"phrase_reverb.wav", render<ReverbCase>(dry, reverbP)},
                        {"phrase_chorus.wav", render<ChorusCase>(dry, chorusP)},
                        {"phrase_phaser.wav", render<PhaserCase>(dry, phaserP)}};
    for (const Job& j : jobs) {
        const std::string path = outDir + "/" + j.file;
        check(writeWav(path, j.audio, 48000), "wrote %s (%.1f dB RMS)", path.c_str(), rmsDb(j.audio));
    }

    // Wet-only level against the dry phrase: turning mix up should not jump in loudness.
    const float dryDb = rmsDb(dry);
    std::vector<float> p = delayP;
    p[DelayCase::kMix] = 1;
    p[9] = 0;
    info("wet-only level vs dry: delay %+.1f dB", rmsDb(render<DelayCase>(dry, p)) - dryDb);
    float lo = 1e9f, hi = -1e9f;
    for (float size : {0.0f, 0.7f, 1.0f})
        for (float decay : {1.0f, 4.0f, 10.0f}) {
            const float db = rmsDb(render<ReverbCase>(dry, {size, decay, 0.02f, 0.4f, 150, 1, 1})) - dryDb;
            lo = std::min(lo, db);
            hi = std::max(hi, db);
        }
    const float db30 = rmsDb(render<ReverbCase>(dry, {0.7f, 30, 0.02f, 0.4f, 150, 1, 1})) - dryDb;
    check(lo > -6 && hi < 6, "reverb  wet-only level vs dry, size 0..1, decay 1..10 s: %+.1f..%+.1f dB (decay 30: %+.1f)",
          lo, hi, db30);
    info("wet-only level vs dry: chorus %+.1f dB, phaser %+.1f dB",
         rmsDb(render<ChorusCase>(dry, {0.4f, 0.5f, 1})) - dryDb,
         rmsDb(render<PhaserCase>(dry, {0.2f, 0.7f, 0.6f, 1})) - dryDb);

    std::printf("-- %d checks, %d failed\n", checks, failures);
    return failures;
}
