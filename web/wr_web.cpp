// The browser build's C API: the same engine, parameters and presets as the plugin, driven from
// JavaScript. web/build.sh compiles it to WebAssembly. The page runs two instances: one on the main
// thread answers the editor (parameters, value text, presets), one in an AudioWorklet renders.
// Strings go out as NUL-terminated UTF-8 in a buffer the next call reuses.
#include <emscripten/emscripten.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

#include "engine.hpp"
#include "presets.hpp"

using namespace wr;

namespace {

struct Web {
    ParamStore store;
    std::unique_ptr<Engine> engine;
    std::vector<float> outL, outR;
    std::vector<double> values;  // wr_values() / wr_set_values() exchange buffer
    std::vector<double> uiSent, loadedValues;
    float meters[5] = {};

    int presetIndex = 0;
    std::string presetName = "Init", presetCategory = "Init";
    std::array<std::string, kMacros> macroNames{"Macro 1", "Macro 2", "Macro 3", "Macro 4"};
    std::array<std::string, kMacros> loadedMacroNames = macroNames;

    std::string result;

    void applyNow(const Preset& p, int index) {
        applyPreset(p, store);
        presetIndex = index;
        presetName = p.name;
        presetCategory = p.category;
        macroNames = p.macroNames;
        snapshot();
        if (engine) engine->paramsChanged();
    }

    void snapshot() {
        auto& defs = paramDefs();
        loadedValues.resize(defs.size());
        for (size_t i = 0; i < defs.size(); ++i) loadedValues[i] = store.get(int(i));
        loadedMacroNames = macroNames;
    }

    bool dirty() const {
        if (macroNames != loadedMacroNames) return true;
        for (size_t i = 0; i < loadedValues.size(); ++i)
            if (std::fabs(store.get(int(i)) - loadedValues[i]) > 1e-9) return true;
        return false;
    }
};

Web& web() {
    static Web w;
    return w;
}

const char* give(std::string s) {
    auto& w = web();
    w.result = std::move(s);
    return w.result.c_str();
}

std::string jsonString(const std::string& s) { return "\"" + jsonEscape(s) + "\""; }

}  // namespace

extern "C" {

EMSCRIPTEN_KEEPALIVE void* wr_alloc(int bytes) { return std::malloc(size_t(std::max(bytes, 1))); }
EMSCRIPTEN_KEEPALIVE void wr_free(void* p) { std::free(p); }

EMSCRIPTEN_KEEPALIVE int wr_param_count() { return int(paramCount()); }
EMSCRIPTEN_KEEPALIVE int wr_factory_count() { return int(factoryPresets().size()); }
EMSCRIPTEN_KEEPALIVE const char* wr_version() { return WR_VERSION; }

// Main-thread side: what the editor's wr* functions return --------------------------------------

EMSCRIPTEN_KEEPALIVE const char* wr_params_json() { return give(paramsJson(&web().store)); }

EMSCRIPTEN_KEEPALIVE const char* wr_set_param(int id, double value) {
    auto& w = web();
    int idx = paramIndex(uint32_t(id));
    if (idx < 0) return give("");
    auto& d = paramDefs()[idx];
    value = clampValue(d, value);
    w.store.set(idx, value);
    if (idx < int(w.uiSent.size())) w.uiSent[idx] = value;  // the page already shows it
    if (w.engine) w.engine->paramsChanged();
    return give(valueText(d, value));
}

EMSCRIPTEN_KEEPALIVE const char* wr_poll_json() {
    auto& w = web();
    auto& defs = paramDefs();
    if (w.uiSent.size() != defs.size()) w.uiSent.assign(defs.size(), std::nan(""));
    std::string changes;
    char num[48];
    for (size_t i = 0; i < defs.size(); ++i) {
        double v = w.store.get(int(i));
        if (v == w.uiSent[i]) continue;
        w.uiSent[i] = v;
        std::snprintf(num, sizeof num, "%.17g", v);
        if (!changes.empty()) changes += ",";
        changes += "{\"id\":" + std::to_string(defs[i].id) + ",\"value\":" + num + ",\"text\":" +
                   jsonString(valueText(defs[i], v)) + "}";
    }
    std::string macros;
    for (int i = 0; i < kMacros; ++i) macros += (i ? "," : "") + jsonString(w.macroNames[i]);
    return give("{\"changes\":[" + changes + "],\"preset\":{\"index\":" + std::to_string(w.presetIndex) +
                ",\"name\":" + jsonString(w.presetName) + ",\"category\":" + jsonString(w.presetCategory) +
                ",\"dirty\":" + (w.dirty() ? "true" : "false") + "},\"macroNames\":[" + macros + "]}");
}

// The factory bank. User presets live in the page (browser storage) and load through
// wr_load_preset_json with the index the page gave them.
EMSCRIPTEN_KEEPALIVE const char* wr_presets_json() {
    auto& presets = factoryPresets();
    std::string out = "[";
    for (size_t i = 0; i < presets.size(); ++i) {
        if (i) out += ",";
        out += "{\"index\":" + std::to_string(i) + ",\"name\":" + jsonString(presets[i].name) +
               ",\"category\":" + jsonString(presets[i].category) + ",\"factory\":true}";
    }
    return give(out + "]");
}

EMSCRIPTEN_KEEPALIVE int wr_load_preset(int index) {
    auto& presets = factoryPresets();
    if (index < 0 || index >= int(presets.size())) return 0;
    web().applyNow(presets[index], index);
    return 1;
}

EMSCRIPTEN_KEEPALIVE int wr_load_preset_json(const char* json, int index) {
    Preset p;
    if (!json || !presetFromJson(json, p)) return 0;
    web().applyNow(p, index);
    return 1;
}

// The current sound as a .wrpreset (JSON). With adopt (a save), it becomes the loaded preset, at the
// index the page keeps it under; without (a download), nothing changes.
EMSCRIPTEN_KEEPALIVE const char* wr_capture_json(const char* name, const char* category, int index, int adopt) {
    auto& w = web();
    Preset p = capturePreset(w.store, name && *name ? name : w.presetName,
                             category && *category ? category : w.presetCategory, w.macroNames);
    if (adopt) {
        w.presetIndex = index;
        w.presetName = p.name;
        w.presetCategory = p.category;
        w.snapshot();
    }
    return give(presetToJson(p));
}

EMSCRIPTEN_KEEPALIVE void wr_set_macro_name(int index, const char* name) {
    if (index < 0 || index >= kMacros || !name) return;
    web().macroNames[index] = clipUtf8(name, kMacroNameChars);
}

// Every parameter's value, by index, for the audio instance.
EMSCRIPTEN_KEEPALIVE double* wr_values() {
    auto& w = web();
    w.values.resize(paramCount());
    for (size_t i = 0; i < w.values.size(); ++i) w.values[i] = w.store.get(int(i));
    return w.values.data();
}

// Audio side ----------------------------------------------------------------------------------

EMSCRIPTEN_KEEPALIVE void wr_prepare(double sampleRate, int maxFrames) {
    auto& w = web();
    if (!w.engine) w.engine = std::make_unique<Engine>(w.store);
    w.engine->prepare(sampleRate, uint32_t(std::max(maxFrames, 1)));
    w.outL.assign(size_t(std::max(maxFrames, 1)), 0.0f);
    w.outR.assign(size_t(std::max(maxFrames, 1)), 0.0f);
}

// Copies wr_values()' buffer (filled by the caller) into the store.
EMSCRIPTEN_KEEPALIVE double* wr_values_buffer() {
    auto& w = web();
    w.values.resize(paramCount());
    return w.values.data();
}
EMSCRIPTEN_KEEPALIVE void wr_set_values() {
    auto& w = web();
    auto& defs = paramDefs();
    for (size_t i = 0; i < defs.size() && i < w.values.size(); ++i) w.store.set(int(i), clampValue(defs[i], w.values[i]));
    if (w.engine) w.engine->paramsChanged();
}

EMSCRIPTEN_KEEPALIVE void wr_set_value(int id, double value) {
    auto& w = web();
    int idx = paramIndex(uint32_t(id));
    if (idx < 0) return;
    w.store.set(idx, clampValue(paramDefs()[idx], value));
    if (w.engine) w.engine->paramsChanged();
}

EMSCRIPTEN_KEEPALIVE void wr_note_on(int key, double velocity) {
    if (auto& e = web().engine; e && key >= 0 && key < 128) e->noteOn(key, 0, float(std::clamp(velocity, 0.0, 1.0)), -1);
}
EMSCRIPTEN_KEEPALIVE void wr_note_off(int key) {
    if (auto& e = web().engine; e && key >= 0 && key < 128) e->noteOff(key, 0, -1);
}
EMSCRIPTEN_KEEPALIVE void wr_all_notes_off() {
    if (auto& e = web().engine) e->allNotesOff();
}

// A MIDI 1.0 message from Web MIDI (the dialect the plugin reads too).
EMSCRIPTEN_KEEPALIVE void wr_midi(int status, int d1, int d2) {
    auto& e = web().engine;
    if (!e) return;
    int type = status & 0xF0, channel = status & 0x0F;
    d1 &= 0x7F;
    d2 &= 0x7F;
    switch (type) {
        case 0x90:
            if (d2 > 0) e->noteOn(d1, channel, float(d2) / 127.0f, -1);
            else e->noteOff(d1, channel, -1);
            break;
        case 0x80: e->noteOff(d1, channel, -1); break;
        case 0xA0: e->setPolyPressure(d1, float(d2) / 127.0f); break;
        case 0xB0:
            if (d1 == 1) e->setModWheel(float(d2) / 127.0f);
            else if (d1 == 64) e->setSustain(d2 >= 64);
            else if (d1 == 120 || d1 == 123) e->allNotesOff();
            break;
        case 0xD0: e->setChannelPressure(float(d1) / 127.0f); break;
        case 0xE0: e->setPitchBend(float(((d2 << 7) | d1) - 8192) / 8192.0f); break;
        default: break;
    }
}

// One audio block: begin (transport), render segments between events, end (effects and output).
EMSCRIPTEN_KEEPALIVE void wr_begin_block(int frames, double bpm, int playing, double beat) {
    auto& e = web().engine;
    if (!e) return;
    Transport t;
    t.bpm = bpm;
    t.playing = playing != 0;
    t.hasBeats = playing != 0;
    t.beatPos = beat;
    e->beginBlock(t, uint32_t(frames));
}
EMSCRIPTEN_KEEPALIVE void wr_render(int offset, int frames) {
    if (auto& e = web().engine; e && frames > 0) e->render(uint32_t(offset), uint32_t(frames));
}
EMSCRIPTEN_KEEPALIVE float* wr_end_block(int frames) {
    auto& w = web();
    if (!w.engine) return nullptr;
    w.engine->endBlock(w.outL.data(), w.outR.data(), uint32_t(frames));
    return w.outL.data();
}
EMSCRIPTEN_KEEPALIVE float* wr_out_right() { return web().outR.data(); }

// Meters since the last call: peak L, peak R, limiter reduction in dB, tracker step, voices.
EMSCRIPTEN_KEEPALIVE float* wr_meters() {
    auto& w = web();
    if (auto& e = w.engine) {
        w.meters[0] = e->meterL.exchange(0, std::memory_order_relaxed);
        w.meters[1] = e->meterR.exchange(0, std::memory_order_relaxed);
        w.meters[2] = e->limiterDb.exchange(0, std::memory_order_relaxed);
        w.meters[3] = float(e->seqStep.load(std::memory_order_relaxed));
        w.meters[4] = float(e->voiceCount.load(std::memory_order_relaxed));
    }
    return w.meters;
}

}  // extern "C"
