// CLAP glue: descriptor, factory, parameters, state, note/MIDI input, transport and the editor.
#include <clap/clap.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#if defined(__x86_64__) || defined(_M_X64)
#include <xmmintrin.h>
#endif

#include "engine.hpp"
#include "entry_impl.hpp"
#include "gui/editor.hpp"
#include "presets.hpp"

namespace wr {

namespace {

// Single-producer single-consumer ring: GUI edits (main thread) to the audio thread, which turns
// them into output events so the host records automation and stays in sync.
struct UiEvent {
    enum Type : uint8_t { Begin, Value, End } type;
    uint32_t index;
    double value;
};

// Notes from the editor's computer-keyboard piano.
struct UiNote {
    int16_t key;  // -1 = all notes off
    bool on;
    float velocity;
};

template <typename T, size_t N>
class SpscQueue {
public:
    bool push(const T& e) {
        size_t w = write.load(std::memory_order_relaxed);
        size_t next = (w + 1) % N;
        if (next == read.load(std::memory_order_acquire)) return false;
        items[w] = e;
        write.store(next, std::memory_order_release);
        return true;
    }
    bool pop(T& e) {
        size_t r = read.load(std::memory_order_relaxed);
        if (r == write.load(std::memory_order_acquire)) return false;
        e = items[r];
        read.store((r + 1) % N, std::memory_order_release);
        return true;
    }

private:
    std::array<T, N> items{};
    std::atomic<size_t> write{0}, read{0};
};

const char* const kFeatures[] = {CLAP_PLUGIN_FEATURE_INSTRUMENT, CLAP_PLUGIN_FEATURE_SYNTHESIZER,
                                 CLAP_PLUGIN_FEATURE_STEREO, nullptr};

const clap_plugin_descriptor kDescriptor = {
    CLAP_VERSION_INIT,
    WR_PLUGIN_ID,
    WR_PLUGIN_NAME,
    "Wavelength",
    "https://wavelength.run",
    "https://wavelength.run",
    "https://wavelength.run",
    WR_VERSION,
    "A retro synthesizer: NES, Game Boy, C64 SID, AY and FM sound chips and 80s analog and FM synths, with an Era "
    "knob from the hardware's own sound to a polished modern one.",
    kFeatures,
};

// Host-facing parameter names: module plus control, so flat host lists stay readable.
std::string hostName(const ParamDef& d) {
    std::string key = d.key, group = d.group, name = d.name;
    if (key.size() > 3 && key.compare(key.size() - 3, 3, ".on") == 0) return group + " On";
    if (group == "Macros" || group == name) return name;
    if (group == "Matrix") return "Mod " + key.substr(3, key.find('.') - 3) + " " + name;
    if (group == "Amp Env" || group == "Filter Env" || group == "Mod Env") return group + " " + name;
    return group + " " + name;
}

std::string jsonString(const std::string& s) { return "\"" + jsonEscape(s) + "\""; }

// A factory preset's index from its preset-discovery load key: its name (or, from hosts that indexed
// a build before 0.1.0, its position).
int factoryPresetIndex(const char* loadKey) {
    auto& presets = factoryPresets();
    for (size_t i = 0; i < presets.size(); ++i)
        if (presets[i].name == loadKey) return int(i);
    char* end = nullptr;
    long index = std::strtol(loadKey, &end, 10);
    if (end != loadKey && !*end && index >= 0 && index < long(presets.size())) return int(index);
    return -1;
}

// Flush denormals to zero on the audio thread for the duration of a process call: decaying filter
// and reverb tails otherwise cost a fortune on x86.
struct DenormalGuard {
#if defined(__x86_64__) || defined(_M_X64)
    unsigned int saved = _mm_getcsr();
    DenormalGuard() { _mm_setcsr(saved | 0x8040); }  // FTZ | DAZ
    ~DenormalGuard() { _mm_setcsr(saved); }
#elif defined(__aarch64__) && !defined(_MSC_VER)
    uint64_t saved = 0;
    DenormalGuard() {
        asm volatile("mrs %0, fpcr" : "=r"(saved));
        asm volatile("msr fpcr, %0" ::"r"(saved | (uint64_t(1) << 24)));  // FZ
    }
    ~DenormalGuard() { asm volatile("msr fpcr, %0" ::"r"(saved)); }
#endif
};

}  // namespace

class Plugin : public EditorController {
public:
    explicit Plugin(const clap_host* h) : host(h) {
        // clap-wrapper's standalone app names itself this way; only there does the editor play notes
        // from the computer keyboard (in a DAW the keyboard belongs to the host)
        standalone = h->name && std::strstr(h->name, "Standalone") != nullptr;
        plugin.desc = &kDescriptor;
        plugin.plugin_data = this;
        plugin.init = [](const clap_plugin* p) { return self(p)->init(); };
        plugin.destroy = [](const clap_plugin* p) { delete self(p); };
        plugin.activate = [](const clap_plugin* p, double sr, uint32_t minF, uint32_t maxF) {
            return self(p)->activate(sr, maxF);
        };
        plugin.deactivate = [](const clap_plugin* p) { self(p)->active = false; };
        plugin.start_processing = [](const clap_plugin*) { return true; };
        plugin.stop_processing = [](const clap_plugin*) {};
        plugin.reset = [](const clap_plugin* p) {
            if (self(p)->engine) self(p)->engine->reset();
        };
        plugin.process = [](const clap_plugin* p, const clap_process* proc) { return self(p)->process(proc); };
        plugin.get_extension = [](const clap_plugin* p, const char* id) { return self(p)->extension(id); };
        plugin.on_main_thread = [](const clap_plugin*) {};
    }

    clap_plugin plugin{};

    // EditorController ------------------------------------------------------------------------

    std::string paramsJson() override { return wr::paramsJson(&store); }

    void beginEdit(uint32_t id) override {
        int idx = paramIndex(id);
        if (idx < 0) return;
        uiQueue.push({UiEvent::Begin, uint32_t(idx), store.get(idx)});
        requestFlush();
    }

    std::string setParam(uint32_t id, double value) override {
        int idx = paramIndex(id);
        if (idx < 0) return {};
        auto& d = paramDefs()[idx];
        value = clampValue(d, value);
        store.set(idx, value);
        if (idx < int(uiSent.size())) uiSent[idx] = value;  // the page already shows it: don't echo it back
        uiQueue.push({UiEvent::Value, uint32_t(idx), value});
        requestFlush();
        return valueText(d, value);
    }

    void endEdit(uint32_t id) override {
        int idx = paramIndex(id);
        if (idx < 0) return;
        uiQueue.push({UiEvent::End, uint32_t(idx), store.get(idx)});
        requestFlush();
        markDirty();
    }

    std::string pollJson() override {
        auto& defs = paramDefs();
        if (uiSent.size() != defs.size()) uiSent.assign(defs.size(), std::nan(""));
        std::string changes;
        char num[48];
        for (size_t i = 0; i < defs.size(); ++i) {
            double v = store.get(int(i));
            if (v == uiSent[i]) continue;
            uiSent[i] = v;
            std::snprintf(num, sizeof num, "%.17g", v);
            cDecimal(num);
            if (!changes.empty()) changes += ",";
            changes += "{\"id\":" + std::to_string(defs[i].id) + ",\"value\":" + num + ",\"text\":" +
                       jsonString(valueText(defs[i], v)) + "}";
        }
        float ml = 0, mr = 0, gr = 0;
        int seqStep = -1, voices = 0;
        if (engine && active) {
            ml = engine->meterL.exchange(0, std::memory_order_relaxed);
            mr = engine->meterR.exchange(0, std::memory_order_relaxed);
            gr = engine->limiterDb.exchange(0, std::memory_order_relaxed);
            seqStep = engine->seqStep.load(std::memory_order_relaxed);
            voices = engine->voiceCount.load(std::memory_order_relaxed);
        }
        std::string macros;
        for (int i = 0; i < kMacros; ++i) macros += (i ? "," : "") + jsonString(macroNames[i]);
        // one number at a time: cDecimal turns every comma into a dot, the JSON's own commas too
        auto fixed = [&](float v, int digits) {
            std::snprintf(num, sizeof num, "%.*f", digits, std::isfinite(v) ? double(v) : 0.0);
            cDecimal(num);
            return std::string(num);
        };
        std::string meter = "{\"l\":" + fixed(ml, 4) + ",\"r\":" + fixed(mr, 4) + ",\"limit\":" + fixed(gr, 2) + "}";
        return "{\"changes\":[" + changes + "],\"presetsGen\":" + std::to_string(presetsGen) +
               ",\"preset\":{\"index\":" + std::to_string(presetIndex) +
               ",\"name\":" + jsonString(presetName) + ",\"category\":" + jsonString(presetCategory) +
               ",\"dirty\":" + (isDirty() ? "true" : "false") + "},\"macroNames\":[" + macros + "],\"meter\":" + meter +
               ",\"seqStep\":" + std::to_string(seqStep) + ",\"voices\":" + std::to_string(voices) + "}";
    }

    std::string presetsJson() override {
        refreshPresets();
        std::string out = "[";
        for (size_t i = 0; i < presets.size(); ++i) {
            if (i) out += ",";
            out += "{\"index\":" + std::to_string(i) + ",\"name\":" + jsonString(presets[i].name) +
                   ",\"category\":" + jsonString(presets[i].category) +
                   ",\"factory\":" + (presets[i].factory ? "true" : "false") + "}";
        }
        return out + "]";
    }

    bool loadPreset(int index) override {
        if (presets.empty()) refreshPresets();
        if (index < 0 || index >= int(presets.size())) return false;
        applyPresetNow(presets[index], index);
        return true;
    }

    bool initPreset() override {
        applyPresetNow(initPreset_, 0);
        return true;
    }

    std::string savePreset(const std::string& name, const std::string& category) override {
        std::string n = name.empty() ? presetName : name;
        Preset p = capturePreset(store, n, category.empty() ? "User" : category, macroNames);
        std::string error;
        if (!saveUserPreset(p, &error)) return "{\"ok\":false,\"error\":" + jsonString(error) + "}";
        refreshPresets();
        int index = -1;
        for (size_t i = 0; i < presets.size(); ++i)
            if (!presets[i].factory && presets[i].path == p.path) index = int(i);
        presetIndex = index;
        presetName = p.name;
        presetCategory = p.category;
        snapshotForDirty();
        markDirty();
        return "{\"ok\":true,\"index\":" + std::to_string(index) + "}";
    }

    std::string infoJson() override {
        return std::string("{\"standalone\":") + (standalone ? "true" : "false") + ",\"name\":" +
               jsonString(WR_PLUGIN_NAME) + ",\"version\":" + jsonString(WR_VERSION) + "}";
    }

    void noteOn(int key, float velocity) override { queueNote({int16_t(key), true, velocity}); }
    void noteOff(int key) override { queueNote({int16_t(key), false, 0}); }
    void allNotesOff() override { queueNote({-1, false, 0}); }

    void queueNote(UiNote n) {
        if (n.key > 127 || (n.key < 0 && n.on)) return;
        n.velocity = std::clamp(n.velocity, 0.0f, 1.0f);
        noteQueue.push(n);
        if (host->request_process) host->request_process(host);  // wake a sleeping plugin
    }

    void setMacroName(int index, const std::string& name) override {
        if (index < 0 || index >= kMacros) return;
        macroNames[index] = clipUtf8(name, kMacroNameChars);
        markDirty();
    }

private:
    static Plugin* self(const clap_plugin* p) { return static_cast<Plugin*>(p->plugin_data); }

    bool init() {
        hostParams = static_cast<const clap_host_params*>(host->get_extension(host, CLAP_EXT_PARAMS));
        hostState = static_cast<const clap_host_state*>(host->get_extension(host, CLAP_EXT_STATE));
        hostPresetLoad = static_cast<const clap_host_preset_load*>(host->get_extension(host, CLAP_EXT_PRESET_LOAD));
        if (!hostPresetLoad)
            hostPresetLoad =
                static_cast<const clap_host_preset_load*>(host->get_extension(host, CLAP_EXT_PRESET_LOAD_COMPAT));
        refreshPresets();
        // a new instance is the Init patch: every parameter at its default, as hosts expect
        presetIndex = 0;
        snapshotForDirty();
        return true;
    }

    bool activate(double sr, uint32_t maxFrames) {
        sampleRate = sr;
        if (!engine) engine = std::make_unique<Engine>(store);
        engine->prepare(sr, std::max<uint32_t>(maxFrames, 1));
        active = true;
        return true;
    }

    void requestFlush() {
        if (hostParams && hostParams->request_flush) hostParams->request_flush(host);
    }
    void markDirty() {
        if (hostState && hostState->mark_dirty) hostState->mark_dirty(host);
    }

    // Rereads the user folder (another instance may have saved). The loaded preset keeps its place by
    // identity (a factory name or a user file), and presetsGen tells the page to fetch the list again.
    void refreshPresets() {
        std::string current;
        if (presetIndex >= 0 && presetIndex < int(presets.size()))
            current = presets[presetIndex].factory ? "factory:" + presets[presetIndex].name : presets[presetIndex].path;
        std::vector<Preset> list = factoryPresets();
        for (auto& p : loadUserPresets()) list.push_back(std::move(p));
        bool changed = list.size() != presets.size();
        for (size_t i = 0; !changed && i < list.size(); ++i)
            changed = list[i].name != presets[i].name || list[i].path != presets[i].path;
        presets = std::move(list);
        if (changed) ++presetsGen;
        if (!current.empty()) {
            presetIndex = -1;
            for (size_t i = 0; i < presets.size(); ++i)
                if ((presets[i].factory ? "factory:" + presets[i].name : presets[i].path) == current) presetIndex = int(i);
        } else if (presetIndex >= int(presets.size())) {
            presetIndex = -1;
        }
    }

    void applyPresetNow(const Preset& p, int index) {
        applyPreset(p, store);
        presetIndex = index;
        presetName = p.name;
        presetCategory = p.category;
        macroNames = p.macroNames;
        snapshotForDirty();
        if (engine) engine->paramsChanged();
        if (hostParams && hostParams->rescan) hostParams->rescan(host, CLAP_PARAM_RESCAN_VALUES | CLAP_PARAM_RESCAN_TEXT);
        markDirty();
    }

    void snapshotForDirty() {
        auto& defs = paramDefs();
        loadedValues.resize(defs.size());
        for (size_t i = 0; i < defs.size(); ++i) loadedValues[i] = store.get(int(i));
        loadedMacroNames = macroNames;
    }

    bool isDirty() const {
        if (macroNames != loadedMacroNames) return true;
        for (size_t i = 0; i < loadedValues.size(); ++i)
            if (std::fabs(store.get(int(i)) - loadedValues[i]) > 1e-9) return true;
        return false;
    }

    // Events -----------------------------------------------------------------------------------

    void applyParamEvent(const clap_event_param_value* ev) {
        int idx = ev->cookie ? int(reinterpret_cast<intptr_t>(ev->cookie)) - 1 : paramIndex(ev->param_id);
        if (idx < 0 || idx >= int(paramCount())) return;
        store.set(idx, clampValue(paramDefs()[idx], ev->value));
        if (engine) engine->paramsChanged();
    }

    void handleEvent(const clap_event_header* hdr) {
        if (hdr->space_id != CLAP_CORE_EVENT_SPACE_ID) return;
        switch (hdr->type) {
            case CLAP_EVENT_NOTE_ON: {
                auto* ev = reinterpret_cast<const clap_event_note*>(hdr);
                if (ev->key >= 0) engine->noteOn(ev->key, ev->channel, float(ev->velocity), ev->note_id);
                break;
            }
            case CLAP_EVENT_NOTE_OFF: {
                auto* ev = reinterpret_cast<const clap_event_note*>(hdr);
                if (ev->key >= 0) engine->noteOff(ev->key, ev->channel, ev->note_id);
                else engine->allNotesOff();
                break;
            }
            case CLAP_EVENT_NOTE_CHOKE: {
                auto* ev = reinterpret_cast<const clap_event_note*>(hdr);
                engine->choke(ev->key, ev->channel);
                break;
            }
            case CLAP_EVENT_NOTE_EXPRESSION: {
                auto* ev = reinterpret_cast<const clap_event_note_expression*>(hdr);
                if (ev->expression_id == CLAP_NOTE_EXPRESSION_PRESSURE && ev->key >= 0)
                    engine->setPolyPressure(ev->key, float(ev->value));
                break;
            }
            case CLAP_EVENT_PARAM_VALUE: applyParamEvent(reinterpret_cast<const clap_event_param_value*>(hdr)); break;
            case CLAP_EVENT_MIDI: handleMidi(reinterpret_cast<const clap_event_midi*>(hdr)->data); break;
            default: break;
        }
    }

    void handleMidi(const uint8_t* d) {
        int status = d[0] & 0xF0, channel = d[0] & 0x0F;
        switch (status) {
            case 0x90:
                if (d[2] > 0) engine->noteOn(d[1], channel, float(d[2]) / 127.0f, -1);
                else engine->noteOff(d[1], channel, -1);
                break;
            case 0x80: engine->noteOff(d[1], channel, -1); break;
            case 0xA0: engine->setPolyPressure(d[1], float(d[2]) / 127.0f); break;
            case 0xB0:
                if (d[1] == 1) engine->setModWheel(float(d[2]) / 127.0f);
                else if (d[1] == 64) engine->setSustain(d[2] >= 64);
                else if (d[1] == 120 || d[1] == 123) engine->allNotesOff();
                break;
            case 0xD0: engine->setChannelPressure(float(d[1]) / 127.0f); break;
            case 0xE0: {
                int value = (d[2] << 7) | d[1];
                engine->setPitchBend(float(value - 8192) / 8192.0f);
                break;
            }
            default: break;
        }
    }

    // GUI edits become gesture/value events for the host.
    void drainUiQueue(const clap_output_events* out) {
        UiEvent e;
        bool any = false;
        while (uiQueue.pop(e)) {
            any = true;
            if (!out) continue;
            auto& d = paramDefs()[e.index];
            if (e.type == UiEvent::Value) {
                clap_event_param_value ev{};
                ev.header = {sizeof ev, 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, 0};
                ev.param_id = d.id;
                ev.cookie = reinterpret_cast<void*>(intptr_t(e.index) + 1);
                ev.note_id = -1;
                ev.port_index = -1;
                ev.channel = -1;
                ev.key = -1;
                ev.value = e.value;
                out->try_push(out, &ev.header);
            } else {
                clap_event_param_gesture ev{};
                ev.header = {sizeof ev, 0, CLAP_CORE_EVENT_SPACE_ID,
                             uint16_t(e.type == UiEvent::Begin ? CLAP_EVENT_PARAM_GESTURE_BEGIN
                                                               : CLAP_EVENT_PARAM_GESTURE_END),
                             0};
                ev.param_id = d.id;
                out->try_push(out, &ev.header);
            }
        }
        if (any && engine) engine->paramsChanged();
    }

    clap_process_status process(const clap_process* proc) {
        DenormalGuard denormals;
        drainUiQueue(proc->out_events);
        if (!engine || proc->audio_outputs_count < 1 || proc->audio_outputs[0].channel_count < 2)
            return CLAP_PROCESS_ERROR;

        Transport t;
        if (auto* tr = proc->transport) {
            if (tr->flags & CLAP_TRANSPORT_HAS_TEMPO) {
                t.bpm = tr->tempo;
                if (tr->tempo > 1.0) hostBpm.store(tr->tempo, std::memory_order_relaxed);
            }
            t.playing = (tr->flags & CLAP_TRANSPORT_IS_PLAYING) != 0;
            if (tr->flags & CLAP_TRANSPORT_HAS_BEATS_TIMELINE) {
                t.hasBeats = true;
                t.beatPos = double(tr->song_pos_beats) / double(CLAP_BEATTIME_FACTOR);
            }
        }
        const uint32_t frames = proc->frames_count;
        engine->beginBlock(t, frames);

        UiNote note;
        while (noteQueue.pop(note)) {
            if (note.key < 0) engine->allNotesOff();
            else if (note.on) engine->noteOn(note.key, 0, note.velocity, -1);
            else engine->noteOff(note.key, 0, -1);
        }

        const uint32_t count = proc->in_events->size(proc->in_events);
        uint32_t pos = 0;
        for (uint32_t i = 0; i < count; ++i) {
            auto* hdr = proc->in_events->get(proc->in_events, i);
            uint32_t time = std::min(hdr->time, frames);
            if (time > pos) {
                engine->render(pos, time - pos);
                pos = time;
            }
            handleEvent(hdr);
        }
        if (pos < frames) engine->render(pos, frames - pos);

        float* outL = proc->audio_outputs[0].data32[0];
        float* outR = proc->audio_outputs[0].data32[1];
        engine->endBlock(outL, outR, frames);
        return engine->isSleeping() ? CLAP_PROCESS_SLEEP : CLAP_PROCESS_CONTINUE;
    }

    // Extensions -------------------------------------------------------------------------------

    const void* extension(const char* id) {
        if (!std::strcmp(id, CLAP_EXT_AUDIO_PORTS)) return &audioPortsExt;
        if (!std::strcmp(id, CLAP_EXT_NOTE_PORTS)) return &notePortsExt;
        if (!std::strcmp(id, CLAP_EXT_PARAMS)) return &paramsExt;
        if (!std::strcmp(id, CLAP_EXT_STATE)) return &stateExt;
        if (!std::strcmp(id, CLAP_EXT_PRESET_LOAD) || !std::strcmp(id, CLAP_EXT_PRESET_LOAD_COMPAT)) return &presetLoadExt;
        if (!std::strcmp(id, CLAP_EXT_TAIL)) return &tailExt;
#if defined(__APPLE__) || defined(_WIN32)
        if (!std::strcmp(id, CLAP_EXT_GUI)) return &guiExt;
#endif
        return nullptr;
    }

    static const clap_plugin_audio_ports audioPortsExt;

    static const clap_plugin_note_ports notePortsExt;

    static const clap_plugin_params paramsExt;

    static const clap_plugin_state stateExt;
    static const clap_plugin_preset_load presetLoadExt;
    static const clap_plugin_tail tailExt;

    // How long the sound can go on after the last note-off: the amp release, the reverb's decay and
    // the delay's repeats down to -60 dB, whichever is longest (offline renders and hosts that
    // suspend idle plugins use it).
    uint32_t tailSamples() const {
        auto real = [&](uint32_t id) {
            int i = paramIndex(id);
            return toReal(paramDefs()[i], store.get(i));
        };
        auto on = [&](uint32_t id) { return store.byId(id) >= 0.5; };
        double sec = real(P::AmpR);
        for (int op = 0; op < kFmOps; ++op) sec = std::max(sec, std::min(real(P::fmOp(op, P::OpRelease)), real(P::AmpR)));
        // Era's Space can send into the reverb and delay even when they are off
        bool space = real(P::EraAmount) * real(P::ModernSpace) > 0.001;
        if (on(P::ReverbOn) || space) {
            double gate = real(P::ReverbGate);
            double rv = real(P::ReverbPredelay) / 1000.0 + (gate > 0.0005 ? std::min(gate + 0.05, real(P::ReverbDecay))
                                                                          : real(P::ReverbDecay));
            sec = std::max(sec, rv);
        }
        if (on(P::DelayOn) || space) {
            double beat = 60.0 / hostBpm.load(std::memory_order_relaxed);
            double time = on(P::DelaySync)
                              ? kDivBeats[std::clamp(int(std::lround(store.byId(P::DelayDivL))), 0, kDivCount - 1)] * beat
                              : real(P::DelayTimeL) / 1000.0;
            double fb = std::clamp(real(P::DelayFeedback), 0.0, 0.99);
            double repeats = fb > 0.001 ? std::ceil(std::log(0.001) / std::log(fb)) : 1.0;
            sec = std::max(sec, time * (repeats + 1));
        }
        return uint32_t(std::min(sec + 0.1, 60.0) * sampleRate);
    }
    double sampleRate = 48000;
    std::atomic<double> hostBpm{140};  // the last tempo process() saw, for tailSamples()

    // Loads a preset the host found through preset discovery: a factory preset by index, or a file.
    bool loadFromLocation(uint32_t kind, const char* location, const char* loadKey) {
        std::string error;
        if (kind == CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN && loadKey) {
            refreshPresets();
            int index = factoryPresetIndex(loadKey);
            if (index >= 0) {
                applyPresetNow(presets[index], index);
                if (hostPresetLoad && hostPresetLoad->loaded) hostPresetLoad->loaded(host, kind, location, loadKey);
                return true;
            }
            error = "no factory preset " + std::string(loadKey);
        } else if (kind == CLAP_PRESET_DISCOVERY_LOCATION_FILE && location) {
            Preset p;
            if (readPresetFile(location, p, &error)) {
                refreshPresets();
                int index = -1;
                for (size_t i = 0; i < presets.size(); ++i)
                    if (presets[i].path == p.path) index = int(i);
                applyPresetNow(p, index);
                if (hostPresetLoad && hostPresetLoad->loaded) hostPresetLoad->loaded(host, kind, location, loadKey);
                return true;
            }
        } else {
            error = "unsupported preset location";
        }
        if (hostPresetLoad && hostPresetLoad->on_error)
            hostPresetLoad->on_error(host, kind, location, loadKey, 0, error.c_str());
        return false;
    }

#if defined(__APPLE__)
    static constexpr const char* kGuiApi = CLAP_WINDOW_API_COCOA;
#elif defined(_WIN32)
    static constexpr const char* kGuiApi = CLAP_WINDOW_API_WIN32;
#else
    static constexpr const char* kGuiApi = "";
#endif

    static const clap_plugin_gui guiExt;

    const clap_host* host;
    const clap_host_params* hostParams = nullptr;
    const clap_host_state* hostState = nullptr;
    const clap_host_preset_load* hostPresetLoad = nullptr;

    ParamStore store;
    std::unique_ptr<Engine> engine;
    std::atomic<bool> active{false};
    SpscQueue<UiEvent, 4096> uiQueue;
    SpscQueue<UiNote, 512> noteQueue;
    bool standalone = false;
    std::unique_ptr<Editor> editor;
#if defined(_WIN32)
    double guiScale = 0;  // the host's set_scale, 0 until it calls it
#endif
    uint32_t guiWidth() const { return uint32_t(kEditorWidth * effectiveGuiScale() + 0.5); }
    uint32_t guiHeight() const { return uint32_t(kEditorHeight * effectiveGuiScale() + 0.5); }
    double effectiveGuiScale() const {
#if defined(_WIN32)
        return guiScale > 0 ? guiScale : Editor::systemScale();
#else
        return 1.0;
#endif
    }
    std::vector<double> uiSent;

    std::vector<Preset> presets;
    uint32_t presetsGen = 0;
    Preset initPreset_ = wr::initPreset();
    int presetIndex = -1;
    std::string presetName = "Init", presetCategory = "Init";
    std::array<std::string, kMacros> macroNames{"Macro 1", "Macro 2", "Macro 3", "Macro 4"};
    std::vector<double> loadedValues;
    std::array<std::string, kMacros> loadedMacroNames{};
};

// Extension tables (defined here, where Plugin is complete) -----------------------------------

const clap_plugin_audio_ports Plugin::audioPortsExt = {
    [](const clap_plugin*, bool isInput) -> uint32_t { return isInput ? 0 : 1; },
    [](const clap_plugin*, uint32_t index, bool isInput, clap_audio_port_info* info) {
        if (isInput || index != 0) return false;
        info->id = 0;
        std::snprintf(info->name, sizeof info->name, "Output");
        info->channel_count = 2;
        info->flags = CLAP_AUDIO_PORT_IS_MAIN;
        info->port_type = CLAP_PORT_STEREO;
        info->in_place_pair = CLAP_INVALID_ID;
        return true;
    },
};

const clap_plugin_note_ports Plugin::notePortsExt = {
    [](const clap_plugin*, bool isInput) -> uint32_t { return isInput ? 1 : 0; },
    [](const clap_plugin*, uint32_t index, bool isInput, clap_note_port_info* info) {
        if (!isInput || index != 0) return false;
        info->id = 0;
        info->supported_dialects = CLAP_NOTE_DIALECT_CLAP | CLAP_NOTE_DIALECT_MIDI;
        info->preferred_dialect = CLAP_NOTE_DIALECT_CLAP;
        std::snprintf(info->name, sizeof info->name, "Notes");
        return true;
    },
};

const clap_plugin_params Plugin::paramsExt = {
    [](const clap_plugin*) -> uint32_t { return uint32_t(paramCount()); },
    [](const clap_plugin*, uint32_t index, clap_param_info* info) {
        if (index >= paramCount()) return false;
        auto& d = paramDefs()[index];
        std::memset(info, 0, sizeof *info);
        info->id = d.id;
        info->flags = CLAP_PARAM_IS_AUTOMATABLE;
        if (d.kind != Kind::Float) info->flags |= CLAP_PARAM_IS_STEPPED;
        if (d.kind == Kind::Enum || d.kind == Kind::Bool) info->flags |= CLAP_PARAM_IS_ENUM;
        info->cookie = reinterpret_cast<void*>(intptr_t(index) + 1);
        std::snprintf(info->name, sizeof info->name, "%s", hostName(d).c_str());
        std::snprintf(info->module, sizeof info->module, "%s", d.group);
        info->min_value = d.min;
        info->max_value = d.max;
        info->default_value = d.def;
        return true;
    },
    [](const clap_plugin* p, clap_id id, double* value) {
        int idx = paramIndex(id);
        if (idx < 0) return false;
        *value = self(p)->store.get(idx);
        return true;
    },
    [](const clap_plugin*, clap_id id, double value, char* display, uint32_t size) {
        int idx = paramIndex(id);
        if (idx < 0) return false;
        std::snprintf(display, size, "%s", valueText(paramDefs()[idx], value).c_str());
        return true;
    },
    [](const clap_plugin*, clap_id id, const char* display, double* value) {
        int idx = paramIndex(id);
        return idx >= 0 && textToValue(paramDefs()[idx], display, *value);
    },
    [](const clap_plugin* p, const clap_input_events* in, const clap_output_events* out) {
        auto* s = self(p);
        for (uint32_t i = 0, n = in->size(in); i < n; ++i) {
            auto* hdr = in->get(in, i);
            if (hdr->space_id == CLAP_CORE_EVENT_SPACE_ID && hdr->type == CLAP_EVENT_PARAM_VALUE)
                s->applyParamEvent(reinterpret_cast<const clap_event_param_value*>(hdr));
        }
        s->drainUiQueue(out);
    },
};

const clap_plugin_state Plugin::stateExt = {
    [](const clap_plugin* p, const clap_ostream* stream) {
        auto* s = self(p);
        Preset preset = capturePreset(s->store, s->presetName, s->presetCategory, s->macroNames);
        std::string json = presetToJson(preset, false);
        const char* data = json.data();
        size_t left = json.size();
        while (left > 0) {
            int64_t written = stream->write(stream, data, left);
            if (written <= 0) return false;
            data += written;
            left -= size_t(written);
        }
        return true;
    },
    [](const clap_plugin* p, const clap_istream* stream) {
        auto* s = self(p);
        std::string json;
        char buf[4096];
        for (;;) {
            int64_t got = stream->read(stream, buf, sizeof buf);
            if (got < 0) return false;
            if (got == 0) break;
            json.append(buf, size_t(got));
        }
        Preset preset;
        if (!presetFromJson(json, preset)) return false;
        applyPreset(preset, s->store);
        s->presetName = preset.name;
        s->presetCategory = preset.category;
        s->macroNames = preset.macroNames;
        s->presetIndex = -1;
        for (size_t i = 0; i < s->presets.size(); ++i)
            if (s->presets[i].name == preset.name && s->presets[i].category == preset.category)
                s->presetIndex = int(i);
        // dirty is judged against the saved state, which is what the user last kept
        s->snapshotForDirty();
        if (s->engine) s->engine->paramsChanged();
        if (s->hostParams && s->hostParams->rescan) s->hostParams->rescan(s->host, CLAP_PARAM_RESCAN_VALUES);
        return true;
    },
};

const clap_plugin_gui Plugin::guiExt = {
    [](const clap_plugin*, const char* api, bool floating) { return !floating && !std::strcmp(api, kGuiApi); },
    [](const clap_plugin*, const char** api, bool* floating) {
        *api = kGuiApi;
        *floating = false;
        return true;
    },
    [](const clap_plugin* p, const char* api, bool floating) {
        if (floating || std::strcmp(api, kGuiApi)) return false;
        auto* s = self(p);
        // Windows keeps the editor between opens (see destroy); one whose window the host took with
        // its own is rebuilt.
        if (s->editor && !s->editor->alive()) s->editor.reset();
        if (!s->editor) s->editor = std::make_unique<Editor>(*s);
        s->uiSent.clear();  // a new page needs every value
        if (!s->editor->ok()) {
            s->editor.reset();
            return false;
        }
        return true;
    },
    [](const clap_plugin* p) {
        auto& e = self(p)->editor;
#if defined(_WIN32)
        // Keep the page: tearing WebView2 down and starting it again crashed FL Studio on reopen.
        if (e && e->alive()) {
            e->detach();
            return;
        }
#endif
        e.reset();
    },
    [](const clap_plugin* p, double scale) {
#if defined(_WIN32)
        // Windows sizes are physical pixels: scale the window, and WebView2 scales the page to match.
        if (scale <= 0) return false;
        self(p)->guiScale = scale;
        return true;
#else
        (void)p;
        (void)scale;
        return false;
#endif
    },
    [](const clap_plugin* p, uint32_t* w, uint32_t* h) {
        *w = self(p)->guiWidth();
        *h = self(p)->guiHeight();
        return true;
    },
    [](const clap_plugin*) { return false; },
    [](const clap_plugin*, clap_gui_resize_hints*) { return false; },
    [](const clap_plugin* p, uint32_t* w, uint32_t* h) {
        *w = self(p)->guiWidth();
        *h = self(p)->guiHeight();
        return true;
    },
    [](const clap_plugin* p, uint32_t w, uint32_t h) { return w == self(p)->guiWidth() && h == self(p)->guiHeight(); },
    [](const clap_plugin* p, const clap_window* window) {
        auto* s = self(p);
        return s->editor && s->editor->attach(window->ptr, s->standalone, int(s->guiWidth()), int(s->guiHeight()));
    },
    [](const clap_plugin*, const clap_window*) { return false; },
    [](const clap_plugin*, const char*) {},
    [](const clap_plugin* p) {
        if (auto& e = self(p)->editor) e->setVisible(true);
        return true;
    },
    [](const clap_plugin* p) {
        if (auto& e = self(p)->editor) e->setVisible(false);
        return true;
    },
};

const clap_plugin_tail Plugin::tailExt = {
    [](const clap_plugin* p) { return self(p)->tailSamples(); },
};

const clap_plugin_preset_load Plugin::presetLoadExt = {
    [](const clap_plugin* p, uint32_t kind, const char* location, const char* loadKey) {
        return self(p)->loadFromLocation(kind, location, loadKey);
    },
};

// Factory and entry ---------------------------------------------------------------------------

namespace {

// Preset discovery: lists the factory presets (inside the plugin) and the user preset folder, so
// hosts like Bitwig show them in their own browser and load them through preset-load.
const clap_preset_discovery_provider_descriptor kProviderDescriptor = {
    CLAP_VERSION_INIT, WR_PLUGIN_ID ".presets", WR_PLUGIN_NAME " presets", "Wavelength"};

struct PresetProvider {
    clap_preset_discovery_provider provider{};
    const clap_preset_discovery_indexer* indexer = nullptr;
    std::string userDir = userPresetDir();
};

void describe(const clap_preset_discovery_metadata_receiver* r, const Preset& p, uint32_t flags) {
    clap_universal_plugin_id id{"clap", WR_PLUGIN_ID};
    r->add_plugin_id(r, &id);
    r->set_flags(r, flags);
    r->add_creator(r, p.factory ? "Wavelength" : "User");
    std::string feature = p.category;
    for (auto& c : feature) c = char(std::tolower(static_cast<unsigned char>(c)));
    r->add_feature(r, feature.c_str());
}

const clap_preset_discovery_provider* createProvider(const clap_preset_discovery_indexer* indexer) {
    auto* pp = new PresetProvider();
    pp->indexer = indexer;
    auto& prov = pp->provider;
    prov.desc = &kProviderDescriptor;
    prov.provider_data = pp;
    prov.init = [](const clap_preset_discovery_provider* p) {
        auto* pp = static_cast<PresetProvider*>(p->provider_data);
        clap_preset_discovery_filetype type{WR_PLUGIN_NAME " preset", "", "wrpreset"};
        pp->indexer->declare_filetype(pp->indexer, &type);
        clap_preset_discovery_location factory{CLAP_PRESET_DISCOVERY_IS_FACTORY_CONTENT, "Factory",
                                               CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr};
        pp->indexer->declare_location(pp->indexer, &factory);
        clap_preset_discovery_location user{CLAP_PRESET_DISCOVERY_IS_USER_CONTENT, "User",
                                            CLAP_PRESET_DISCOVERY_LOCATION_FILE, pp->userDir.c_str()};
        pp->indexer->declare_location(pp->indexer, &user);
        return true;
    };
    prov.destroy = [](const clap_preset_discovery_provider* p) {
        delete static_cast<PresetProvider*>(p->provider_data);
    };
    prov.get_metadata = [](const clap_preset_discovery_provider*, uint32_t kind, const char* location,
                           const clap_preset_discovery_metadata_receiver* r) {
        if (kind == CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN) {
            auto& presets = factoryPresets();
            for (size_t i = 0; i < presets.size(); ++i) {
                // the load key is the name, so a later version can add presets anywhere in the bank
                if (!r->begin_preset(r, presets[i].name.c_str(), presets[i].name.c_str())) break;
                describe(r, presets[i], CLAP_PRESET_DISCOVERY_IS_FACTORY_CONTENT);
            }
            return true;
        }
        if (kind == CLAP_PRESET_DISCOVERY_LOCATION_FILE && location) {
            Preset p;
            std::string error;
            if (!readPresetFile(location, p, &error)) {
                r->on_error(r, 0, error.c_str());
                return false;
            }
            if (r->begin_preset(r, p.name.c_str(), nullptr)) describe(r, p, CLAP_PRESET_DISCOVERY_IS_USER_CONTENT);
            return true;
        }
        return false;
    };
    prov.get_extension = [](const clap_preset_discovery_provider*, const char*) -> const void* { return nullptr; };
    return &pp->provider;
}

const clap_preset_discovery_factory kPresetFactory = {
    [](const clap_preset_discovery_factory*) -> uint32_t { return 1; },
    [](const clap_preset_discovery_factory*, uint32_t index) -> const clap_preset_discovery_provider_descriptor* {
        return index == 0 ? &kProviderDescriptor : nullptr;
    },
    [](const clap_preset_discovery_factory*, const clap_preset_discovery_indexer* indexer,
       const char* id) -> const clap_preset_discovery_provider* {
        return std::strcmp(id, kProviderDescriptor.id) == 0 ? createProvider(indexer) : nullptr;
    },
};

const clap_plugin_factory kFactory = {
    [](const clap_plugin_factory*) -> uint32_t { return 1; },
    [](const clap_plugin_factory*, uint32_t index) -> const clap_plugin_descriptor* {
        return index == 0 ? &kDescriptor : nullptr;
    },
    [](const clap_plugin_factory*, const clap_host* host, const char* id) -> const clap_plugin* {
        if (!clap_version_is_compatible(host->clap_version) || std::strcmp(id, kDescriptor.id)) return nullptr;
        return &(new Plugin(host))->plugin;
    },
};

}  // namespace

}  // namespace wr

bool wr_entry_init(const char*) {
    wr::paramDefs();  // build the parameter table up front, off the audio thread
    wr::factoryPresets();
    return true;
}

void wr_entry_deinit() {}

const void* wr_entry_get_factory(const char* id) {
    if (!std::strcmp(id, CLAP_PLUGIN_FACTORY_ID)) return &wr::kFactory;
    if (!std::strcmp(id, CLAP_PRESET_DISCOVERY_FACTORY_ID) || !std::strcmp(id, CLAP_PRESET_DISCOVERY_FACTORY_ID_COMPAT))
        return &wr::kPresetFactory;
    return nullptr;
}
