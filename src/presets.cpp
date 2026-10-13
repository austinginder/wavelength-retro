#include "presets.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "choc/text/choc_JSON.h"

namespace wr {

namespace fs = std::filesystem;

namespace {

constexpr const char* kFormat = "wavelength-retro";
constexpr int kFormatVersion = 1;

double numberOf(const choc::value::ValueView& v, double fallback) {
    if (v.isInt()) return double(v.getInt64());
    if (v.isFloat()) return v.getFloat64();
    if (v.isBool()) return v.getBool() ? 1.0 : 0.0;
    return fallback;
}

// Resolves a factory value written in real units or as a label.
bool resolve(const ParamDef& d, const PresetValue& pv, double& out) {
    if (pv.label) {
        std::string label = pv.label;
        if (d.kind == Kind::Bool) {
            if (label == "On") return out = 1, true;
            if (label == "Off") return out = 0, true;
            return false;
        }
        for (size_t i = 0; i < d.labels.size(); ++i)
            if (d.labels[i] == label) return out = double(i), true;
        return false;
    }
    out = fromReal(d, pv.number);
    double back = toReal(d, out);
    if (std::fabs(back - pv.number) > 1e-6 * std::max(1.0, std::fabs(pv.number))) return false;  // out of range
    return true;
}

Preset buildFactory(const FactoryPresetDef& def) {
    Preset p;
    p.name = def.name;
    p.category = def.category;
    for (int i = 0; i < kMacros; ++i) p.macroNames[i] = def.macros[i] ? def.macros[i] : "Macro " + std::to_string(i + 1);
    p.factory = true;
    auto& defs = paramDefs();
    for (auto& pv : def.values) {
        int idx = paramIndexByKey(pv.key);
        double v = 0;
        if (idx < 0 || !resolve(defs[idx], pv, v)) {
            std::fprintf(stderr, "wavelength-retro: factory preset '%s': bad value for '%s'\n", def.name, pv.key);
            continue;
        }
        p.values.emplace_back(idx, v);
    }
    return p;
}

// UTF-8 strings <-> paths (C++20's u8 APIs use char8_t).
fs::path toPath(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }
std::string fromPath(const fs::path& p) {
    auto u = p.u8string();
    return std::string(u.begin(), u.end());
}

std::string sanitizeFileName(const std::string& name) {
    std::string out;
    for (char c : name) {
        bool bad = std::string_view("/\\:*?\"<>|").find(c) != std::string_view::npos || static_cast<unsigned char>(c) < 32;
        out += bad ? '_' : c;
    }
    while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
    if (out.empty()) out = "Untitled";
    // names Windows keeps for devices, whatever the extension
    std::string stem = out.substr(0, out.find('.'));
    for (auto& c : stem) c = char(std::toupper(static_cast<unsigned char>(c)));
    static const char* const kReserved[] = {"CON", "PRN", "AUX", "NUL", "COM1", "COM2", "COM3", "COM4", "COM5", "COM6",
                                            "COM7", "COM8", "COM9", "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6",
                                            "LPT7", "LPT8", "LPT9"};
    for (auto* r : kReserved)
        if (stem == r) return out + "_";
    return out;
}

// choc's parser recurses once per [ or {: refuse anything nested deeper than a preset ever is
// before it gets there, so a hostile file can't overflow the stack.
bool nestingOk(std::string_view json, int maxDepth) {
    int depth = 0;
    bool inString = false;
    for (size_t i = 0; i < json.size(); ++i) {
        char c = json[i];
        if (inString) {
            if (c == '\\') ++i;
            else if (c == '"') inString = false;
        } else if (c == '"') {
            inString = true;
        } else if (c == '[' || c == '{') {
            if (++depth > maxDepth) return false;
        } else if (c == ']' || c == '}') {
            --depth;
        }
    }
    return true;
}

constexpr size_t kMaxPresetBytes = 1 << 20;

}  // namespace

const std::vector<Preset>& factoryPresets() {
    static const std::vector<Preset> presets = [] {
        std::vector<Preset> out;
        out.push_back(initPreset());
        for (auto& def : factoryPresetDefs()) out.push_back(buildFactory(def));
        return out;
    }();
    return presets;
}

std::string clipUtf8(std::string_view s, size_t maxChars) {
    size_t i = 0, chars = 0;
    while (i < s.size() && chars < maxChars) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        size_t len = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 1;
        if (i + len > s.size()) break;
        i += len;
        ++chars;
    }
    return std::string(s.substr(0, i));
}

Preset initPreset() {
    Preset p;
    p.factory = true;
    return p;
}

Preset capturePreset(const ParamStore& store, std::string name, std::string category,
                     const std::array<std::string, kMacros>& macroNames) {
    Preset p;
    p.name = std::move(name);
    p.category = std::move(category);
    p.macroNames = macroNames;
    auto& defs = paramDefs();
    for (int i = 0; i < int(defs.size()); ++i) p.values.emplace_back(i, store.get(i));
    return p;
}

void applyPreset(const Preset& preset, ParamStore& store) {
    auto& defs = paramDefs();
    std::vector<double> values(defs.size());
    for (size_t i = 0; i < defs.size(); ++i) values[i] = defs[i].def;
    for (auto& [idx, v] : preset.values)
        if (idx >= 0 && idx < int(defs.size())) values[idx] = clampValue(defs[idx], v);
    for (size_t i = 0; i < defs.size(); ++i) store.set(int(i), values[i]);
}

std::string presetToJson(const Preset& preset, bool pretty) {
    auto& defs = paramDefs();
    auto root = choc::value::createObject("");
    root.addMember("format", kFormat);
    root.addMember("version", kFormatVersion);
    root.addMember("name", preset.name);
    root.addMember("category", preset.category);
    auto macros = choc::value::createEmptyArray();
    for (auto& m : preset.macroNames) macros.addArrayElement(m);
    root.addMember("macros", macros);
    // every parameter, defaults included, so the file reads as a complete patch
    std::vector<double> values(defs.size());
    for (size_t i = 0; i < defs.size(); ++i) values[i] = defs[i].def;
    for (auto& [idx, v] : preset.values)
        if (idx >= 0 && idx < int(defs.size())) values[idx] = v;
    auto params = choc::value::createObject("");
    for (size_t i = 0; i < defs.size(); ++i) {
        if (defs[i].kind == Kind::Float) params.addMember(defs[i].key, values[i]);
        else params.addMember(defs[i].key, int64_t(std::llround(values[i])));
    }
    root.addMember("params", params);
    return choc::json::toString(root, pretty);
}

bool presetFromJson(std::string_view json, Preset& out, std::string* error) {
    if (json.size() > kMaxPresetBytes || !nestingOk(json, 16)) {
        if (error) *error = "not a Wavelength Retro preset";
        return false;
    }
    try {
        auto root = choc::json::parse(json);
        if (!root.isObject()) throw std::runtime_error("not a JSON object");
        if (root.hasObjectMember("format") && root["format"].isString() && root["format"].getString() != kFormat)
            throw std::runtime_error("not a Wavelength Retro preset");
        Preset p;
        if (root.hasObjectMember("name") && root["name"].isString()) p.name = clipUtf8(root["name"].getString(), 64);
        if (root.hasObjectMember("category") && root["category"].isString())
            p.category = clipUtf8(root["category"].getString(), 32);
        if (root.hasObjectMember("macros") && root["macros"].isArray()) {
            auto m = root["macros"];
            for (uint32_t i = 0; i < std::min<uint32_t>(m.size(), kMacros); ++i)
                if (m[i].isString()) p.macroNames[i] = clipUtf8(m[i].getString(), kMacroNameChars);
        }
        if (root.hasObjectMember("params") && root["params"].isObject()) {
            auto params = root["params"];
            auto& defs = paramDefs();
            for (uint32_t i = 0; i < params.size(); ++i) {
                auto member = params.getObjectMemberAt(i);
                int idx = paramIndexByKey(member.name);
                if (idx < 0) continue;  // a parameter from a newer version: ignore
                double v = numberOf(member.value, defs[idx].def);
                p.values.emplace_back(idx, clampValue(defs[idx], v));
            }
        }
        out = std::move(p);
        return true;
    } catch (const std::exception& e) {
        if (error) *error = e.what();
    } catch (...) {
        if (error) *error = "unreadable preset";
    }
    return false;
}

std::string userPresetDir() {
#if defined(__APPLE__)
    const char* home = std::getenv("HOME");
    return std::string(home ? home : ".") + "/Library/Application Support/Wavelength Retro/Presets";
#elif defined(_WIN32)
    const char* appData = std::getenv("APPDATA");
    return std::string(appData ? appData : ".") + "\\Wavelength Retro\\Presets";
#else
    const char* xdg = std::getenv("XDG_DATA_HOME");
    if (xdg && *xdg) return std::string(xdg) + "/wavelength-retro/presets";
    const char* home = std::getenv("HOME");
    return std::string(home ? home : ".") + "/.local/share/wavelength-retro/presets";
#endif
}

bool readPresetFile(const std::string& path, Preset& out, std::string* error) {
    std::error_code ec;
    auto size = fs::file_size(toPath(path), ec);
    if (!ec && size > kMaxPresetBytes) {
        if (error) *error = path + " is too large for a preset";
        return false;
    }
    std::ifstream in(toPath(path), std::ios::binary);
    if (!in) {
        if (error) *error = "can't open " + path;
        return false;
    }
    std::stringstream buf;
    buf << in.rdbuf();
    if (!presetFromJson(buf.str(), out, error)) return false;
    out.factory = false;
    out.path = path;
    return true;
}

std::vector<Preset> loadUserPresets() {
    std::vector<Preset> out;
    std::error_code ec;
    fs::path dir = toPath(userPresetDir());
    if (!fs::is_directory(dir, ec)) return out;
    for (auto& entry : fs::directory_iterator(dir, ec)) {
        if (!entry.is_regular_file(ec) || entry.path().extension() != ".wrpreset") continue;
        Preset p;
        if (readPresetFile(fromPath(entry.path()), p)) out.push_back(std::move(p));
    }
    std::sort(out.begin(), out.end(), [](const Preset& a, const Preset& b) { return a.name < b.name; });
    return out;
}

bool saveUserPreset(Preset& preset, std::string* error) {
    std::error_code ec;
    fs::path dir = toPath(userPresetDir());
    fs::create_directories(dir, ec);
    if (ec) {
        if (error) *error = "can't create " + fromPath(dir) + ": " + ec.message();
        return false;
    }
    // Saving again under the same name replaces that preset; a file that holds a different one (a name
    // that only differs in case on a case-insensitive disk, or in a character files can't hold) is
    // kept, and this one gets a number.
    std::string stem = sanitizeFileName(preset.name);
    fs::path file = dir / toPath(stem + ".wrpreset");
    for (int n = 2; n < 1000; ++n) {
        Preset existing;
        if (!fs::exists(file, ec) || !readPresetFile(fromPath(file), existing) || existing.name == preset.name) break;
        file = dir / toPath(stem + " " + std::to_string(n) + ".wrpreset");
    }
    std::ofstream outFile(file, std::ios::binary | std::ios::trunc);
    if (!outFile) {
        if (error) *error = "can't write " + fromPath(file);
        return false;
    }
    outFile << presetToJson(preset, true);
    if (!outFile.good()) {
        if (error) *error = "write failed: " + fromPath(file);
        return false;
    }
    preset.factory = false;
    preset.path = fromPath(file);
    return true;
}

}  // namespace wr
