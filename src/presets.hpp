// Presets and plugin state share one JSON format, keyed by parameter key so a preset saved by an
// older version still loads after parameters are added (missing keys take their defaults).
#pragma once

#include <array>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "params.hpp"

namespace wr {

struct Preset {
    std::string name = "Init";
    std::string category = "Init";
    std::array<std::string, kMacros> macroNames{"Macro 1", "Macro 2", "Macro 3", "Macro 4"};
    std::vector<std::pair<int, double>> values;  // param index -> published value; the rest are defaults
    bool factory = false;
    std::string path;  // user presets: the file it came from
};

// Factory presets are written in real units (Hz, seconds, labels) and converted once.
struct PresetValue {
    const char* key;
    double number = 0;
    const char* label = nullptr;  // enum label, "On"/"Off", division name, ...
    PresetValue(const char* k, double v) : key(k), number(v) {}
    PresetValue(const char* k, const char* l) : key(k), label(l) {}
};
struct FactoryPresetDef {
    const char* name;
    const char* category;
    std::array<const char*, kMacros> macros;
    std::vector<PresetValue> values;
};
const std::vector<FactoryPresetDef>& factoryPresetDefs();  // factory_presets.cpp

const std::vector<Preset>& factoryPresets();

// The first maxChars characters of UTF-8 text, never cutting one in half. Macro names hold 24.
constexpr size_t kMacroNameChars = 24;
std::string clipUtf8(std::string_view s, size_t maxChars);
Preset initPreset();
Preset capturePreset(const ParamStore& store, std::string name, std::string category,
                     const std::array<std::string, kMacros>& macroNames);
void applyPreset(const Preset& preset, ParamStore& store);

std::string presetToJson(const Preset& preset, bool pretty = true);
bool presetFromJson(std::string_view json, Preset& out, std::string* error = nullptr);

// User presets live in <app data>/Wavelength Retro/Presets/*.wrpreset
std::string userPresetDir();
std::vector<Preset> loadUserPresets();
bool saveUserPreset(Preset& preset, std::string* error = nullptr);
bool readPresetFile(const std::string& path, Preset& out, std::string* error = nullptr);

}  // namespace wr
