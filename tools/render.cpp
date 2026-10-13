// wr-render: drives the plugin through its CLAP interface (in-process) and renders presets to WAV
// with a test pattern that suits each category, printing level/CPU metrics. Used for sound design
// and as a smoke test: any NaN, silence or clipping shows up in the table.
//
//   wr-render --all --out DIR            every factory preset
//   wr-render --preset "Name" --out DIR  one preset (--pattern lead|bass|pad|keys|brass|pluck|arp|drum|fx|sfx|note)
//   --set key=text                       override a parameter (e.g. --set era.amount=100%)
//   --key 69                             the note the "note" pattern holds (two bars)
//   --calibrate                          print the master volume that puts each preset on its category's level
//   --bpm 120 --bars 4 --sr 48000 --block 256
#include <clap/clap.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "entry_impl.hpp"
#include "presets.hpp"

namespace {

struct Note {
    double start, length;  // beats
    int key;
    float velocity;
};

// Four bars of A minor - F - C - G.
const int kRoots[4] = {45, 41, 48, 43};                                     // A2 F2 C3 G2
const int kChords[4][4] = {{57, 60, 64, 69}, {57, 60, 65, 69}, {55, 60, 64, 67}, {55, 59, 62, 67}};
int gKey = 69;  // --key, for the "note" pattern

std::vector<Note> pattern(const std::string& kind, int bars) {
    std::vector<Note> notes;
    if (kind == "note") {
        notes.push_back({0, std::min(8.0, bars * 4.0 - 0.5), gKey, 0.9f});
        return notes;
    }
    for (int bar = 0; bar < bars; ++bar) {
        int b = bar % 4;
        double t0 = bar * 4.0;
        if (kind == "pad") {
            for (int k : kChords[b]) notes.push_back({t0, 3.9, k, 0.8f});
        } else if (kind == "keys") {
            for (int beat = 0; beat < 4; beat += 2)
                for (int k : kChords[b]) notes.push_back({t0 + beat, 1.8, k, 0.75f});
        } else if (kind == "brass") {  // a stab on the one and a push on the and of two
            for (int k : kChords[b]) notes.push_back({t0, 0.75, k, 0.9f});
            for (int k : kChords[b]) notes.push_back({t0 + 1.5, 1.5, k, 0.85f});
        } else if (kind == "bass") {  // driving eighths, an octave jump on the off-beats of beat four
            for (int e = 0; e < 8; ++e)
                notes.push_back({t0 + e * 0.5, 0.4, kRoots[b] + (e == 7 ? 12 : 0), e % 2 ? 0.75f : 0.9f});
        } else if (kind == "pluck") {
            const int order[8] = {0, 1, 2, 3, 2, 1, 3, 1};
            for (int st = 0; st < 16; ++st) notes.push_back({t0 + st * 0.25, 0.2, kChords[b][order[st % 8]] + 12, 0.85f});
        } else if (kind == "arp") {  // held chords: the preset's own arpeggiator or tracker plays them
            for (int k : kChords[b]) notes.push_back({t0, 3.95, k, 0.85f});
        } else if (kind == "drum") {  // the sound alone, on quarters with an accent on the backbeat
            for (int beat = 0; beat < 4; ++beat) notes.push_back({t0 + beat, 0.25, 60, beat % 2 ? 0.95f : 0.8f});
        } else if (kind == "sfx") {  // a short effect twice a bar
            notes.push_back({t0, 0.5, 72, 0.9f});
            notes.push_back({t0 + 2, 0.5, 67, 0.9f});
        } else if (kind == "fx") {
            if (bar == 0) notes.push_back({0, bars * 4.0 - 0.5, 60, 0.9f});
        } else {  // lead: a hook in A minor scale degrees from each chord's root, so it stays in key
            const int scale[7] = {69, 71, 72, 74, 76, 77, 79};  // A4..G5
            const int rootDegree[4] = {0, 5, 2, 6};              // Am F C G
            const int hook[8] = {0, 2, 4, 2, 0, 4, 3, 1};
            const double len[8] = {0.75, 0.75, 0.5, 0.5, 0.75, 0.75, 0.5, 0.5};
            double t = t0;
            for (int i = 0; i < 8; ++i) {
                int d = rootDegree[b] + hook[i] - (rootDegree[b] >= 5 ? 7 : 0);
                int key = scale[((d % 7) + 7) % 7] + 12 * (d >= 0 ? d / 7 : -((6 - d) / 7)) - 12;
                notes.push_back({t, len[i] * 0.95, key, 0.9f});
                t += len[i];
            }
        }
    }
    return notes;
}

std::string patternFor(const std::string& category) {
    if (category == "Pad") return "pad";
    if (category == "Bass") return "bass";
    if (category == "Keys") return "keys";
    if (category == "Brass") return "brass";
    if (category == "Pluck") return "pluck";
    if (category == "Arp") return "arp";
    if (category == "Drums") return "drum";
    if (category == "FX") return "sfx";
    return "lead";
}

// The level each category is calibrated to (integrated LUFS of its test pattern), so browsing presets
// doesn't jump in loudness.
double targetLufs(const std::string& category) {
    if (category == "Drums") return -22;  // single hits on quarters: their peaks set the limit first
    if (category == "FX") return -20;
    if (category == "Bass" || category == "Arp") return -18;
    if (category == "Pluck") return -19;
    return -16;
}

// BS.1770 integrated loudness: K-weighting (libebur128's filter formulas, any rate), 400 ms blocks with
// 75% overlap, absolute gate -70 LUFS, relative gate -10 LU.
double integratedLufs(const std::vector<float>& L, const std::vector<float>& R, int sr) {
    struct Biquad {
        double b0, b1, b2, a1, a2, z1 = 0, z2 = 0;
        double tick(double x) {
            double y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            return y;
        }
    };
    auto shelf = [&] {
        double f0 = 1681.974450955533, G = 3.999843853973347, Q = 0.7071752369554196;
        double K = std::tan(M_PI * f0 / sr), Vh = std::pow(10.0, G / 20.0), Vb = std::pow(Vh, 0.4996667741545416);
        double a0 = 1.0 + K / Q + K * K;
        return Biquad{(Vh + Vb * K / Q + K * K) / a0, 2.0 * (K * K - Vh) / a0, (Vh - Vb * K / Q + K * K) / a0,
                      2.0 * (K * K - 1.0) / a0, (1.0 - K / Q + K * K) / a0};
    };
    auto highpass = [&] {
        double f0 = 38.13547087602444, Q = 0.5003270373238773;
        double K = std::tan(M_PI * f0 / sr);
        double a0 = 1.0 + K / Q + K * K;
        return Biquad{1.0, -2.0, 1.0, 2.0 * (K * K - 1.0) / a0, (1.0 - K / Q + K * K) / a0};
    };
    Biquad s1[2] = {shelf(), shelf()}, s2[2] = {highpass(), highpass()};
    const size_t n = L.size(), hop = size_t(sr / 10);
    std::vector<double> power(n / hop + 1, 0.0);  // mean square per 100 ms
    for (size_t i = 0; i < n; ++i) {
        double l = s2[0].tick(s1[0].tick(L[i])), r = s2[1].tick(s1[1].tick(R[i]));
        power[i / hop] += l * l + r * r;
    }
    std::vector<double> blocks;
    for (size_t b = 0; b + 4 <= n / hop; ++b) blocks.push_back((power[b] + power[b + 1] + power[b + 2] + power[b + 3]) / (4.0 * hop));
    auto lufs = [](double ms) { return -0.691 + 10.0 * std::log10(std::max(ms, 1e-12)); };
    double sum = 0;
    int count = 0;
    for (double z : blocks)
        if (lufs(z) > -70) sum += z, ++count;
    if (!count) return -120;
    double rel = lufs(sum / count) - 10.0;
    sum = 0, count = 0;
    for (double z : blocks)
        if (lufs(z) > -70 && lufs(z) > rel) sum += z, ++count;
    return count ? lufs(sum / count) : -120;
}

void writeWav(const std::string& path, const std::vector<float>& L, const std::vector<float>& R, int sr) {
    std::ofstream f(path, std::ios::binary);
    auto u32 = [&](uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };
    auto u16 = [&](uint16_t v) { f.write(reinterpret_cast<const char*>(&v), 2); };
    uint32_t frames = uint32_t(L.size()), bytes = frames * 2 * 4;
    f.write("RIFF", 4);
    u32(36 + bytes);
    f.write("WAVEfmt ", 8);
    u32(16);
    u16(3);  // IEEE float
    u16(2);
    u32(uint32_t(sr));
    u32(uint32_t(sr) * 8);
    u16(8);
    u16(32);
    f.write("data", 4);
    u32(bytes);
    for (uint32_t i = 0; i < frames; ++i) {
        f.write(reinterpret_cast<const char*>(&L[i]), 4);
        f.write(reinterpret_cast<const char*>(&R[i]), 4);
    }
}

struct EventList {
    std::vector<clap_event_note> events;
    clap_input_events in{this, [](const clap_input_events* l) {
                             return uint32_t(static_cast<const EventList*>(l->ctx)->events.size());
                         },
                         [](const clap_input_events* l, uint32_t i) -> const clap_event_header* {
                             return &static_cast<const EventList*>(l->ctx)->events[i].header;
                         }};
};

clap_output_events gOut{nullptr, [](const clap_output_events*, const clap_event_header*) { return true; }};

const clap_host gHost{CLAP_VERSION_INIT, nullptr, "wr-render", "Wavelength", "https://wavelength.run", WR_VERSION,
                      [](const clap_host*, const char*) -> const void* { return nullptr; },
                      [](const clap_host*) {}, [](const clap_host*) {}, [](const clap_host*) {}};

struct Result {
    double peakDb, rmsDb, dc, correlation, cpuRealtime, tailDb, lufs, balanceDb;
    int nans;
};

Result renderPreset(const wr::Preset& preset, const std::string& kind, double bpm, int bars, int sr, int block,
                    const std::string& wavPath) {
    auto* factory = static_cast<const clap_plugin_factory*>(wr_entry_get_factory(CLAP_PLUGIN_FACTORY_ID));
    const clap_plugin* plugin = factory->create_plugin(factory, &gHost, WR_PLUGIN_ID);
    plugin->init(plugin);
    auto* state = static_cast<const clap_plugin_state*>(plugin->get_extension(plugin, CLAP_EXT_STATE));
    std::string json = wr::presetToJson(preset, false);
    struct Reader { const std::string* s; size_t pos; } reader{&json, 0};
    clap_istream is{&reader, [](const clap_istream* st, void* buf, uint64_t size) -> int64_t {
                        auto* r = static_cast<Reader*>(st->ctx);
                        size_t n = std::min<size_t>(size, r->s->size() - r->pos);
                        std::memcpy(buf, r->s->data() + r->pos, n);
                        r->pos += n;
                        return int64_t(n);
                    }};
    state->load(plugin, &is);
    plugin->activate(plugin, sr, 1, uint32_t(block));
    plugin->start_processing(plugin);

    auto notes = pattern(kind, bars);
    const double samplesPerBeat = sr * 60.0 / bpm;
    const double musicSec = bars * 4 * 60.0 / bpm;
    const int64_t total = int64_t((musicSec + 3.0) * sr);
    std::vector<float> L(static_cast<size_t>(total)), R(static_cast<size_t>(total));

    struct Ev { int64_t time; bool on; int key; float vel; };
    std::vector<Ev> evs;
    for (auto& n : notes) {
        evs.push_back({int64_t(n.start * samplesPerBeat), true, n.key, n.velocity});
        evs.push_back({int64_t((n.start + n.length) * samplesPerBeat), false, n.key, 0});
    }
    std::stable_sort(evs.begin(), evs.end(), [](const Ev& a, const Ev& b) {
        return a.time != b.time ? a.time < b.time : (!a.on && b.on);  // offs before ons
    });

    std::vector<float> bufL(static_cast<size_t>(block)), bufR(static_cast<size_t>(block));
    float* chans[2] = {bufL.data(), bufR.data()};
    size_t evIndex = 0;
    auto t0 = std::chrono::steady_clock::now();
    for (int64_t pos = 0; pos < total; pos += block) {
        uint32_t frames = uint32_t(std::min<int64_t>(block, total - pos));
        EventList list;
        while (evIndex < evs.size() && evs[evIndex].time < pos + frames) {
            auto& e = evs[evIndex++];
            clap_event_note n{};
            n.header = {sizeof n, uint32_t(std::max<int64_t>(0, e.time - pos)), CLAP_CORE_EVENT_SPACE_ID,
                        uint16_t(e.on ? CLAP_EVENT_NOTE_ON : CLAP_EVENT_NOTE_OFF), 0};
            n.note_id = -1;
            n.port_index = 0;
            n.channel = 0;
            n.key = int16_t(e.key);
            n.velocity = e.vel;
            list.events.push_back(n);
        }
        clap_event_transport transport{};
        transport.header = {sizeof transport, 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_TRANSPORT, 0};
        transport.flags = CLAP_TRANSPORT_HAS_TEMPO | CLAP_TRANSPORT_HAS_BEATS_TIMELINE | CLAP_TRANSPORT_IS_PLAYING;
        transport.tempo = bpm;
        transport.song_pos_beats = clap_beattime(double(pos) / samplesPerBeat * double(CLAP_BEATTIME_FACTOR));
        clap_audio_buffer out{};
        out.data32 = chans;
        out.channel_count = 2;
        clap_process proc{};
        proc.steady_time = pos;
        proc.frames_count = frames;
        proc.transport = &transport;
        proc.audio_outputs = &out;
        proc.audio_outputs_count = 1;
        proc.in_events = &list.in;
        proc.out_events = &gOut;
        plugin->process(plugin, &proc);
        std::copy(bufL.begin(), bufL.begin() + frames, L.begin() + pos);
        std::copy(bufR.begin(), bufR.begin() + frames, R.begin() + pos);
    }
    double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    plugin->stop_processing(plugin);
    plugin->deactivate(plugin);
    plugin->destroy(plugin);

    Result r{};
    double peak = 0, sum = 0, sumL = 0, sumR = 0, sumLR = 0, sumL2 = 0, sumR2 = 0, tail = 0;
    int64_t musicEnd = int64_t(musicSec * sr);
    for (int64_t i = 0; i < total; ++i) {
        float l = L[size_t(i)], rr = R[size_t(i)];
        if (!std::isfinite(l) || !std::isfinite(rr)) {
            ++r.nans;
            continue;
        }
        peak = std::max(peak, double(std::max(std::fabs(l), std::fabs(rr))));
        if (i < musicEnd) {
            sum += 0.5 * (l * l + rr * rr);
            sumL += l;
            sumR += rr;
            sumLR += l * rr;
            sumL2 += l * l;
            sumR2 += rr * rr;
        } else if (i > total - sr / 2) {
            tail = std::max(tail, double(std::max(std::fabs(l), std::fabs(rr))));
        }
    }
    r.peakDb = 20 * std::log10(std::max(peak, 1e-9));
    r.rmsDb = 10 * std::log10(std::max(sum / double(musicEnd), 1e-18));
    r.dc = (sumL + sumR) / (2.0 * double(musicEnd));
    r.correlation = sumLR / std::sqrt(std::max(sumL2 * sumR2, 1e-30));
    r.cpuRealtime = elapsed / (double(total) / sr);
    r.tailDb = 20 * std::log10(std::max(tail, 1e-9));
    r.lufs = integratedLufs(L, R, sr);
    r.balanceDb = 10 * std::log10(std::max(sumL2, 1e-18) / std::max(sumR2, 1e-18));
    if (!wavPath.empty()) writeWav(wavPath, L, R, sr);
    return r;
}

std::string slug(const std::string& s) {
    std::string out;
    for (char c : s) out += std::isalnum(static_cast<unsigned char>(c)) ? char(std::tolower(c)) : '-';
    return out;
}

}  // namespace

int main(int argc, char** argv) {
    std::string presetName, kindOverride, outDir = ".";
    bool all = false, calibrate = false, init = false, wavs = true;
    double bpm = 120;
    int bars = 4, sr = 48000, block = 256;
    std::vector<std::pair<std::string, std::string>> sets;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : ""; };
        if (a == "--all") all = true;
        else if (a == "--init") init = true;
        else if (a == "--calibrate") calibrate = true;
        else if (a == "--no-wav") wavs = false;
        else if (a == "--preset") presetName = next();
        else if (a == "--pattern") kindOverride = next();
        else if (a == "--key") gKey = std::stoi(next());
        else if (a == "--out") outDir = next();
        else if (a == "--bpm") bpm = std::stod(next());
        else if (a == "--bars") bars = std::stoi(next());
        else if (a == "--sr") sr = std::stoi(next());
        else if (a == "--block") block = std::stoi(next());
        else if (a == "--set") {
            std::string kv = next();
            auto eq = kv.find('=');
            if (eq != std::string::npos) sets.emplace_back(kv.substr(0, eq), kv.substr(eq + 1));
        } else {
            std::fprintf(stderr, "unknown argument %s\n", a.c_str());
            return 2;
        }
    }
    wr_entry_init("");
    std::filesystem::create_directories(outDir);
    std::vector<wr::Preset> presets = wr::factoryPresets();
    if (init) {
        presets.assign(1, wr::initPreset());
        presets[0].category = "Lead";
        all = true;
    }
    std::printf("%-26s %-6s %-6s %7s %7s %6s %6s %5s %7s %4s %7s\n", "preset", "cat", "patt", "LUFS", "peak", "corr", "bal",
                "cpu%", "tail dB", "nan", "rms");
    int failures = 0;
    for (size_t idx = 0; idx < presets.size(); ++idx) {
        wr::Preset p = presets[idx];
        if (!all && p.name != presetName) continue;
        for (auto& [key, text] : sets) {
            int pi = wr::paramIndexByKey(key);
            double v;
            if (pi < 0 || !wr::textToValue(wr::paramDefs()[pi], text, v)) {
                std::fprintf(stderr, "bad --set %s=%s\n", key.c_str(), text.c_str());
                return 2;
            }
            p.values.emplace_back(pi, v);
        }
        std::string kind = kindOverride.empty() ? patternFor(p.category) : kindOverride;
        if (kindOverride.empty() && p.name == "Neon Riser") kind = "fx";  // it rises over four bars
        std::string wav = wavs ? outDir + "/" + std::to_string(idx) + "-" + slug(p.name) + ".wav" : "";
        auto r = renderPreset(p, kind, bpm, bars, sr, block, wav);
        bool bad = r.nans > 0 || r.peakDb > -0.1 || r.rmsDb < -50;
        failures += bad;
        std::printf("%-26s %-6s %-6s %7.1f %7.1f %6.2f %+6.1f %5.1f %7.1f %4d %7.2f%s\n", p.name.substr(0, 26).c_str(),
                    p.category.substr(0, 6).c_str(), kind.substr(0, 6).c_str(), r.lufs, r.peakDb, r.correlation,
                    r.balanceDb, r.cpuRealtime * 100, r.tailDb, r.nans, r.rmsDb, bad ? "  <-- check" : "");
        if (calibrate) {
            int vi = wr::paramIndexByKey("master.volume");
            double vol = wr::paramDefs()[vi].def;
            for (auto& [i, v] : p.values)
                if (i == vi) vol = v;
            // the category's loudness, but never peaks above -2 dBFS (the output limiter would take them)
            double want = std::min(vol + targetLufs(p.category) - r.lufs, vol + (-2.0 - r.peakDb));
            std::printf("    calibrate {\"%s\", %.1f},\n", p.name.c_str(), std::round(want * 2) / 2);
        }
        std::fflush(stdout);
    }
    return failures ? 1 : 0;
}
