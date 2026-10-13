// wr-test-chips: what makes the chips the chips, checked through the engine.
//   - the frequency tables (NES, Game Boy, AY) give the hardware's pitches
//   - volume steps follow the chips' registers
//   - every oscillator type plays, in tune, at Era 0 (the hardware's pitch) and Era 100 (exact)
//   - the tracker's pitch lane steps on its frames, the chip arpeggio keeps one voice
//   - the NES level match keeps Era from jumping in loudness
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "dsp/chips.hpp"
#include "dsp/fm.hpp"
#include "engine.hpp"
#include "params.hpp"

namespace {

int failures = 0;
void check(bool ok, const char* what, const std::string& detail = "") {
    if (!ok) ++failures;
    std::printf("%s  %s%s%s\n", ok ? "PASS" : "FAIL", what, detail.empty() ? "" : ": ", detail.c_str());
}
std::string fmt(const char* f, double a = 0, double b = 0, double c = 0) {
    char buf[256];
    std::snprintf(buf, sizeof buf, f, a, b, c);
    return buf;
}
double cents(double f, double ref) { return 1200.0 * std::log2(f / ref); }

constexpr double kSr = 48000;

void setText(wr::ParamStore& st, const char* key, const char* text) {
    int i = wr::paramIndexByKey(key);
    double v = 0;
    if (i < 0 || !wr::textToValue(wr::paramDefs()[i], text, v)) {
        std::printf("FAIL  bad parameter %s=%s\n", key, text);
        ++failures;
        return;
    }
    st.set(i, v);
}

// A clean voice for measuring: no filter, drift or effects, every Modern layer off.
void cleanPatch(wr::ParamStore& st) {
    st.resetToDefaults();
    for (const char* k : {"modern.double", "modern.width", "modern.sub", "modern.space", "modern.glue", "modern.air"})
        setText(st, k, "0%");
    setText(st, "filter.type", "Off");
    setText(st, "voice.drift", "0%");
    setText(st, "voice.velocity", "0%");
}

struct Render {
    std::vector<float> L, R;
    int nans = 0;
    int maxVoices = 0;
};

// Plays the notes (key, on time, off time in seconds) for `seconds`.
Render play(wr::ParamStore& st, std::vector<std::array<double, 3>> notes, double seconds) {
    wr::Engine e(st);
    e.prepare(kSr, 256);
    Render r;
    size_t total = size_t(seconds * kSr);
    r.L.resize(total);
    r.R.resize(total);
    std::vector<float> l(256), rr(256);
    wr::Transport t;
    t.bpm = 120;
    for (size_t pos = 0; pos < total; pos += 256) {
        uint32_t n = uint32_t(std::min<size_t>(256, total - pos));
        e.beginBlock(t, n);
        uint32_t at = 0;
        for (auto& note : notes) {
            for (int edge = 0; edge < 2; ++edge) {
                size_t s = size_t(note[1 + edge] * kSr);
                if (s >= pos && s < pos + n) {
                    uint32_t off = uint32_t(s - pos);
                    if (off > at) e.render(at, off - at), at = off;
                    if (edge == 0) e.noteOn(int(note[0]), 0, 0.9f, -1);
                    else e.noteOff(int(note[0]), 0, -1);
                }
            }
        }
        if (at < n) e.render(at, n - at);
        e.endBlock(l.data(), rr.data(), n);
        r.maxVoices = std::max(r.maxVoices, e.voiceCount.load());
        for (uint32_t i = 0; i < n; ++i) {
            if (!std::isfinite(l[i]) || !std::isfinite(rr[i])) ++r.nans;
            r.L[pos + i] = l[i];
            r.R[pos + i] = rr[i];
        }
    }
    return r;
}

double rmsDb(const std::vector<float>& x, size_t from, size_t to) {
    double s = 0;
    for (size_t i = from; i < to && i < x.size(); ++i) s += double(x[i]) * x[i];
    return 10 * std::log10(std::max(s / double(std::max<size_t>(1, to - from)), 1e-20));
}

// Fundamental by normalized autocorrelation with parabolic interpolation (50 Hz .. 2 kHz).
double pitch(const std::vector<float>& x, size_t from, size_t len = 8192) {
    if (from + len + 2000 > x.size()) return 0;
    const int lo = int(kSr / 2000), hi = int(kSr / 50);
    std::vector<double> c(size_t(hi) + 2, 0.0);
    double e0 = 0;
    for (size_t i = 0; i < len; ++i) e0 += double(x[from + i]) * x[from + i];
    if (e0 <= 0) return 0;
    for (int lag = lo - 1; lag <= hi + 1; ++lag) {
        double s = 0, e1 = 0;
        for (size_t i = 0; i < len; ++i) {
            s += double(x[from + i]) * x[from + i + size_t(lag)];
            e1 += double(x[from + i + size_t(lag)]) * x[from + i + size_t(lag)];
        }
        c[size_t(lag)] = s / std::sqrt(e0 * e1 + 1e-30);
    }
    // the first strong peak (the period, not a multiple of it)
    double best = 0;
    for (int lag = lo; lag <= hi; ++lag) best = std::max(best, c[size_t(lag)]);
    for (int lag = lo; lag <= hi; ++lag) {
        if (c[size_t(lag)] >= 0.9 * best && c[size_t(lag)] >= c[size_t(lag) - 1] && c[size_t(lag)] >= c[size_t(lag) + 1]) {
            double a = c[size_t(lag) - 1], b = c[size_t(lag)], d = c[size_t(lag) + 1];
            double den = a - 2 * b + d, p = den != 0 ? 0.5 * (a - d) / den : 0;
            return kSr / (lag + p);
        }
    }
    return 0;
}

}  // namespace

int main() {
    using namespace wr;

    // ---- frequency tables
    check(std::fabs(chipHz(OscNesPulse, 440) - kNesCpu / (16.0 * 254)) < 1e-6, "NES pulse A4 = CPU / (16 x 254)",
          fmt("%.3f Hz", chipHz(OscNesPulse, 440)));
    check(std::fabs(chipHz(OscNesTriangle, 440) - kNesCpu / (32.0 * 127)) < 1e-6, "NES triangle A4 = CPU / (32 x 127)",
          fmt("%.3f Hz", chipHz(OscNesTriangle, 440)));
    check(std::fabs(chipHz(OscGbPulse, 440) - 131072.0 / 298) < 1e-6, "Game Boy pulse A4 = 131072 / 298",
          fmt("%.3f Hz", chipHz(OscGbPulse, 440)));
    check(std::fabs(chipHz(OscAyBuzz, 440) - kAyClock / (256.0 * 16)) < 1e-6, "AY envelope A4 = clock / (256 x 16), 28 cents flat",
          fmt("%.3f Hz, %+.1f ct", chipHz(OscAyBuzz, 440), cents(chipHz(OscAyBuzz, 440), 440)));
    check(std::fabs(chipHz(OscNesNoise, 18000) - kNesCpu / 96) < 1e-6, "NES noise snaps to its sixteen periods",
          fmt("%.1f Hz", chipHz(OscNesNoise, 18000)));

    // ---- volume steps
    check(steppedGain(OscNesPulse, 1.0f) == 1.0f && steppedGain(OscNesPulse, 0.02f) == 0.0f,
          "NES pulse volume: 15 is full, under half a step is silent");
    check(std::fabs(steppedGain(OscNesPulse, 0.5f) - nesPulseDac(8) / nesPulseDac(15)) < 1e-6,
          "NES pulse half volume goes through the DAC curve", fmt("%.4f", steppedGain(OscNesPulse, 0.5f)));
    check(steppedGain(OscGbWave, 0.6f) == 0.5f && steppedGain(OscGbWave, 0.3f) == 0.25f,
          "Game Boy wave volume has four steps");
    check(steppedGain(OscNesTriangle, 0.3f) == 1.0f && steppedGain(OscNesTriangle, 0.05f) == 0.0f,
          "NES triangle has no volume: on or off");

    // ---- FM algorithms
    int carriers[kFmAlgorithms];
    for (int a = 0; a < kFmAlgorithms; ++a) {
        int n = 0;
        for (int op = 0; op < kFmOps; ++op) n += (fmAlgorithm(a).carriers >> op) & 1;
        carriers[a] = n;
    }
    check(carriers[0] == 1 && carriers[3] == 1 && carriers[4] == 2 && carriers[5] == 3 && carriers[7] == 4,
          "FM algorithms 1/4/5/6/8 have 1/1/2/3/4 carriers");

    // ---- every type plays in tune at Era 0 and 100
    ParamStore st;
    const auto& types = paramDefs()[size_t(paramIndexByKey("oscA.type"))].labels;
    for (int t = 0; t < OscTypeCount; ++t) {
        for (int era : {0, 100}) {
            cleanPatch(st);
            setText(st, "oscA.type", types[size_t(t)].c_str());
            if (t == OscGbWave) setText(st, "oscA.shape", "4");  // the sine table: one zero crossing a cycle
            if (t == OscSidCombo) setText(st, "oscA.shape", "2");
            setText(st, "era.amount", era ? "100%" : "0%");
            Render r = play(st, {{{69, 0.0, 1.4}}}, 1.6);
            double level = rmsDb(r.L, 4800, 48000);
            bool noise = t == OscNesNoise || t == OscSidNoise;
            std::string name = types[size_t(t)] + (era ? " at Era 100" : " at Era 0");
            if (noise) {
                check(r.nans == 0 && level > -45, (name + " plays").c_str(), fmt("%.1f dB RMS", level));
                continue;
            }
            double want = era ? 440.0 : (isChip(t) ? chipHz(t, 440) : 440.0);
            double f = pitch(r.L, 9600);
            double err = f > 0 ? cents(f, want) : 999;
            check(r.nans == 0 && level > -45 && std::fabs(err) < 3, (name + " in tune").c_str(),
                  fmt("%.2f Hz (want %.2f, %+.1f ct), %.1f dB", f, want, err) + fmt(" RMS %.1f", level));
        }
    }

    // ---- tracker: a +12 step one frame long at 10 Hz plays an octave up after 0.1 s
    cleanPatch(st);
    setText(st, "oscA.type", "NES Pulse");
    setText(st, "era.amount", "100%");
    setText(st, "seq.on", "On");
    setText(st, "seq.rate", "5 Hz");
    setText(st, "seq.pitch.length", "2");
    setText(st, "seq.pitch2", "+12 st");
    {
        Render r = play(st, {{{57, 0.0, 1.0}}}, 1.1);
        double f0 = pitch(r.L, 1000, 4096), f1 = pitch(r.L, size_t(0.45 * kSr), 4096);
        check(std::fabs(cents(f0, 220)) < 5 && std::fabs(cents(f1, 440)) < 5, "tracker pitch lane: step 2 is an octave up",
              fmt("%.1f Hz then %.1f Hz", f0, f1));
    }

    // ---- chip arpeggio: one voice, stepping through the chord
    cleanPatch(st);
    setText(st, "oscA.type", "NES Pulse");
    setText(st, "arp.on", "On");
    setText(st, "arp.sync", "Off");
    setText(st, "arp.rate", "10 Hz");
    setText(st, "arp.retrig", "Off");
    setText(st, "arp.gate", "100%");
    {
        Render r = play(st, {{{57, 0.0, 1.2}}, {{60, 0.0, 1.2}}, {{64, 0.0, 1.2}}}, 1.3);
        double f[3];
        for (int k = 0; k < 3; ++k) f[k] = pitch(r.L, size_t((0.31 + 0.1 * k) * kSr), 2048);
        check(r.maxVoices == 1, "chip arpeggio keeps one voice", fmt("%.0f voices at most", r.maxVoices));
        check(std::fabs(cents(f[0], 220.0)) < 15 && std::fabs(cents(f[1], 261.63)) < 15 && std::fabs(cents(f[2], 329.63)) < 15,
              "chip arpeggio steps A3, C4, E4 at 10 Hz", fmt("%.1f, %.1f, %.1f Hz", f[0], f[1], f[2]));
    }

    // ---- the NES level match: Era doesn't jump on a triangle bass note
    double lv[2];
    for (int era : {0, 1}) {
        cleanPatch(st);
        setText(st, "oscA.type", "NES Triangle");
        setText(st, "era.amount", era ? "100%" : "0%");
        Render r = play(st, {{{45, 0.0, 1.0}}}, 1.1);
        lv[era] = rmsDb(r.L, 4800, 43200);
    }
    check(std::fabs(lv[1] - lv[0]) < 2.0, "NES triangle at A2: Era 0 and 100 within 2 dB", fmt("%.1f vs %.1f dB", lv[0], lv[1]));

    std::printf("%s: %d failure%s\n", failures ? "FAILED" : "ALL PASS", failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}
