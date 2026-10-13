// wr-test-arp: the arpeggiator's first steps on a new chord, with the host's transport playing.
//   - a chord's notes reach the arp one at a time: its first note plays once, then the next one up
//   - at 140 BPM a beat isn't a whole number of samples, so a chord placed on a beat lands a fraction
//     of a sample early: the first step still plays alone, with no second step on the grid line
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "engine.hpp"
#include "params.hpp"

namespace {

constexpr double kSr = 48000, kBpm = 140;
const double kSamplesPerBeat = kSr * 60.0 / kBpm;
constexpr double kStep = 0.25;  // 1/16 in beats
int failures = 0;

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

struct Chord {
    std::vector<int> keys;  // in the order they arrive
    double on, off;         // beats
};

std::vector<float> play(wr::ParamStore& st, const std::vector<Chord>& chords, double beats) {
    struct Ev { size_t at; int key; bool on; };
    std::vector<Ev> evs;
    for (auto& c : chords)
        for (int k : c.keys) {
            evs.push_back({size_t(c.on * kSamplesPerBeat), k, true});  // whole samples, as a host sends them
            evs.push_back({size_t(c.off * kSamplesPerBeat), k, false});
        }
    std::stable_sort(evs.begin(), evs.end(), [](const Ev& a, const Ev& b) { return a.at < b.at; });
    wr::Engine e(st);
    e.prepare(kSr, 256);
    std::vector<float> out(size_t(beats * kSamplesPerBeat)), l(256), r(256);
    size_t next = 0;
    for (size_t pos = 0; pos < out.size(); pos += 256) {
        uint32_t n = uint32_t(std::min<size_t>(256, out.size() - pos));
        wr::Transport t;
        t.bpm = kBpm;
        t.playing = t.hasBeats = true;
        t.beatPos = double(pos) / kSamplesPerBeat;
        e.beginBlock(t, n);
        uint32_t at = 0;
        for (; next < evs.size() && evs[next].at < pos + n; ++next) {
            uint32_t off = uint32_t(evs[next].at - pos);
            if (off > at) e.render(at, off - at), at = off;
            if (evs[next].on) e.noteOn(evs[next].key, 0, 0.9f, -1);
            else e.noteOff(evs[next].key, 0, -1);
        }
        if (at < n) e.render(at, n - at);
        e.endBlock(l.data(), r.data(), n);
        for (uint32_t i = 0; i < n; ++i) out[pos + i] = l[i];
    }
    return out;
}

// The note sounding in the first part of the arp step that starts at `beat` (a sine, so zero crossings
// give its pitch), and that part's peak.
int stepKey(const std::vector<float>& x, double beat, float* peak) {
    size_t a = size_t((beat + 0.05 * kStep) * kSamplesPerBeat), b = size_t((beat + 0.45 * kStep) * kSamplesPerBeat);
    size_t first = 0, last = 0;
    int crossings = 0;
    *peak = 0;
    for (size_t i = a + 1; i < b && i < x.size(); ++i) {
        *peak = std::max(*peak, std::fabs(x[i]));
        if (x[i - 1] < 0 && x[i] >= 0) {
            if (!crossings++) first = i;
            last = i;
        }
    }
    if (crossings < 3) return -1;
    double hz = double(crossings - 1) * kSr / double(last - first);
    return int(std::lround(69 + 12 * std::log2(hz / 440.0)));
}

std::string noteName(int key) {
    static const char* names[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    return key < 0 ? "-" : names[key % 12] + std::to_string(key / 12 - 1);
}

}  // namespace

int main() {
    wr::ParamStore st;
    st.resetToDefaults();
    setText(st, "oscA.type", "Sine");
    for (const char* k : {"modern.double", "modern.width", "modern.sub", "modern.space", "modern.glue", "modern.air"})
        setText(st, k, "0%");
    setText(st, "filter.type", "Off");
    setText(st, "voice.drift", "0%");
    setText(st, "ampEnv.release", "1 ms");
    setText(st, "arp.on", "On");
    setText(st, "arp.sync", "On");
    setText(st, "arp.retrig", "On");
    setText(st, "arp.mode", "Up");
    setText(st, "arp.div", "1/16");
    setText(st, "arp.octaves", "1");
    setText(st, "arp.gate", "50%");

    // beat 0 is sample 0 exactly; beat 4 is 82285.7 samples, so that chord arrives 0.7 samples early
    std::vector<Chord> chords = {{{57, 60, 64}, 0.0, 0.95}, {{53, 57, 60}, 4.0, 4.95}};
    std::vector<float> x = play(st, chords, 6.0);
    for (auto& c : chords) {
        std::string want, got;
        float peaks[4];
        bool ok = true;
        for (int s = 0; s < 4; ++s) {
            int expect = c.keys[size_t(s) % c.keys.size()];
            int key = stepKey(x, c.on + s * kStep, &peaks[s]);
            ok = ok && key == expect;
            want += (s ? " " : "") + noteName(expect);
            got += (s ? " " : "") + noteName(key);
        }
        // a second step straight after the first would stack two notes in it
        bool alone = peaks[0] < 1.4f * peaks[1];
        if (!ok || !alone) ++failures;
        std::printf("%s  chord at beat %.0f plays %s%s\n", ok && alone ? "PASS" : "FAIL", c.on, want.c_str(),
                    ok && alone ? "" : (" (got " + got + (alone ? "" : ", the first step stacked") + ")").c_str());
    }
    std::printf("%d failures\n", failures);
    return failures ? 1 : 0;
}
