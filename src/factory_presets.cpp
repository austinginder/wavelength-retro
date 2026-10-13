// Factory presets, written in real units (Hz, seconds, dB, labels). Anything not listed takes its
// default. Classic presets load at Era 0 (the hardware's own sound) and say in their Modern section
// what Era adds; the modern ones load with Era up. Every preset wires its four macros through the
// mod matrix.
#include <cmath>
#include <deque>
#include <string>

#include "presets.hpp"

namespace wr {

namespace {

using V = std::vector<PresetValue>;

V operator+(V a, const V& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

// generated keys must outlive the table (a deque never moves its strings)
const char* K(const std::string& s) {
    static std::deque<std::string> keys;
    keys.push_back(s);
    return keys.back().c_str();
}

V mod(int slot, const char* src, const char* dst, double amount) {
    std::string p = "mod" + std::to_string(slot);
    return {{K(p + ".src"), src}, {K(p + ".dst"), dst}, {K(p + ".amt"), amount}};
}

// Oscillators ----------------------------------------------------------------------------------

V osc(const char* o, const char* type, double level = 0.8) {
    std::string p = o;
    return {{K(p + ".on"), "On"}, {K(p + ".type"), type}, {K(p + ".level"), level}};
}
V oscSet(const char* o, const char* field, double v) { return {{K(std::string(o) + "." + field), v}}; }
V oscPitch(const char* o, int octave, int semi = 0, double fine = 0) {
    return oscSet(o, "octave", octave) + oscSet(o, "semi", semi) + oscSet(o, "fine", fine);
}
V unison(const char* o, int voices, double detune, double blend = 0.6, double width = 0.7) {
    return oscSet(o, "unison", voices) + oscSet(o, "detune", detune) + oscSet(o, "blend", blend) +
           oscSet(o, "width", width);
}
// NES / Game Boy pulse duty: 0 = 12.5%, 1 = 25%, 2 = 50%, 3 = 75%
V duty(const char* o, int index) { return oscSet(o, "shape", index); }
V sub(double level, const char* wave = "Sine", const char* octave = "-1") {
    return {{"sub.level", level}, {"sub.wave", wave}, {"sub.octave", octave}};
}
V noise(double level, double color = 0.7, bool post = false) {
    return {{"noise.level", level}, {"noise.color", color}, {"noise.postFilter", post ? "On" : "Off"}};
}

// Envelopes, filter, voice -----------------------------------------------------------------------

V amp(double a, double d, double s, double r) {
    return {{"ampEnv.attack", a}, {"ampEnv.decay", d}, {"ampEnv.sustain", s}, {"ampEnv.release", r}};
}
V fenv(double a, double d, double s, double r) {
    return {{"filtEnv.attack", a}, {"filtEnv.decay", d}, {"filtEnv.sustain", s}, {"filtEnv.release", r}};
}
V menv(double a, double d, double s, double r) {
    return {{"modEnv.attack", a}, {"modEnv.decay", d}, {"modEnv.sustain", s}, {"modEnv.release", r}};
}
V filter(const char* type, double cutoff, double res, double envAmt = 0, double key = 0.3, double drive = 0) {
    return {{"filter.type", type}, {"filter.cutoff", cutoff}, {"filter.res", res},
            {"filter.envAmt", envAmt}, {"filter.key", key},  {"filter.drive", drive}};
}
V noFilter() { return {{"filter.type", "Off"}}; }
V vibrato(int slot, double rateHz = 5.5, double delaySec = 0.35, double amount = 0.09) {
    return V{{"lfo1.shape", "Sine"}, {"lfo1.sync", "Off"}, {"lfo1.rate", rateHz}, {"lfo1.retrig", "On"},
             {"lfo1.delay", delaySec}} +
           mod(slot, "LFO 1", "Pitch", amount);
}
V mono(const char* mode, double glide, const char* glideMode = "Legato") {
    return {{"voice.mode", mode}, {"voice.glide", glide}, {"voice.glideMode", glideMode}};
}
// the chips run from a crystal: no drift, and velocity only as the volume register
V chipVoice(double velocity = 0.4) { return {{"voice.drift", 0.0}, {"voice.velocity", velocity}}; }

// Effects --------------------------------------------------------------------------------------

V pingPong(const char* div, double feedback, double mix, double duck = 0.3, double highCut = 5000, double lowCut = 250) {
    return {{"delay.on", "On"},       {"delay.mode", "Ping-Pong"}, {"delay.sync", "On"},     {"delay.divL", div},
            {"delay.divR", div},      {"delay.feedback", feedback}, {"delay.mix", mix},      {"delay.duck", duck},
            {"delay.highCut", highCut}, {"delay.lowCut", lowCut}};
}
V stereoDelay(const char* divL, const char* divR, double feedback, double mix, double duck = 0.3) {
    return {{"delay.on", "On"},       {"delay.mode", "Stereo"},     {"delay.sync", "On"}, {"delay.divL", divL},
            {"delay.divR", divR},     {"delay.feedback", feedback}, {"delay.mix", mix},   {"delay.duck", duck},
            {"delay.highCut", 4500.0}, {"delay.lowCut", 300.0}};
}
// the chip echo: a game repeating the part on a quieter channel (mono, unfiltered)
V chipEcho(const char* div, double feedback, double mix) {
    return {{"delay.on", "On"},        {"delay.mode", "Mono"},       {"delay.sync", "On"},  {"delay.divL", div},
            {"delay.divR", div},       {"delay.feedback", feedback}, {"delay.mix", mix},    {"delay.duck", 0.0},
            {"delay.highCut", 20000.0}, {"delay.lowCut", 20.0},       {"delay.mod", 0.0}};
}
V hall(double size, double decay, double mix, double damp = 0.4, double lowCut = 200) {
    return {{"reverb.on", "On"}, {"reverb.size", size},  {"reverb.decay", decay},  {"reverb.mix", mix},
            {"reverb.damp", damp}, {"reverb.lowCut", lowCut}, {"reverb.predelay", 25.0}};
}
V chorus(double rate, double depth, double mix, const char* mode = "Classic") {
    return {{"chorus.on", "On"}, {"chorus.rate", rate}, {"chorus.depth", depth}, {"chorus.mix", mix}, {"chorus.mode", mode}};
}
// Juno-60 chorus I (0.5 Hz) and II (0.83 Hz)
V junoChorus(int mode, double mix = 0.5) { return chorus(mode == 2 ? 0.83 : 0.5, mode == 2 ? 0.8 : 0.65, mix, "Juno"); }
V tape(double wow, double flutter, double age, double hiss) {
    return {{"tape.on", "On"}, {"tape.wow", wow}, {"tape.flutter", flutter}, {"tape.age", age}, {"tape.hiss", hiss}};
}
V lofi(double bits, double rate, double mix = 1.0) {
    return {{"lofi.on", "On"}, {"lofi.bits", bits}, {"lofi.rate", rate}, {"lofi.mix", mix}};
}
V dist(const char* type, double drive, double tone = 0.5, double mix = 1.0) {
    return {{"dist.on", "On"}, {"dist.type", type}, {"dist.drive", drive}, {"dist.tone", tone}, {"dist.mix", mix}};
}
V pump(const char* div, double depth, double release = 0.55) {
    return {{"pump.on", "On"}, {"pump.div", div}, {"pump.depth", depth}, {"pump.release", release}};
}

// Era -------------------------------------------------------------------------------------------

V era(double amount) { return {{"era.amount", amount}}; }
V modern(double dbl, double width, double sub, double space, double glue, double air) {
    return {{"modern.double", dbl}, {"modern.width", width}, {"modern.sub", sub},
            {"modern.space", space}, {"modern.glue", glue},  {"modern.air", air}};
}
// what Era brings to a chip part, and to an analog or FM one
V modernChip(double sub = 0, double space = 0.5) { return modern(0.65, 0.6, sub, space, 0.45, 0.35); }
V modernSynth(double space = 0.4, double sub = 0) { return modern(0.3, 0.5, sub, space, 0.5, 0.4); }
V modernBass(double sub = 0.5) { return modern(0.15, 0.2, sub, 0.1, 0.6, 0.25); }

// Tracker ----------------------------------------------------------------------------------------

V seqOn(double hz = 60) { return {{"seq.on", "On"}, {"seq.sync", "Off"}, {"seq.rate", hz}}; }
// lane "pitch" (semitones), "shape" (duty / wave, -1 = as set) or "level" (0..15); loop 0 = hold the last step
V lane(const char* name, std::vector<int> steps, int loop = 0) {
    std::string p = std::string("seq.") + name;
    V v{{K(p + ".length"), double(steps.size())}, {K(p + ".loop"), double(loop)}};
    for (size_t i = 0; i < steps.size() && i < size_t(kSeqSteps); ++i) v.push_back({K(p + std::to_string(i + 1)), double(steps[i])});
    return v;
}
// the chip arpeggio: one note stepping through the held chord at a frame rate, envelopes running on
V chipArp(double hz, const char* mode = "Up", int octaves = 1) {
    return {{"arp.on", "On"},    {"arp.mode", mode}, {"arp.sync", "Off"},      {"arp.rate", hz},
            {"arp.retrig", "Off"}, {"arp.gate", 1.0}, {"arp.octaves", double(octaves)}};
}
V arp(const char* div, const char* mode, int octaves, double gate) {
    return {{"arp.on", "On"}, {"arp.mode", mode}, {"arp.div", div}, {"arp.octaves", double(octaves)}, {"arp.gate", gate}};
}

// FM ---------------------------------------------------------------------------------------------

V fm(int algorithm, double feedback, const char* style) {
    return {{"fm.algorithm", double(algorithm)}, {"fm.feedback", feedback}, {"fm.style", style}};
}
// ratio: 0 = 0.5, then 1..16; fine multiplies it by (1 + fine)
V op(int n, int ratio, double level, double a, double d, double s, double r, double velocity = 0.3, double fine = 0,
     const char* wave = "Sine") {
    std::string p = "fm.op" + std::to_string(n);
    return {{K(p + ".ratio"), double(ratio)}, {K(p + ".level"), level},   {K(p + ".attack"), a},
            {K(p + ".decay"), d},             {K(p + ".sustain"), s},     {K(p + ".release"), r},
            {K(p + ".velocity"), velocity},   {K(p + ".fine"), fine},     {K(p + ".wave"), wave}};
}
V opDetune(int n, double cents) { return {{K("fm.op" + std::to_string(n) + ".detune"), cents}}; }

// Macro sets ------------------------------------------------------------------------------------

// 1 brightness (cutoff), 2 space (reverb + delay sends)
V brightSpace(int firstSlot, double cutoffAmt = 0.4) {
    return mod(firstSlot, "Macro 1", "Cutoff", cutoffAmt) + mod(firstSlot + 1, "Macro 2", "Reverb Mix", 0.4) +
           mod(firstSlot + 2, "Macro 2", "Delay Mix", 0.3);
}
// for the chips, which have no filter: 1 crunch (Lo-Fi), 2 echo (delay)
V crunchEcho(int firstSlot) {
    return mod(firstSlot, "Macro 1", "Lo-Fi Mix", 1.0) + mod(firstSlot + 1, "Macro 2", "Delay Mix", 0.45);
}
V crunchReady() { return lofi(6, 11025, 0.0); }  // Lo-Fi on at mix 0: the Crunch macro brings it in
V wheelVibrato(int slot) { return mod(slot, "Mod Wheel", "LFO 1 Depth", 0.5); }  // up to +100%

std::vector<FactoryPresetDef> build() {
    std::vector<FactoryPresetDef> p;

    // =========================================================================================
    // Leads
    // =========================================================================================

    // The NES lead: 25% duty, a 50% first frame for bite, delayed vibrato, stair-stepped decay.
    p.push_back({"NES Square Lead", "Lead", {"Crunch", "Echo", "Vibrato", "Glide"},
                 osc("oscA", "NES Pulse", 0.8) + duty("oscA", 1) + noFilter() + chipVoice() +
                     amp(0.0, 0.9, 0.65, 0.08) + vibrato(4, 5.8, 0.28, 0.1) + seqOn(60) + lane("shape", {2, 1}) +
                     crunchReady() + chipEcho("1/8 D", 0.0, 0.0) + crunchEcho(1) +
                     mod(3, "Macro 3", "LFO 1 Depth", 1.0) + V{{"macro3", 0.5}} + mod(5, "Macro 4", "Glide", 0.12) + wheelVibrato(6) +
                     modernChip()});

    p.push_back({"NES Thin Lead", "Lead", {"Crunch", "Echo", "Vibrato", "Glide"},
                 osc("oscA", "NES Pulse", 0.85) + duty("oscA", 0) + noFilter() + chipVoice() +
                     amp(0.0, 1.2, 0.7, 0.1) + vibrato(4, 6.2, 0.2, 0.1) + crunchReady() +
                     chipEcho("1/8 D", 0.0, 0.0) + crunchEcho(1) + mod(3, "Macro 3", "LFO 1 Depth", 1.0) + V{{"macro3", 0.5}} +
                     mod(5, "Macro 4", "Glide", 0.12) + wheelVibrato(6) + modernChip()});

    // A game's echo channel: the same part a dotted eighth later and quieter.
    p.push_back({"NES Echo Lead", "Lead", {"Crunch", "Echo", "Vibrato", "Feedback"},
                 osc("oscA", "NES Pulse", 0.8) + duty("oscA", 2) + noFilter() + chipVoice() +
                     amp(0.0, 0.7, 0.55, 0.06) + vibrato(4, 5.5, 0.3, 0.1) + crunchReady() +
                     chipEcho("1/8 D", 0.3, 0.32) + crunchEcho(1) + mod(3, "Macro 3", "LFO 1 Depth", 1.0) + V{{"macro3", 0.5}} +
                     mod(5, "Macro 4", "Delay Feedback", 0.4) + wheelVibrato(6) + modernChip(0, 0.35)});

    p.push_back({"GB Pulse Lead", "Lead", {"Crunch", "Echo", "Vibrato", "Glide"},
                 osc("oscA", "GB Pulse", 0.8) + duty("oscA", 2) + noFilter() + chipVoice() +
                     amp(0.0, 1.0, 0.6, 0.1) + vibrato(4, 6.5, 0.22, 0.1) + seqOn(60) + lane("shape", {1, 1, 2}) +
                     crunchReady() + chipEcho("1/8 D", 0.0, 0.0) + crunchEcho(1) +
                     mod(3, "Macro 3", "LFO 1 Depth", 1.0) + V{{"macro3", 0.5}} + mod(5, "Macro 4", "Glide", 0.12) + wheelVibrato(6) +
                     modernChip()});

    p.push_back({"GB Wave Lead", "Lead", {"Crunch", "Echo", "Vibrato", "Glide"},
                 osc("oscA", "GB Wave", 0.85) + oscSet("oscA", "shape", 6) + noFilter() + chipVoice() +
                     amp(0.0, 0.8, 0.75, 0.08) + vibrato(4, 6.0, 0.25, 0.1) + crunchReady() +
                     chipEcho("1/8 D", 0.0, 0.0) + crunchEcho(1) + mod(3, "Macro 3", "LFO 1 Depth", 1.0) + V{{"macro3", 0.5}} +
                     mod(5, "Macro 4", "Glide", 0.12) + wheelVibrato(6) + modernChip()});

    // Rob Hubbard's lead: a pulse whose width sweeps slowly, a late vibrato and a little portamento.
    p.push_back({"C64 Hubbard Lead", "Lead", {"Brightness", "Echo", "PWM", "Vibrato"},
                 osc("oscA", "SID Pulse", 0.85) + oscSet("oscA", "pw", 0.35) + filter("SID LP", 5200, 0.25, 0, 0.2) +
                     chipVoice(0.3) + mono("Legato", 0.04) + amp(0.003, 0.5, 0.8, 0.15) + vibrato(5, 6.0, 0.35, 0.11) +
                     V{{"lfo2.shape", "Triangle"}, {"lfo2.sync", "Off"}, {"lfo2.rate", 0.7}, {"lfo2.retrig", "Off"}} +
                     mod(1, "LFO 2", "Osc A PW", 0.35) + mod(2, "Macro 1", "Cutoff", 0.35) + V{{"macro3", 0.5}} +
                     chipEcho("1/8 D", 0.0, 0.0) + mod(3, "Macro 2", "Delay Mix", 0.45) +
                     mod(4, "Macro 3", "LFO 2 Depth", 1.0) + mod(6, "Macro 4", "LFO 1 Depth", 1.0) + V{{"macro4", 0.5}} +
                     wheelVibrato(7) + modernChip()});

    // Oscillator 2 hard-synced to 1, its pitch swept down by the mod envelope: the SID's sync lead.
    p.push_back({"C64 Sync Lead", "Lead", {"Brightness", "Echo", "Sweep", "Vibrato"},
                 osc("oscA", "SID Saw", 0.0) + osc("oscB", "SID Saw", 0.85) + V{{"oscB.sync", "On"}} +
                     oscPitch("oscB", 1, 3) + filter("SID LP", 6000, 0.2, 0, 0.3) + chipVoice(0.3) +
                     mono("Legato", 0.03) + amp(0.002, 0.6, 0.8, 0.15) + menv(0.0, 0.35, 0.15, 0.3) +
                     mod(1, "Mod Env", "Osc B Pitch", 0.55) + mod(2, "Macro 1", "Cutoff", 0.35) + V{{"macro3", 0.5}} +
                     chipEcho("1/8 D", 0.0, 0.0) + mod(3, "Macro 2", "Delay Mix", 0.45) +
                     mod(4, "Macro 3", "Mod Env Depth", 1.0) + vibrato(5, 5.8, 0.4, 0.09) +
                     mod(6, "Macro 4", "LFO 1 Depth", 1.0) + V{{"macro4", 0.5}} + wheelVibrato(7) + modernChip()});

    // The SID's pulse+saw combined waveform: nasal and buzzy, like nothing else.
    p.push_back({"C64 Combo Lead", "Lead", {"Brightness", "Echo", "Width", "Vibrato"},
                 osc("oscA", "SID Combo", 0.9) + oscSet("oscA", "shape", 2) + oscSet("oscA", "pw", 0.2) +
                     filter("SID LP", 4500, 0.3, 0, 0.3) + chipVoice(0.3) + amp(0.002, 0.6, 0.85, 0.12) +
                     vibrato(4, 6.0, 0.3, 0.1) + mod(1, "Macro 1", "Cutoff", 0.35) + chipEcho("1/8 D", 0.0, 0.0) +
                     mod(2, "Macro 2", "Delay Mix", 0.45) + mod(3, "Macro 3", "Osc A PW", 0.5) +
                     mod(5, "Macro 4", "LFO 1 Depth", 1.0) + V{{"macro4", 0.5}} + wheelVibrato(6) + modernChip()});

    // The AY's square with its logarithmic volume steps (Spectrum, Amstrad, Atari ST).
    p.push_back({"AY Square Lead", "Lead", {"Crunch", "Echo", "Vibrato", "Glide"},
                 osc("oscA", "PSG Square", 0.75) + noFilter() + chipVoice() + amp(0.0, 1.1, 0.6, 0.1) +
                     vibrato(4, 5.0, 0.3, 0.1) + crunchReady() + chipEcho("1/8 D", 0.0, 0.0) + crunchEcho(1) +
                     mod(3, "Macro 3", "LFO 1 Depth", 1.0) + V{{"macro3", 0.5}} + mod(5, "Macro 4", "Glide", 0.12) + wheelVibrato(6) +
                     modernChip()});

    // The Mega Drive lead: operator 1 feeding back on itself into a carrier (a saw-like YM2612 tone).
    p.push_back({"Genesis Lead", "Lead", {"Brightness", "Space", "Feedback", "Vibrato"},
                 osc("oscA", "FM", 0.9) + fm(5, 0.55, "Genesis") + op(1, 1, 0.8, 0.002, 0.6, 0.6, 0.2, 0.4) +
                     op(2, 1, 1.0, 0.001, 1.5, 0.85, 0.2, 0.2) + op(3, 2, 0.45, 0.001, 0.3, 0.2, 0.2, 0.3) +
                     op(4, 1, 0.55, 0.001, 1.0, 0.8, 0.2, 0.2) + noFilter() + chipVoice(0.4) +
                     amp(0.001, 1.0, 1.0, 0.15) + vibrato(4, 5.6, 0.3, 0.09) +
                     mod(1, "Macro 1", "Op 1 Level", 0.25) + mod(2, "Macro 2", "Reverb Mix", 0.35) +
                     mod(3, "Macro 3", "FM Feedback", 0.4) + mod(5, "Macro 4", "LFO 1 Depth", 1.0) + V{{"macro4", 0.5}} +
                     wheelVibrato(6) + hall(0.5, 1.8, 0.0) + modernSynth(0.45)});

    // An AdLib card's 2-operator lead (OPL2 half-sine waves).
    p.push_back({"AdLib Lead", "Lead", {"Brightness", "Space", "Bite", "Vibrato"},
                 osc("oscA", "FM", 0.9) + fm(5, 0.3, "OPL") +
                     op(1, 1, 0.75, 0.001, 0.8, 0.5, 0.2, 0.3, 0, "Half Sine") +
                     op(2, 1, 1.0, 0.001, 1.6, 0.75, 0.2, 0.2, 0, "Abs Sine") + op(3, 1, 0.0, 0.001, 1, 0, 0.2) +
                     op(4, 1, 0.0, 0.001, 1, 0, 0.2) + noFilter() + chipVoice(0.4) + amp(0.001, 1.0, 1.0, 0.12) +
                     vibrato(4, 6.0, 0.25, 0.09) + mod(1, "Macro 1", "Op 1 Level", 0.25) +
                     mod(2, "Macro 2", "Reverb Mix", 0.35) + mod(3, "Macro 3", "FM Feedback", 0.5) +
                     mod(5, "Macro 4", "LFO 1 Depth", 1.0) + V{{"macro4", 0.5}} + wheelVibrato(6) + hall(0.4, 1.4, 0.0) +
                     modernSynth(0.45)});

    // The Minimoog: three oscillators, the ladder and glide.
    p.push_back({"Mini Lead", "Lead", {"Brightness", "Space", "Resonance", "Glide"},
                 osc("oscA", "Saw", 0.8) + osc("oscB", "Saw", 0.7) + oscPitch("oscB", 0, 0, 7) + sub(0.25, "Square") +
                     mono("Legato", 0.06) + filter("Ladder", 1800, 0.35, 0.35, 0.4, 0.2) + fenv(0.0, 0.4, 0.45, 0.3) +
                     amp(0.003, 0.5, 0.9, 0.18) + vibrato(4, 5.5, 0.45, 0.09) + V{{"voice.drift", 0.25}} +
                     brightSpace(1) + mod(5, "Macro 3", "Resonance", 0.45) + mod(6, "Macro 4", "Glide", 0.2) +
                     wheelVibrato(7) + mod(8, "Aftertouch", "Cutoff", 0.2) + pingPong("1/8 D", 0.3, 0.0, 0.5) +
                     hall(0.6, 2.2, 0.0) + modernSynth()});

    // The Prophet-5's sync lead: oscillator B synced to A, swept by the filter envelope (The Cars).
    p.push_back({"Sync Lead", "Lead", {"Brightness", "Space", "Sweep", "Glide"},
                 osc("oscA", "Saw", 0.25) + osc("oscB", "Saw", 0.85) + V{{"oscB.sync", "On"}} + oscPitch("oscB", 1, 0) +
                     mono("Legato", 0.03) + filter("Ladder", 5000, 0.15, 0.15, 0.4) + fenv(0, 0.5, 0.4, 0.3) +
                     amp(0.002, 0.5, 0.9, 0.18) + menv(0.0, 0.45, 0.25, 0.3) +
                     mod(5, "Filter Env", "Osc B Pitch", 0.5) + vibrato(4, 5.5, 0.4, 0.08) + brightSpace(1) +
                     mod(6, "Macro 3", "Env Amount", 0.3) + mod(7, "Macro 4", "Glide", 0.2) + wheelVibrato(8) +
                     pingPong("1/8 D", 0.3, 0.0, 0.5) + hall(0.6, 2.0, 0.0) + V{{"voice.drift", 0.2}} +
                     modernSynth()});

    // The MS-20's filter close to screaming: the darksynth lead.
    p.push_back({"MS Screamer", "Lead", {"Brightness", "Space", "Scream", "Drive"},
                 osc("oscA", "Saw", 0.8) + osc("oscB", "Pulse", 0.6) + oscSet("oscB", "pw", 0.3) +
                     oscPitch("oscB", 0, 0, -9) + mono("Legato", 0.04) + filter("MS-20 LP", 1400, 0.72, 0.3, 0.4, 0.35) +
                     fenv(0.0, 0.45, 0.35, 0.3) + amp(0.002, 0.6, 0.85, 0.2) + vibrato(4, 5.5, 0.4, 0.08) +
                     brightSpace(1, 0.35) + mod(5, "Macro 3", "Resonance", 0.25) + mod(6, "Macro 4", "Filter Drive", 0.6) +
                     wheelVibrato(7) + pingPong("1/8 D", 0.3, 0.0, 0.5) + hall(0.6, 2.4, 0.0) +
                     V{{"voice.drift", 0.2}} + modernSynth()});

    // Modern: a chip lead the way chiptune records make them now (doubled, wide, echoed, glued).
    p.push_back({"Neon Pulse Lead", "Lead", {"Crunch", "Space", "Vibrato", "Glide"},
                 osc("oscA", "NES Pulse", 0.8) + duty("oscA", 1) + unison("oscA", 2, 0.12, 0.8, 0.5) +
                     osc("oscB", "NES Pulse", 0.3) + duty("oscB", 0) + oscPitch("oscB", 1) +
                     filter("Ladder", 9000, 0.1, 0, 0.2) + chipVoice(0.4) + mono("Legato", 0.03, "Legato") +
                     amp(0.001, 0.8, 0.75, 0.2) + vibrato(4, 5.6, 0.3, 0.1) + seqOn(60) + lane("shape", {2, 1}) +
                     crunchReady() + mod(1, "Macro 1", "Lo-Fi Mix", 1.0) + mod(2, "Macro 2", "Reverb Mix", 0.35) +
                     mod(3, "Macro 2", "Delay Mix", 0.3) + mod(5, "Macro 3", "LFO 1 Depth", 1.0) + V{{"macro3", 0.5}} +
                     mod(6, "Macro 4", "Glide", 0.12) + wheelVibrato(7) + pingPong("1/8 D", 0.32, 0.18, 0.4, 6000) +
                     hall(0.65, 2.4, 0.16) + era(1.0) + modernChip(0.0, 0.3)});

    // Modern: the synthwave lead (detuned saws, delay throws, a big hall).
    p.push_back({"Outrun Lead", "Lead", {"Brightness", "Space", "Detune", "Glide"},
                 osc("oscA", "Saw", 0.8) + unison("oscA", 5, 0.22, 0.65, 0.8) + osc("oscB", "Saw", 0.3) +
                     oscPitch("oscB", 1) + filter("Juno", 5500, 0.12, 0.2, 0.3) + fenv(0.0, 0.5, 0.5, 0.4) +
                     amp(0.004, 0.6, 0.85, 0.35) + vibrato(4, 5.3, 0.45, 0.08) + junoChorus(1, 0.35) +
                     pingPong("1/4 D", 0.35, 0.22, 0.45) + hall(0.75, 3.5, 0.22) + brightSpace(1) +
                     mod(5, "Macro 3", "Osc A Detune", 0.45) + mod(6, "Macro 4", "Glide", 0.15) + wheelVibrato(7) +
                     mono("Legato", 0.02) + era(0.85) + modernSynth(0.35)});

    // =========================================================================================
    // Bass
    // =========================================================================================

    // The NES triangle: no volume control, so every note is full until it stops.
    p.push_back({"NES Triangle Bass", "Bass", {"Crunch", "Click", "Glide", "Sub"},
                 osc("oscA", "NES Triangle", 0.9) + osc("oscB", "NES Noise", 0.0) + oscPitch("oscB", 2) + noFilter() +
                     chipVoice(0.0) + amp(0.0, 0.3, 1.0, 0.03) + menv(0.0, 0.025, 0.0, 0.02) + crunchReady() +
                     mod(1, "Macro 1", "Lo-Fi Mix", 1.0) + mod(2, "Mod Env", "Osc B Level", 0.35) +
                     mod(5, "Macro 2", "Mod Env Depth", 0.75) + V{{"macro2", 0.0}} +
                     mod(3, "Macro 3", "Glide", 0.12) + sub(0.0, "Chip Tri") + mod(4, "Macro 4", "Sub Level", 0.5) +
                     modernBass(0.55)});

    p.push_back({"NES Pulse Bass", "Bass", {"Crunch", "Echo", "Glide", "Pluck"},
                 osc("oscA", "NES Pulse", 0.8) + duty("oscA", 2) + noFilter() + chipVoice(0.3) +
                     amp(0.0, 0.35, 0.55, 0.04) + crunchReady() + chipEcho("1/8", 0.0, 0.0) + crunchEcho(1) +
                     mod(3, "Macro 3", "Glide", 0.12) + mod(4, "Macro 4", "Amp Decay", -0.1) + modernBass(0.45)});

    // The Game Boy wave channel: a saw in 4-bit samples, volume in only four steps.
    p.push_back({"GB Wave Bass", "Bass", {"Crunch", "Echo", "Glide", "Pluck"},
                 osc("oscA", "GB Wave", 0.9) + oscSet("oscA", "shape", 1) + noFilter() + chipVoice(0.3) +
                     amp(0.0, 0.45, 0.6, 0.05) + crunchReady() + chipEcho("1/8", 0.0, 0.0) + crunchEcho(1) +
                     mod(3, "Macro 3", "Glide", 0.12) + mod(4, "Macro 4", "Amp Decay", -0.1) + modernBass(0.5)});

    // The classic SID bass: a narrow pulse into the filter, snapped shut by its envelope.
    p.push_back({"C64 Filter Bass", "Bass", {"Brightness", "Resonance", "Snap", "PWM"},
                 osc("oscA", "SID Pulse", 0.9) + oscSet("oscA", "pw", 0.45) + filter("SID LP", 420, 0.55, 0.5, 0.3, 0.2) +
                     fenv(0.0, 0.2, 0.12, 0.1) + chipVoice(0.3) + amp(0.001, 0.4, 0.75, 0.06) +
                     V{{"lfo2.shape", "Triangle"}, {"lfo2.sync", "On"}, {"lfo2.div", "1 bar"}, {"lfo2.retrig", "Off"}} +
                     mod(1, "Macro 1", "Cutoff", 0.4) + mod(2, "Macro 2", "Resonance", 0.4) +
                     mod(3, "Macro 3", "Env Amount", 0.35) + mod(4, "Macro 4", "LFO 2 Depth", 0.75) +
                     mod(5, "LFO 2", "Osc A PW", 0.2) + modernBass(0.45)});

    // The AY envelope used as a waveform: the Atari ST and Spectrum "buzzer" bass.
    p.push_back({"AY Buzz Bass", "Bass", {"Crunch", "Echo", "Glide", "Pluck"},
                 osc("oscA", "AY Buzz", 0.85) + oscSet("oscA", "shape", 0) + noFilter() + chipVoice(0.0) +
                     amp(0.0, 0.3, 1.0, 0.04) + crunchReady() + chipEcho("1/8", 0.0, 0.0) + crunchEcho(1) +
                     mod(3, "Macro 3", "Glide", 0.12) + mod(4, "Macro 4", "Amp Decay", -0.1) + modernBass(0.45)});

    // The Streets of Rage bass: a fed-back modulator on one stack, a click on the other.
    p.push_back({"Genesis Slap Bass", "Bass", {"Brightness", "Slap", "Feedback", "Decay"},
                 osc("oscA", "FM", 0.9) + fm(5, 0.45, "Genesis") + op(1, 1, 0.78, 0.001, 0.28, 0.25, 0.1, 0.5) +
                     op(2, 1, 1.0, 0.001, 0.9, 0.55, 0.1, 0.2) + op(3, 3, 0.6, 0.001, 0.07, 0.0, 0.05, 0.6) +
                     op(4, 1, 0.75, 0.001, 0.45, 0.35, 0.1, 0.2) + noFilter() + chipVoice(0.4) +
                     amp(0.001, 1.0, 1.0, 0.08) + mod(1, "Macro 1", "Op 1 Level", 0.2) +
                     mod(2, "Macro 2", "Op 3 Level", 0.3) + mod(3, "Macro 3", "FM Feedback", 0.4) +
                     mod(4, "Macro 4", "Amp Release", 0.1) + modernBass(0.4)});

    // The TX81Z's famous bass: round, with a soft pluck on top.
    p.push_back({"DX Lately Bass", "Bass", {"Brightness", "Pluck", "Feedback", "Decay"},
                 osc("oscA", "FM", 0.9) + fm(5, 0.25, "DX") + op(1, 1, 0.68, 0.001, 0.4, 0.25, 0.15, 0.5) +
                     op(2, 1, 1.0, 0.001, 1.6, 0.7, 0.15, 0.2) + op(3, 2, 0.55, 0.001, 0.12, 0.0, 0.1, 0.6) +
                     op(4, 0, 0.6, 0.001, 0.8, 0.6, 0.15, 0.2) + noFilter() + chipVoice(0.5) +
                     amp(0.001, 1.0, 1.0, 0.1) + mod(1, "Macro 1", "Op 1 Level", 0.2) +
                     mod(2, "Macro 2", "Op 3 Level", 0.3) + mod(3, "Macro 3", "FM Feedback", 0.4) +
                     mod(4, "Macro 4", "Amp Release", 0.1) + modernBass(0.35)});

    // The Juno bass: pulse plus the square sub an octave down.
    p.push_back({"Juno Bass", "Bass", {"Brightness", "Resonance", "Snap", "Sub"},
                 osc("oscA", "Pulse", 0.8) + oscSet("oscA", "pw", 0.3) + sub(0.6, "Square") +
                     filter("Juno", 520, 0.2, 0.35, 0.4) + fenv(0.0, 0.25, 0.2, 0.15) + amp(0.001, 0.4, 0.75, 0.08) +
                     mod(1, "Macro 1", "Cutoff", 0.4) + mod(2, "Macro 2", "Resonance", 0.4) +
                     mod(3, "Macro 3", "Env Amount", 0.3) + mod(4, "Macro 4", "Sub Level", 0.4) +
                     V{{"voice.drift", 0.1}} + modernBass(0.3)});

    p.push_back({"Mini Bass", "Bass", {"Brightness", "Resonance", "Snap", "Drive"},
                 osc("oscA", "Saw", 0.8) + osc("oscB", "Pulse", 0.6) + oscPitch("oscB", -1, 0, 5) +
                     mono("Mono", 0.0) + filter("Ladder", 380, 0.3, 0.45, 0.4, 0.3) + fenv(0.0, 0.28, 0.2, 0.12) +
                     amp(0.001, 0.4, 0.8, 0.08) + mod(1, "Macro 1", "Cutoff", 0.4) +
                     mod(2, "Macro 2", "Resonance", 0.45) + mod(3, "Macro 3", "Env Amount", 0.3) +
                     mod(4, "Macro 4", "Filter Drive", 0.6) + V{{"voice.drift", 0.2}} + modernBass(0.3)});

    // Modern: the synthwave eighth-note bass, pumping against the kick.
    p.push_back({"Night Drive Bass", "Bass", {"Brightness", "Pump", "Snap", "Sub"},
                 osc("oscA", "Saw", 0.8) + unison("oscA", 2, 0.08, 0.7, 0.3) + sub(0.45, "Sine") +
                     filter("Ladder", 650, 0.22, 0.35, 0.4, 0.2) + fenv(0.0, 0.22, 0.25, 0.15) +
                     amp(0.001, 0.4, 0.85, 0.08) + pump("1/4", 0.45, 0.5) + mod(1, "Macro 1", "Cutoff", 0.4) +
                     mod(2, "Macro 2", "Pump Depth", 0.5) + mod(3, "Macro 3", "Env Amount", 0.3) +
                     mod(4, "Macro 4", "Sub Level", 0.4) + era(1.0) + modernBass(0.35)});

    // Modern: the darksynth bass (detuned saws, MS-20 filter, drive).
    p.push_back({"Darksynth Bass", "Bass", {"Brightness", "Growl", "Snap", "Drive"},
                 osc("oscA", "Saw", 0.8) + unison("oscA", 3, 0.12, 0.7, 0.3) + osc("oscB", "Pulse", 0.5) +
                     oscPitch("oscB", -1) + filter("MS-20 LP", 700, 0.45, 0.35, 0.4, 0.4) + fenv(0.0, 0.3, 0.3, 0.2) +
                     amp(0.001, 0.5, 0.85, 0.1) + dist("Tube", 0.35, 0.45, 0.7) + mod(1, "Macro 1", "Cutoff", 0.4) +
                     mod(2, "Macro 2", "Resonance", 0.3) + mod(3, "Macro 3", "Env Amount", 0.3) +
                     mod(4, "Macro 4", "Dist Drive", 0.5) + mono("Mono", 0.0) + era(1.0) + modernBass(0.4)});

    // Modern: the triangle bass with a sub under it and the attack of a pulse on top.
    p.push_back({"Neon Chip Bass", "Bass", {"Crunch", "Pump", "Glide", "Pluck"},
                 osc("oscA", "NES Triangle", 0.9) + osc("oscB", "NES Pulse", 0.25) + duty("oscB", 0) +
                     oscPitch("oscB", 1) + filter("Ladder", 3500, 0.1, 0.3, 0.3) + fenv(0.0, 0.15, 0.1, 0.1) +
                     chipVoice(0.3) + amp(0.0, 0.5, 0.85, 0.05) + pump("1/4", 0.0, 0.5) + crunchReady() +
                     mod(1, "Macro 1", "Lo-Fi Mix", 1.0) + mod(2, "Macro 2", "Pump Depth", 0.5) +
                     mod(3, "Macro 3", "Glide", 0.12) + mod(4, "Macro 4", "Osc B Level", 0.4) + era(1.0) +
                     modernBass(0.5)});

    // =========================================================================================
    // Pads
    // =========================================================================================

    // The Juno-60 string patch: saw and sub through the IR3109, chorus I.
    p.push_back({"Juno Strings", "Pad", {"Brightness", "Space", "Chorus", "Attack"},
                 osc("oscA", "Saw", 0.8) + sub(0.25, "Square") + filter("Juno", 3400, 0.1, 0.1, 0.3) +
                     fenv(0.4, 1.5, 0.7, 0.8) + amp(0.35, 1.0, 0.9, 0.9) + junoChorus(1, 0.5) +
                     hall(0.7, 3.2, 0.0) + brightSpace(1) + mod(5, "Macro 3", "Chorus Mix", 0.4) +
                     mod(6, "Macro 4", "Amp Attack", 0.4) + V{{"voice.drift", 0.15}} + modernSynth(0.45)});

    // A PWM pad through chorus II: the Juno's widest, most liquid setting.
    p.push_back({"Juno Pad", "Pad", {"Brightness", "Space", "PWM", "Attack"},
                 osc("oscA", "Pulse", 0.85) + oscSet("oscA", "pw", 0.35) + sub(0.15, "Square") +
                     filter("Juno", 2200, 0.15, 0.1, 0.3) + amp(0.6, 1.5, 0.9, 1.2) +
                     V{{"lfo1.shape", "Triangle"}, {"lfo1.sync", "Off"}, {"lfo1.rate", 0.8}, {"lfo1.retrig", "Off"}} +
                     mod(5, "LFO 1", "Osc A PW", 0.35) + V{{"macro3", 0.5}} + junoChorus(2, 0.55) + hall(0.75, 4.0, 0.0) + brightSpace(1) +
                     mod(6, "Macro 3", "LFO 1 Depth", 1.0) + mod(7, "Macro 4", "Amp Attack", 0.4) +
                     V{{"voice.drift", 0.15}} + modernSynth(0.45)});

    p.push_back({"Jupiter Pad", "Pad", {"Brightness", "Space", "Motion", "Attack"},
                 osc("oscA", "Saw", 0.75) + osc("oscB", "Saw", 0.7) + oscPitch("oscB", 0, 0, 9) +
                     filter("Ladder", 2400, 0.15, 0.15, 0.3) + fenv(0.8, 2.0, 0.6, 1.0) + amp(0.5, 1.5, 0.9, 1.4) +
                     V{{"lfo2.shape", "Sine"}, {"lfo2.sync", "Off"}, {"lfo2.rate", 0.15}, {"lfo2.retrig", "Off"}} +
                     mod(5, "LFO 2", "Cutoff", 0.06) + V{{"macro3", 0.5}} + chorus(0.35, 0.5, 0.35) + hall(0.8, 4.5, 0.0) + brightSpace(1) +
                     mod(6, "Macro 3", "LFO 2 Depth", 1.0) + mod(7, "Macro 4", "Amp Attack", 0.5) +
                     V{{"voice.drift", 0.2}} + modernSynth(0.45)});

    // The Oberheim pad: 12 dB SEM filter, saw and pulse, a slow phaser.
    p.push_back({"OB Pad", "Pad", {"Brightness", "Space", "Phaser", "Attack"},
                 osc("oscA", "Saw", 0.75) + osc("oscB", "Pulse", 0.6) + oscSet("oscB", "pw", 0.2) +
                     oscPitch("oscB", 0, 0, -8) + filter("SEM LP", 1800, 0.2, 0.15, 0.3) + fenv(0.6, 1.8, 0.6, 1.0) +
                     amp(0.45, 1.5, 0.9, 1.2) + V{{"phaser.on", "On"}, {"phaser.rate", 0.12}, {"phaser.depth", 0.6},
                                                  {"phaser.feedback", 0.4}, {"phaser.mix", 0.35}} +
                     hall(0.75, 3.8, 0.0) + brightSpace(1) + mod(5, "Macro 3", "Phaser Mix", 0.4) +
                     mod(6, "Macro 4", "Amp Attack", 0.4) + V{{"voice.drift", 0.2}} + modernSynth(0.45)});

    // A string machine (Solina, ARP Omni): saws at two octaves through its three-phase ensemble.
    p.push_back({"Solina Strings", "Pad", {"Brightness", "Space", "Ensemble", "Attack"},
                 osc("oscA", "Saw", 0.7) + osc("oscB", "Saw", 0.45) + oscPitch("oscB", 1) +
                     filter("SEM LP", 5200, 0.05, 0, 0.2) + amp(0.3, 1.0, 1.0, 0.9) +
                     chorus(0.6, 0.7, 0.65, "String") + hall(0.7, 3.0, 0.0) + brightSpace(1, 0.3) +
                     mod(5, "Macro 3", "Chorus Mix", 0.35) + mod(6, "Macro 4", "Amp Attack", 0.4) +
                     V{{"voice.drift", 0.1}} + modernSynth(0.45)});

    // The CS-80 pad from the Blade Runner end titles: slow, warm, huge.
    p.push_back({"CS Vangelis Pad", "Pad", {"Brightness", "Space", "Swell", "Vibrato"},
                 osc("oscA", "Saw", 0.75) + osc("oscB", "Pulse", 0.55) + oscSet("oscB", "pw", 0.25) +
                     oscPitch("oscB", 0, 0, 6) + filter("SEM LP", 1500, 0.2, 0.25, 0.3) + fenv(1.2, 2.5, 0.5, 2.0) +
                     amp(0.9, 2.0, 0.9, 2.2) + vibrato(4, 4.8, 0.8, 0.06) + mod(5, "Aftertouch", "Cutoff", 0.25) +
                     chorus(0.3, 0.55, 0.4) + hall(0.95, 7.0, 0.0, 0.5) + brightSpace(1) +
                     mod(6, "Macro 3", "Env Amount", 0.3) + mod(7, "Macro 4", "LFO 1 Depth", 1.0) + V{{"macro4", 0.5}} +
                     V{{"voice.drift", 0.25}} + modernSynth(0.55)});

    // The SID's filter swept by a slow LFO under a pulse chord (the C64 pad).
    p.push_back({"C64 Sweep Pad", "Pad", {"Brightness", "Resonance", "Sweep", "Echo"},
                 osc("oscA", "SID Saw", 0.8) + osc("oscB", "SID Pulse", 0.6) + oscSet("oscB", "pw", 0.25) +
                     oscPitch("oscB", 0, 0, 7) + filter("SID LP", 1200, 0.55, 0.0, 0.2) + chipVoice(0.3) +
                     amp(0.25, 1.0, 0.9, 0.6) +
                     V{{"lfo2.shape", "Triangle"}, {"lfo2.sync", "On"}, {"lfo2.div", "2 bars"}, {"lfo2.retrig", "Off"}} +
                     mod(5, "LFO 2", "Cutoff", 0.18) + mod(1, "Macro 1", "Cutoff", 0.35) +
                     mod(2, "Macro 2", "Resonance", 0.35) + mod(3, "Macro 3", "LFO 2 Depth", 1.0) + V{{"macro3", 0.5}} +
                     chipEcho("1/4 D", 0.25, 0.0) + mod(4, "Macro 4", "Delay Mix", 0.4) + modernChip(0, 0.5)});

    // FM glass: a bell-like attack melting into a sustained, slowly breathing body.
    p.push_back({"DX Glass Pad", "Pad", {"Shine", "Space", "Motion", "Attack"},
                 osc("oscA", "FM", 0.85) + fm(5, 0.0, "DX") + op(1, 3, 0.55, 0.3, 2.5, 0.35, 1.5, 0.3, 0.1667) +
                     op(2, 1, 0.95, 0.4, 3.0, 0.85, 2.0, 0.2) + op(3, 2, 0.45, 0.8, 3.0, 0.4, 2.0, 0.3) +
                     op(4, 1, 0.8, 0.6, 3.0, 0.8, 2.2, 0.2) + opDetune(4, 7) + noFilter() + amp(0.2, 2.0, 1.0, 2.2) +
                     chorus(0.3, 0.45, 0.35) + hall(0.85, 5.0, 0.0) + mod(1, "Macro 1", "Op 1 Level", 0.2) +
                     mod(2, "Macro 2", "Reverb Mix", 0.4) +
                     V{{"lfo2.shape", "Sine"}, {"lfo2.sync", "Off"}, {"lfo2.rate", 0.2}, {"lfo2.retrig", "Off"}} +
                     mod(3, "LFO 2", "Op 3 Level", 0.08) + mod(4, "Macro 3", "LFO 2 Depth", 1.0) + V{{"macro3", 0.5}} +
                     mod(5, "Macro 4", "Amp Attack", 0.5) + V{{"voice.drift", 0.0}} + modernSynth(0.5)});

    // The 80s choir (Emulator and Fairlight "aah"): formant-filtered saws, on a worn tape.
    p.push_back({"Cassette Choir", "Pad", {"Vowel", "Space", "Wobble", "Attack"},
                 osc("oscA", "Saw", 0.75) + unison("oscA", 3, 0.15, 0.6, 0.5) + noise(0.05, 0.5) +
                     filter("Vowel", 760, 0.45, 0, 0) + amp(0.45, 1.5, 0.9, 1.2) + chorus(0.4, 0.5, 0.35) +
                     tape(0.45, 0.3, 0.4, 0.15) + hall(0.8, 4.0, 0.0) + brightSpace(1, 0.5) +
                     mod(5, "Macro 3", "Tape Wow", 0.5) + mod(6, "Macro 4", "Amp Attack", 0.5) +
                     mod(7, "Key", "Amp", -1.0) + vibrato(8, 5.0, 0.5, 0.05) + modernSynth(0.4)});

    // Modern: a chip pad (hollow Game Boy waves stacked, chorused, reverbed).
    p.push_back({"Bit Pad", "Pad", {"Crunch", "Space", "Detune", "Attack"},
                 osc("oscA", "GB Wave", 0.85) + oscSet("oscA", "shape", 7) + unison("oscA", 4, 0.2, 0.75, 0.7) +
                     filter("Ladder", 7000, 0.1, 0, 0.2) + chipVoice(0.3) + amp(0.4, 1.5, 0.9, 1.2) +
                     junoChorus(1, 0.4) + hall(0.8, 4.5, 0.3) + crunchReady() + mod(1, "Macro 1", "Lo-Fi Mix", 1.0) +
                     mod(2, "Macro 2", "Reverb Mix", 0.4) + mod(3, "Macro 3", "Osc A Detune", 0.4) +
                     mod(4, "Macro 4", "Amp Attack", 0.5) + era(1.0) + modernChip(0.0, 0.3)});

    // Modern: the synthwave sunset pad (wide saws, chorus, a long hall, pumping).
    p.push_back({"Sunset Pad", "Pad", {"Brightness", "Space", "Pump", "Attack"},
                 osc("oscA", "Saw", 0.75) + unison("oscA", 5, 0.25, 0.7, 0.75) + osc("oscB", "Saw", 0.4) +
                     oscPitch("oscB", 1) + unison("oscB", 3, 0.2, 0.6, 0.8) + filter("Juno", 2600, 0.12, 0.1, 0.3) +
                     amp(0.6, 1.5, 0.9, 1.5) + junoChorus(1, 0.4) + hall(0.85, 5.5, 0.28) + pump("1/4", 0.0, 0.55) +
                     brightSpace(1) + mod(5, "Macro 3", "Pump Depth", 0.55) + mod(6, "Macro 4", "Amp Attack", 0.5) +
                     V{{"voice.drift", 0.15}} + era(0.9) + modernSynth(0.35)});

    // Modern: vaporwave (a slow pad slipping on worn tape, through an old sampler).
    p.push_back({"Vapor Pad", "Pad", {"Brightness", "Space", "Wobble", "Crunch"},
                 osc("oscA", "Saw", 0.7) + osc("oscB", "Triangle", 0.6) + oscPitch("oscB", 0, 0, -12) +
                     filter("SEM LP", 1500, 0.15, 0, 0.3) + amp(0.8, 2.0, 0.9, 1.8) + chorus(0.25, 0.6, 0.4) +
                     tape(0.7, 0.35, 0.6, 0.25) + lofi(10, 22050, 0.0) + hall(0.85, 5.0, 0.3) + brightSpace(1) +
                     mod(5, "Macro 3", "Tape Wow", 0.3) + mod(6, "Macro 4", "Lo-Fi Mix", 1.0) + era(0.7) +
                     modernSynth(0.3)});

    // =========================================================================================
    // Keys
    // =========================================================================================

    // The DX7's E.Piano: two stacks, a 14:1 tine and a 1:1 body; velocity brightens the tine.
    p.push_back({"DX Tine EP", "Keys", {"Tine", "Space", "Chorus", "Release"},
                 osc("oscA", "FM", 0.85) + fm(5, 0.0, "DX") + op(1, 14, 0.5, 0.001, 0.28, 0.0, 0.2, 0.8) +
                     op(2, 1, 0.92, 0.001, 3.5, 0.15, 0.4, 0.4) + op(3, 1, 0.5, 0.001, 1.6, 0.2, 0.3, 0.6) +
                     op(4, 1, 0.9, 0.001, 4.0, 0.2, 0.4, 0.4) + opDetune(3, 3) + noFilter() + V{{"voice.drift", 0.0}} +
                     amp(0.001, 2.0, 1.0, 0.4) + V{{"voice.velocity", 0.6}} +
                     mod(1, "Macro 1", "Op 1 Level", 0.25) + mod(2, "Macro 2", "Reverb Mix", 0.35) +
                     chorus(0.6, 0.35, 0.0) + mod(3, "Macro 3", "Chorus Mix", 0.45) +
                     mod(4, "Macro 4", "Amp Release", 0.4) + hall(0.6, 2.4, 0.0) + modernSynth(0.4)});

    p.push_back({"DX Bells", "Keys", {"Shine", "Space", "Decay", "Detune"},
                 osc("oscA", "FM", 0.85) + fm(5, 0.0, "DX") + op(1, 3, 0.62, 0.001, 2.5, 0.0, 2.5, 0.5, 0.1667) +
                     op(2, 1, 0.95, 0.001, 6.0, 0.0, 4.0, 0.3) + op(3, 7, 0.4, 0.001, 0.9, 0.0, 1.0, 0.5) +
                     op(4, 2, 0.6, 0.001, 3.0, 0.0, 2.5, 0.3) + opDetune(4, 4) + noFilter() + V{{"voice.drift", 0.0}} +
                     amp(0.001, 6.0, 1.0, 4.0) + hall(0.75, 3.5, 0.0) + mod(1, "Macro 1", "Op 1 Level", 0.2) +
                     mod(2, "Macro 2", "Reverb Mix", 0.4) + mod(3, "Macro 3", "Amp Release", 0.5) +
                     mod(4, "Macro 4", "Op 3 Level", 0.25) + modernSynth(0.5)});

    // An FM organ: four carriers at drawbar ratios on an AdLib card's waves.
    p.push_back({"AdLib Organ", "Keys", {"Drawbars", "Space", "Vibrato", "Click"},
                 osc("oscA", "FM", 0.85) + fm(8, 0.0, "OPL") + op(1, 0, 0.75, 0.003, 1, 1.0, 0.06, 0.0) +
                     op(2, 1, 0.9, 0.003, 1, 1.0, 0.06, 0.0) + op(3, 2, 0.75, 0.003, 1, 1.0, 0.06, 0.0, 0, "Abs Sine") +
                     op(4, 3, 0.6, 0.003, 0.15, 0.6, 0.06, 0.0) + noFilter() + chipVoice(0.2) +
                     amp(0.003, 1.0, 1.0, 0.06) + vibrato(3, 6.5, 0.0, 0.045) + mod(1, "Macro 1", "Op 3 Level", 0.2) +
                     mod(2, "Macro 2", "Reverb Mix", 0.35) + mod(4, "Macro 3", "LFO 1 Depth", 0.75) + V{{"macro3", 0.5}} +
                     mod(5, "Macro 4", "Op 4 Level", 0.3) + hall(0.5, 1.6, 0.0) + modernSynth(0.4)});

    // A Game Boy keyboard: the organ wave table with a piano's decay.
    p.push_back({"GB Pocket Piano", "Keys", {"Crunch", "Echo", "Decay", "Vibrato"},
                 osc("oscA", "GB Wave", 0.85) + oscSet("oscA", "shape", 5) + noFilter() + chipVoice(0.4) +
                     amp(0.0, 1.4, 0.0, 0.3) + crunchReady() + chipEcho("1/8 D", 0.0, 0.0) + crunchEcho(1) +
                     mod(3, "Macro 3", "Amp Decay", 0.4) + vibrato(4, 5.5, 0.3, 0.05) +
                     mod(5, "Macro 4", "LFO 1 Depth", 0.75) + V{{"macro4", 0.3}} + modernChip(0.0, 0.5)});

    // Modern: the DX piano on a worn cassette (vaporwave and lo-fi).
    p.push_back({"Vapor EP", "Keys", {"Tine", "Space", "Wobble", "Crunch"},
                 osc("oscA", "FM", 0.85) + fm(5, 0.0, "DX") + op(1, 14, 0.45, 0.001, 0.3, 0.0, 0.2, 0.7) +
                     op(2, 1, 0.92, 0.001, 3.5, 0.2, 0.5, 0.4) + op(3, 1, 0.5, 0.001, 1.6, 0.2, 0.3, 0.6) +
                     op(4, 1, 0.9, 0.001, 4.0, 0.25, 0.5, 0.4) + noFilter() + V{{"voice.drift", 0.0}} +
                     amp(0.001, 2.0, 1.0, 0.5) + chorus(0.5, 0.4, 0.35) + tape(0.6, 0.3, 0.55, 0.2) +
                     lofi(12, 22050, 0.0) + hall(0.7, 3.0, 0.22) + mod(1, "Macro 1", "Op 1 Level", 0.25) +
                     mod(2, "Macro 2", "Reverb Mix", 0.35) + mod(3, "Macro 3", "Tape Wow", 0.35) +
                     mod(4, "Macro 4", "Lo-Fi Mix", 1.0) + era(0.6) + modernSynth(0.35)});

    // =========================================================================================
    // Brass
    // =========================================================================================

    // The OB-Xa brass of "Jump": two detuned saws, the 12 dB filter opening on every chord.
    p.push_back({"OB Jump Brass", "Brass", {"Brightness", "Space", "Detune", "Swell"},
                 osc("oscA", "Saw", 0.8) + osc("oscB", "Saw", 0.75) + oscPitch("oscB", 0, 0, 11) +
                     filter("SEM LP", 1500, 0.18, 0.4, 0.4) + fenv(0.0, 0.55, 0.55, 0.3) + amp(0.005, 0.4, 0.85, 0.25) +
                     hall(0.6, 2.2, 0.0) + brightSpace(1) + mod(5, "Macro 3", "Osc B Pitch", 0.06) +
                     mod(6, "Macro 4", "Amp Attack", 0.15) + V{{"voice.drift", 0.25}} + modernSynth(0.4)});

    // The Jupiter-8 brass: the filter swells in with a slower attack than the amp.
    p.push_back({"Jupiter Brass", "Brass", {"Brightness", "Space", "Swell", "Detune"},
                 osc("oscA", "Saw", 0.8) + osc("oscB", "Saw", 0.7) + oscPitch("oscB", 0, 0, -7) + sub(0.15, "Square") +
                     filter("Ladder", 900, 0.15, 0.45, 0.4) + fenv(0.08, 0.7, 0.5, 0.35) + amp(0.03, 0.5, 0.9, 0.3) +
                     chorus(0.4, 0.4, 0.25) + hall(0.65, 2.5, 0.0) + brightSpace(1) +
                     mod(5, "Macro 3", "Amp Attack", 0.1) + mod(6, "Macro 4", "Osc B Pitch", 0.06) +
                     V{{"voice.drift", 0.2}} + modernSynth(0.4)});

    // The CS-80 brass lead of Blade Runner: a slow swell, aftertouch vibrato, a vast reverb.
    p.push_back({"CS Blade Brass", "Brass", {"Brightness", "Space", "Swell", "Vibrato"},
                 osc("oscA", "Saw", 0.8) + osc("oscB", "Pulse", 0.6) + oscSet("oscB", "pw", 0.3) +
                     oscPitch("oscB", 0, 0, 5) + filter("SEM LP", 1100, 0.2, 0.4, 0.4) + fenv(0.25, 1.2, 0.55, 0.8) +
                     amp(0.2, 1.0, 0.9, 1.0) + vibrato(4, 5.2, 0.5, 0.07) + mod(5, "Aftertouch", "LFO 1 Depth", 0.75) +
                     hall(0.95, 6.5, 0.0, 0.45) + chorus(0.3, 0.4, 0.25) + brightSpace(1) +
                     mod(6, "Macro 3", "Amp Attack", 0.4) + mod(7, "Macro 4", "LFO 1 Depth", 1.0) + V{{"macro4", 0.5}} + wheelVibrato(8) +
                     V{{"voice.drift", 0.25}} + modernSynth(0.55)});

    // FM brass on the Mega Drive: the modulator's slower attack is the brass "blat".
    p.push_back({"Genesis Brass", "Brass", {"Brightness", "Space", "Blat", "Feedback"},
                 osc("oscA", "FM", 0.9) + fm(4, 0.35, "Genesis") + op(1, 1, 0.72, 0.06, 0.5, 0.6, 0.2, 0.4) +
                     op(2, 1, 0.55, 0.04, 0.5, 0.5, 0.2, 0.4) + op(3, 1, 0.5, 0.05, 0.6, 0.5, 0.2, 0.3) +
                     op(4, 1, 1.0, 0.02, 1.0, 0.85, 0.2, 0.2) + noFilter() + chipVoice(0.4) +
                     amp(0.01, 1.0, 1.0, 0.2) + mod(1, "Macro 1", "Op 1 Level", 0.25) +
                     mod(2, "Macro 2", "Reverb Mix", 0.35) + mod(3, "Macro 3", "Op 2 Level", 0.3) +
                     mod(4, "Macro 4", "FM Feedback", 0.4) + vibrato(5, 5.5, 0.4, 0.06) + hall(0.55, 2.0, 0.0) +
                     modernSynth(0.4)});

    // Modern: stacked brass for a stadium chorus.
    p.push_back({"Stadium Brass", "Brass", {"Brightness", "Space", "Detune", "Swell"},
                 osc("oscA", "Saw", 0.8) + unison("oscA", 5, 0.18, 0.7, 0.8) + osc("oscB", "Pulse", 0.5) +
                     oscSet("oscB", "pw", 0.25) + oscPitch("oscB", -1) + filter("Juno", 1100, 0.15, 0.45, 0.4) +
                     fenv(0.04, 0.6, 0.55, 0.35) + amp(0.02, 0.5, 0.9, 0.35) + junoChorus(1, 0.3) +
                     pingPong("1/4 D", 0.25, 0.12, 0.5) + hall(0.8, 3.0, 0.2) + brightSpace(1) +
                     mod(5, "Macro 3", "Osc A Detune", 0.4) + mod(6, "Macro 4", "Amp Attack", 0.15) + era(0.9) +
                     modernSynth(0.35)});

    // =========================================================================================
    // Plucks
    // =========================================================================================

    p.push_back({"NES Pluck", "Pluck", {"Crunch", "Echo", "Decay", "Space"},
                 osc("oscA", "NES Pulse", 0.8) + duty("oscA", 0) + noFilter() + chipVoice(0.4) + amp(0.0, 0.35, 0.0, 0.1) +
                     seqOn(60) + lane("shape", {2, 1, 0}) + crunchReady() + chipEcho("1/8 D", 0.3, 0.3) + crunchEcho(1) +
                     mod(3, "Macro 3", "Amp Decay", 0.15) + hall(0.5, 1.5, 0.0) + mod(4, "Macro 4", "Reverb Mix", 0.4) +
                     modernChip()});

    p.push_back({"C64 Pluck", "Pluck", {"Brightness", "Echo", "Decay", "Resonance"},
                 osc("oscA", "SID Saw", 0.85) + filter("SID LP", 900, 0.5, 0.45, 0.3) + fenv(0.0, 0.2, 0.0, 0.15) +
                     chipVoice(0.3) + amp(0.0, 0.4, 0.0, 0.15) + chipEcho("1/8 D", 0.3, 0.3) +
                     mod(1, "Macro 1", "Cutoff", 0.35) + mod(2, "Macro 2", "Delay Mix", 0.4) +
                     mod(3, "Macro 3", "Amp Decay", 0.15) + mod(4, "Macro 4", "Resonance", 0.4) + modernChip()});

    // The synthwave arpeggio pluck: saw and sub, filter snapping shut, Juno chorus.
    p.push_back({"Juno Pluck", "Pluck", {"Brightness", "Space", "Snap", "Chorus"},
                 osc("oscA", "Saw", 0.8) + sub(0.3, "Square") + filter("Juno", 700, 0.25, 0.5, 0.4) +
                     fenv(0.0, 0.22, 0.0, 0.2) + amp(0.001, 0.5, 0.0, 0.25) + junoChorus(1, 0.4) +
                     pingPong("1/8 D", 0.3, 0.0, 0.3) + hall(0.6, 2.0, 0.0) + brightSpace(1) +
                     mod(5, "Macro 3", "Env Amount", 0.3) + mod(6, "Macro 4", "Chorus Mix", 0.4) +
                     V{{"voice.drift", 0.15}} + modernSynth(0.45)});

    // A kalimba-ish FM pluck.
    p.push_back({"FM Kalimba", "Pluck", {"Brightness", "Space", "Decay", "Knock"},
                 osc("oscA", "FM", 0.85) + fm(5, 0.0, "DX") + op(1, 3, 0.5, 0.001, 0.12, 0.0, 0.1, 0.6) +
                     op(2, 1, 0.95, 0.001, 0.7, 0.0, 0.5, 0.3) + op(3, 8, 0.4, 0.001, 0.04, 0.0, 0.05, 0.6) +
                     op(4, 2, 0.55, 0.001, 0.35, 0.0, 0.3, 0.3) + noFilter() + V{{"voice.drift", 0.0}} +
                     amp(0.001, 1.0, 1.0, 0.5) + hall(0.6, 2.0, 0.0) + mod(1, "Macro 1", "Op 1 Level", 0.2) +
                     mod(2, "Macro 2", "Reverb Mix", 0.4) + mod(3, "Macro 3", "Amp Release", 0.3) +
                     mod(4, "Macro 4", "Op 3 Level", 0.3) + modernSynth(0.45)});

    // Modern: a bright chip pluck, doubled and drowned in echoes.
    p.push_back({"Neon Pluck", "Pluck", {"Crunch", "Space", "Decay", "Detune"},
                 osc("oscA", "GB Pulse", 0.8) + duty("oscA", 1) + unison("oscA", 3, 0.12, 0.7, 0.8) +
                     filter("Ladder", 3500, 0.2, 0.4, 0.4) + fenv(0.0, 0.25, 0.0, 0.2) + chipVoice(0.4) +
                     amp(0.0, 0.45, 0.0, 0.25) + pingPong("1/8 D", 0.4, 0.25, 0.25, 6000) + hall(0.7, 2.5, 0.2) +
                     crunchReady() + mod(1, "Macro 1", "Lo-Fi Mix", 1.0) + mod(2, "Macro 2", "Reverb Mix", 0.4) +
                     mod(3, "Macro 3", "Amp Decay", 0.2) + mod(4, "Macro 4", "Osc A Detune", 0.4) + era(1.0) +
                     modernChip(0.0, 0.3)});

    // =========================================================================================
    // Arps
    // =========================================================================================

    // Hold a chord: one NES pulse steps through it at 60 Hz, the way a tracker plays chords on one channel.
    p.push_back({"NES Chord Arp", "Arp", {"Crunch", "Echo", "Speed", "Octaves"},
                 osc("oscA", "NES Pulse", 0.8) + duty("oscA", 1) + noFilter() + chipVoice(0.3) +
                     amp(0.0, 1.5, 0.5, 0.08) + chipArp(15) + crunchReady() + chipEcho("1/8 D", 0.0, 0.0) +
                     crunchEcho(1) + mod(3, "Macro 3", "Arp Rate", 1.0) + V{{"macro3", 1.0}} +
                     mod(4, "Macro 4", "Arp Octaves", 0.34) + modernChip()});

    // The SID arpeggio at PAL's 50 Hz, with the pulse width sweeping under it.
    p.push_back({"C64 Arp", "Arp", {"Brightness", "Echo", "PWM", "Octaves"},
                 osc("oscA", "SID Pulse", 0.85) + oscSet("oscA", "pw", 0.4) + filter("SID LP", 4500, 0.2, 0, 0.2) +
                     chipVoice(0.3) + amp(0.0, 1.5, 0.6, 0.1) + chipArp(50) +
                     V{{"lfo2.shape", "Triangle"}, {"lfo2.sync", "Off"}, {"lfo2.rate", 0.5}, {"lfo2.retrig", "Off"}} +
                     mod(5, "LFO 2", "Osc A PW", 0.3) + mod(1, "Macro 1", "Cutoff", 0.35) +
                     chipEcho("1/8 D", 0.0, 0.0) + mod(2, "Macro 2", "Delay Mix", 0.45) +
                     mod(3, "Macro 3", "LFO 2 Depth", 1.0) + V{{"macro3", 0.5}} + mod(4, "Macro 4", "Arp Octaves", 0.34) +
                     modernChip()});

    p.push_back({"GB Arp", "Arp", {"Crunch", "Echo", "Speed", "Octaves"},
                 osc("oscA", "GB Pulse", 0.8) + duty("oscA", 0) + noFilter() + chipVoice(0.3) +
                     amp(0.0, 1.2, 0.55, 0.08) + chipArp(7.5) + crunchReady() + chipEcho("1/8 D", 0.0, 0.0) +
                     crunchEcho(1) + mod(3, "Macro 3", "Arp Rate", 1.0) + V{{"macro3", 1.0}} +
                     mod(4, "Macro 4", "Arp Octaves", 0.34) + modernChip()});

    // The Atari ST's arpeggio on the AY square.
    p.push_back({"AY Chord Arp", "Arp", {"Crunch", "Echo", "Speed", "Octaves"},
                 osc("oscA", "PSG Square", 0.75) + noFilter() + chipVoice(0.3) + amp(0.0, 1.5, 0.55, 0.08) +
                     chipArp(12.5) + crunchReady() + chipEcho("1/8 D", 0.0, 0.0) + crunchEcho(1) +
                     mod(3, "Macro 3", "Arp Rate", 1.0) + V{{"macro3", 1.0}} +
                     mod(4, "Macro 4", "Arp Octaves", 0.34) + modernChip()});

    // The sequencer arp of 80s film scores: saw pluck in sixteenths, up and down two octaves.
    p.push_back({"Midnight Arp", "Arp", {"Brightness", "Space", "Snap", "Octaves"},
                 osc("oscA", "Saw", 0.8) + osc("oscB", "Pulse", 0.4) + oscPitch("oscB", 0, 0, 6) +
                     filter("Ladder", 900, 0.3, 0.45, 0.4) + fenv(0.0, 0.18, 0.05, 0.15) + amp(0.001, 0.3, 0.0, 0.15) +
                     arp("1/16", "Up/Down", 2, 0.6) + pingPong("1/8 D", 0.35, 0.0, 0.3) + hall(0.6, 2.5, 0.0) +
                     brightSpace(1) + mod(5, "Macro 3", "Env Amount", 0.3) + mod(6, "Macro 4", "Arp Octaves", 0.34) +
                     V{{"voice.drift", 0.15}} + modernSynth(0.45)});

    // Modern: a sixteenth-note chip arp with wide echoes and air.
    p.push_back({"Neon Arp", "Arp", {"Crunch", "Space", "Gate", "Octaves"},
                 osc("oscA", "NES Pulse", 0.8) + duty("oscA", 1) + unison("oscA", 2, 0.1, 0.8, 0.8) +
                     filter("Ladder", 6000, 0.15, 0.2, 0.3) + fenv(0.0, 0.2, 0.3, 0.2) + chipVoice(0.4) +
                     amp(0.0, 0.3, 0.35, 0.15) + arp("1/16", "Up", 2, 0.5) + pingPong("1/8 D", 0.4, 0.22, 0.25, 6000) +
                     hall(0.7, 2.5, 0.18) + crunchReady() + mod(1, "Macro 1", "Lo-Fi Mix", 1.0) +
                     mod(2, "Macro 2", "Reverb Mix", 0.4) + mod(3, "Macro 3", "Arp Gate", 0.4) +
                     mod(4, "Macro 4", "Arp Octaves", 0.34) + era(1.0) + modernChip(0.0, 0.3)});

    // =========================================================================================
    // Drums (play them at C4; higher or lower changes their pitch)
    // =========================================================================================

    // The triangle dropping two octaves in six frames, with a noise click on the first.
    p.push_back({"NES Kick", "Drums", {"Crunch", "Click", "Pitch", "Length"},
                 osc("oscA", "NES Triangle", 0.95) + osc("oscB", "NES Noise", 0.6) + noFilter() + chipVoice(0.0) +
                     amp(0.0, 0.5, 0.0, 0.02) + menv(0.0, 0.03, 0.0, 0.02) + mod(1, "Mod Env", "Osc B Level", 0.6) +
                     V{{"oscB.level", 0.0}} + seqOn(60) + lane("pitch", {0, -5, -10, -15, -19, -22, -24}) + crunchReady() + mod(2, "Macro 1", "Lo-Fi Mix", 1.0) +
                     mod(3, "Macro 2", "Mod Env Depth", 1.0) + V{{"macro2", 0.5}} + mod(4, "Macro 3", "Pitch", 0.2) +
                     mod(5, "Macro 4", "Amp Decay", 0.2) + modernChip(0.4, 0.15)});

    p.push_back({"NES Snare", "Drums", {"Crunch", "Body", "Pitch", "Length"},
                 osc("oscA", "NES Noise", 0.85) + osc("oscB", "NES Triangle", 0.5) + oscPitch("oscB", -1) + noFilter() +
                     chipVoice(0.0) + amp(0.0, 0.3, 0.0, 0.05) + seqOn(60) + lane("pitch", {0, -2, -4, -5, -6}) + crunchReady() +
                     mod(1, "Macro 1", "Lo-Fi Mix", 1.0) + mod(2, "Macro 2", "Osc B Level", 0.4) +
                     mod(3, "Macro 3", "Pitch", 0.2) + mod(4, "Macro 4", "Amp Decay", 0.2) + modernChip(0.0, 0.25)});

    // Short-mode noise: the metallic 93-step loop the NES uses for hats.
    p.push_back({"NES Hat", "Drums", {"Crunch", "Tone", "Pitch", "Length"},
                 osc("oscA", "NES Noise", 0.8) + oscSet("oscA", "shape", 1) + oscPitch("oscA", 1) + noFilter() +
                     chipVoice(0.4) + amp(0.0, 0.12, 0.0, 0.03) + crunchReady() + mod(1, "Macro 1", "Lo-Fi Mix", 1.0) +
                     mod(2, "Macro 2", "Osc A Pitch", 0.3) + mod(3, "Macro 3", "Pitch", 0.2) +
                     mod(4, "Macro 4", "Amp Decay", 0.15) + modernChip(0.0, 0.2)});

    // The SID drum: noise into the filter with a falling triangle body.
    p.push_back({"C64 Snare", "Drums", {"Brightness", "Body", "Pitch", "Length"},
                 osc("oscA", "SID Noise", 0.85) + oscPitch("oscA", 3) + osc("oscB", "SID Triangle", 0.6) +
                     oscPitch("oscB", -1) + filter("SID HP", 700, 0.3, 0, 0) + chipVoice(0.3) + amp(0.0, 0.35, 0.0, 0.05) +
                     seqOn(50) + lane("pitch", {0, -3, -6, -9, -12}) + mod(1, "Macro 1", "Cutoff", 0.3) +
                     mod(2, "Macro 2", "Osc B Level", 0.4) + mod(3, "Macro 3", "Pitch", 0.2) +
                     mod(4, "Macro 4", "Amp Decay", 0.2) + modernChip(0.0, 0.25)});

    // An analog kick: a sine swept down from two octaves above by the mod envelope.
    p.push_back({"Analog Kick", "Drums", {"Noise", "Punch", "Tune", "Length"},
                 osc("oscA", "Sine", 0.95) + noise(0.0, 0.85, true) + V{{"voice.transpose", -24.0}} +
                     filter("Ladder", 20000, 0.0, 0, 0) + amp(0.0, 0.55, 0.0, 0.08) + menv(0.0, 0.07, 0.0, 0.05) +
                     fenv(0.0, 0.025, 0.0, 0.02) + mod(1, "Mod Env", "Pitch", 0.95) +
                     mod(2, "Filter Env", "Noise Level", 0.3) + mod(3, "Macro 1", "Noise Level", 0.25) +
                     mod(4, "Macro 2", "Mod Env Depth", 0.8) + V{{"macro2", 0.6}} +
                     mod(5, "Macro 3", "Pitch", 0.25) + mod(6, "Macro 4", "Amp Decay", 0.3) +
                     V{{"voice.drift", 0.0}, {"voice.velocity", 0.6}} + modernSynth(0.1, 0.0)});

    // The Simmons tom: a sine body bending down with a breath of noise.
    p.push_back({"Simmons Tom", "Drums", {"Noise", "Space", "Bend", "Length"},
                 osc("oscA", "Sine", 0.9) + osc("oscB", "Triangle", 0.4) + noise(0.25, 0.6) +
                     V{{"voice.transpose", -12.0}} + filter("SEM LP", 3500, 0.1, 0.2, 0.3) + fenv(0.0, 0.2, 0.0, 0.1) +
                     amp(0.0, 0.7, 0.0, 0.2) + menv(0.0, 0.35, 0.0, 0.2) + mod(1, "Mod Env", "Pitch", 0.45) +
                     hall(0.6, 1.6, 0.18) + mod(2, "Macro 1", "Noise Level", 0.3) + mod(3, "Macro 2", "Reverb Mix", 0.4) +
                     mod(4, "Macro 3", "Mod Env Depth", 0.8) + V{{"macro3", 0.6}} + mod(5, "Macro 4", "Amp Decay", 0.4) +
                     V{{"voice.drift", 0.0}} + modernSynth(0.2)});

    // The 80s snare: noise and a tuned body into a big reverb cut off by its gate.
    p.push_back({"Gated Snare", "Drums", {"Snap", "Space", "Gate", "Tune"},
                 osc("oscA", "Triangle", 0.6) + noise(0.8, 0.82) + V{{"voice.transpose", -5.0}} +
                     filter("SEM HP", 180, 0.1, 0, 0) + amp(0.0, 0.25, 0.0, 0.08) + menv(0.0, 0.05, 0.0, 0.05) +
                     mod(1, "Mod Env", "Pitch", 0.35) +
                     V{{"reverb.on", "On"}, {"reverb.size", 0.75}, {"reverb.decay", 2.5}, {"reverb.mix", 0.42},
                       {"reverb.damp", 0.3}, {"reverb.lowCut", 250.0}, {"reverb.predelay", 4.0}, {"reverb.gate", 0.3}} +
                     mod(2, "Macro 1", "Noise Level", 0.2) + mod(3, "Macro 2", "Reverb Mix", 0.3) +
                     mod(4, "Macro 4", "Pitch", 0.15) + V{{"voice.drift", 0.0}} + modernSynth(0.0)});

    // A clap from three quick bursts of band-passed noise (the tracker's level lane) and a short room.
    p.push_back({"Analog Clap", "Drums", {"Tone", "Space", "Spread", "Length"},
                 noise(0.9, 0.9) + V{{"oscA.on", "Off"}} + filter("SEM BP", 1300, 0.35, 0, 0) +
                     amp(0.0, 0.3, 0.0, 0.1) + seqOn(110) +
                     lane("level", {15, 2, 15, 3, 15}) + hall(0.35, 0.9, 0.22) +
                     mod(1, "Macro 1", "Cutoff", 0.3) + mod(2, "Macro 2", "Reverb Mix", 0.4) +
                     mod(4, "Macro 4", "Amp Decay", 0.3) + V{{"voice.drift", 0.0}} + modernSynth(0.15)});

    // The 808 cowbell: two squares a fifth-ish apart through a band-pass.
    p.push_back({"808 Cowbell", "Drums", {"Tone", "Space", "Tune", "Length"},
                 osc("oscA", "Pulse", 0.7) + oscPitch("oscA", 1, 0, 33) + osc("oscB", "Pulse", 0.7) +
                     oscPitch("oscB", 1, 7, 13) + filter("SEM BP", 2600, 0.25, 0, 0) + amp(0.0, 0.3, 0.0, 0.25) +
                     mod(1, "Macro 1", "Cutoff", 0.3) + mod(2, "Macro 2", "Reverb Mix", 0.4) + hall(0.4, 1.2, 0.0) +
                     mod(3, "Macro 3", "Pitch", 0.15) + mod(4, "Macro 4", "Amp Decay", 0.3) + V{{"voice.drift", 0.0}} +
                     modernSynth(0.15)});

    // =========================================================================================
    // FX
    // =========================================================================================

    // The coin: a note, then a fourth above it four frames later.
    p.push_back({"NES Coin", "FX", {"Crunch", "Echo", "Pitch", "Length"},
                 osc("oscA", "NES Pulse", 0.8) + duty("oscA", 2) + noFilter() + chipVoice(0.0) +
                     amp(0.0, 0.7, 0.0, 0.05) + seqOn(60) + lane("pitch", {0, 0, 0, 0, 5}) + crunchReady() +
                     chipEcho("1/8", 0.0, 0.0) + crunchEcho(1) + mod(3, "Macro 3", "Pitch", 0.2) +
                     mod(4, "Macro 4", "Amp Decay", 0.3) + modernChip(0.0, 0.35)});

    // The jump: a pulse sliding up an octave and a half.
    p.push_back({"NES Jump", "FX", {"Crunch", "Echo", "Height", "Length"},
                 osc("oscA", "NES Pulse", 0.8) + duty("oscA", 1) + noFilter() + chipVoice(0.0) +
                     amp(0.0, 0.35, 0.0, 0.05) + menv(0.22, 0.1, 1.0, 0.1) + mod(5, "Mod Env", "Pitch", 0.85) +
                     crunchReady() + chipEcho("1/8", 0.0, 0.0) + crunchEcho(1) + mod(3, "Macro 3", "Mod Env Depth", 0.75) +
                     V{{"macro3", 0.67}} + mod(4, "Macro 4", "Amp Decay", 0.3) + modernChip(0.0, 0.35)});

    // The power-up: a rising arpeggio from the tracker's pitch lane.
    p.push_back({"NES Power Up", "FX", {"Crunch", "Echo", "Pitch", "Length"},
                 osc("oscA", "NES Pulse", 0.8) + duty("oscA", 2) + noFilter() + chipVoice(0.0) +
                     amp(0.0, 1.2, 0.0, 0.05) + seqOn(30) +
                     lane("pitch", {0, 4, 7, 12, 4, 7, 12, 16, 7, 12, 16, 19, 12, 16, 19, 24}) + crunchReady() +
                     chipEcho("1/8", 0.0, 0.0) + crunchEcho(1) + mod(3, "Macro 3", "Pitch", 0.2) +
                     mod(4, "Macro 4", "Amp Decay", 0.3) + modernChip(0.0, 0.35)});

    p.push_back({"Arcade Laser", "FX", {"Crunch", "Echo", "Drop", "Length"},
                 osc("oscA", "PSG Square", 0.8) + noFilter() + chipVoice(0.0) + amp(0.0, 0.35, 0.0, 0.05) +
                     menv(0.0, 0.3, 0.0, 0.1) + mod(5, "Mod Env", "Pitch", 0.9) + crunchReady() +
                     chipEcho("1/16", 0.35, 0.25) + crunchEcho(1) + mod(3, "Macro 3", "Mod Env Depth", 0.75) +
                     V{{"macro3", 0.67}} + mod(4, "Macro 4", "Amp Decay", 0.3) + modernChip(0.0, 0.35)});

    // Noise at a falling clock: the rumble of an 8-bit explosion.
    p.push_back({"NES Explosion", "FX", {"Crunch", "Space", "Pitch", "Length"},
                 osc("oscA", "NES Noise", 0.9) + oscPitch("oscA", -1) + noFilter() + chipVoice(0.0) +
                     amp(0.0, 1.4, 0.0, 0.2) + seqOn(15) + lane("pitch", {0, -2, -4, -6, -8, -10, -12, -14, -16}) +
                     crunchReady() + mod(1, "Macro 1", "Lo-Fi Mix", 1.0) + hall(0.6, 2.0, 0.0) +
                     mod(2, "Macro 2", "Reverb Mix", 0.4) + mod(3, "Macro 3", "Pitch", 0.2) +
                     mod(4, "Macro 4", "Amp Decay", 0.3) + modernChip(0.3, 0.4)});

    // Modern: a white-noise riser over a rising saw, timed to land after four bars.
    p.push_back({"Neon Riser", "FX", {"Brightness", "Space", "Rise", "Width"},
                 osc("oscA", "Saw", 0.4) + unison("oscA", 5, 0.4, 0.7, 1.0) + noise(0.7, 0.9) +
                     filter("SEM LP", 1500, 0.35, 0, 0) + amp(0.05, 1.0, 1.0, 1.5) +
                     V{{"lfo2.shape", "Saw Up"}, {"lfo2.sync", "On"}, {"lfo2.div", "4 bars"}, {"lfo2.retrig", "On"}} +
                     mod(1, "LFO 2", "Cutoff", 0.45) + mod(2, "LFO 2", "Pitch", 0.5) +
                     mod(3, "Macro 1", "Cutoff", 0.25) + mod(4, "Macro 2", "Reverb Mix", 0.4) +
                     mod(5, "Macro 3", "LFO 2 Depth", 0.75) + V{{"macro3", 0.67}} + mod(6, "Macro 4", "Unison Width", 0.3) +
                     pingPong("1/8 D", 0.45, 0.2, 0.0) + hall(0.85, 4.0, 0.25) + era(1.0) + modernSynth(0.3)});

    return p;
}

// Output level per preset, measured with tools/render (each category's test pattern at 120 BPM, see
// targetLufs there) so browsing presets doesn't jump in loudness. Re-measure after changing a sound
// (wr-render --all --calibrate). (A function, not a global: presets can be built during another file's
// static initialization.)
const std::vector<std::pair<const char*, double>>& levels() {
    static const std::vector<std::pair<const char*, double>> table = {
        {"Init", -4.5},
        {"NES Square Lead", -7.5},
        {"NES Thin Lead", -8.0},
        {"NES Echo Lead", -8.0},
        {"GB Pulse Lead", -8.0},
        {"GB Wave Lead", -8.5},
        {"C64 Hubbard Lead", -7.5},
        {"C64 Sync Lead", -4.5},
        {"C64 Combo Lead", -8.5},
        {"AY Square Lead", -8.0},
        {"Genesis Lead", -3.0},
        {"AdLib Lead", 2.5},
        {"Mini Lead", -6.0},
        {"Sync Lead", -4.0},
        {"MS Screamer", -8.5},
        {"Neon Pulse Lead", -7.0},
        {"Outrun Lead", -4.5},
        {"NES Triangle Bass", -5.0},
        {"NES Pulse Bass", -5.5},
        {"GB Wave Bass", -4.0},
        {"C64 Filter Bass", -8.5},
        {"AY Buzz Bass", -2.0},
        {"Genesis Slap Bass", -2.5},
        {"DX Lately Bass", -2.5},
        {"Juno Bass", -4.5},
        {"Mini Bass", -5.5},
        {"Night Drive Bass", -3.5},
        {"Darksynth Bass", -4.0},
        {"Neon Chip Bass", -4.5},
        {"Juno Strings", -11.0},
        {"Juno Pad", -13.5},
        {"Jupiter Pad", -11.0},
        {"OB Pad", -15.0},
        {"Solina Strings", -10.5},
        {"CS Vangelis Pad", -15.5},
        {"C64 Sweep Pad", -14.5},
        {"DX Glass Pad", -7.0},
        {"Cassette Choir", -5.0},
        {"Bit Pad", -12.5},
        {"Sunset Pad", -10.5},
        {"Vapor Pad", -9.5},
        {"DX Tine EP", -3.0},
        {"DX Bells", -0.5},
        {"AdLib Organ", -3.5},
        {"GB Pocket Piano", -6.5},
        {"Vapor EP", -4.0},
        {"OB Jump Brass", -11.0},
        {"Jupiter Brass", -9.5},
        {"CS Blade Brass", -13.5},
        {"Genesis Brass", -10.5},
        {"Stadium Brass", -9.5},
        {"NES Pluck", -7.0},
        {"C64 Pluck", -4.5},
        {"Juno Pluck", -1.5},
        {"FM Kalimba", 1.5},
        {"Neon Pluck", -6.0},
        {"NES Chord Arp", -6.0},
        {"C64 Arp", -7.0},
        {"GB Arp", -4.5},
        {"AY Chord Arp", -6.5},
        {"Midnight Arp", 2.0},
        {"Neon Arp", -3.5},
        {"NES Kick", -5.0},
        {"NES Snare", -6.0},
        {"NES Hat", 2.0},
        {"C64 Snare", 0.5},
        {"Analog Kick", -0.5},
        {"Simmons Tom", -3.0},
        {"Gated Snare", 0.5},
        {"Analog Clap", 5.5},
        {"808 Cowbell", -1.0},
        {"NES Coin", -3.5},
        {"NES Jump", -1.0},
        {"NES Power Up", -6.0},
        {"Arcade Laser", -2.5},
        {"NES Explosion", -9.0},
        {"Neon Riser", -13.0},
    };
    return table;
}

// Brightness macros start centred: where Macro 1 drives the cutoff, the preset loads with the macro at
// 50% and its cutoff lowered by exactly what that adds, so it sounds as designed and the macro can
// darken as well as brighten.
void centreBrightness(FactoryPresetDef& preset) {
    auto label = [&](const std::string& key) -> std::string {
        for (auto it = preset.values.rbegin(); it != preset.values.rend(); ++it)
            if (key == it->key && it->label) return it->label;
        return {};
    };
    auto number = [&](const std::string& key, double fallback) {
        for (auto it = preset.values.rbegin(); it != preset.values.rend(); ++it)
            if (key == it->key && !it->label) return it->number;
        return fallback;
    };
    double amount = 0;
    for (int slot = 1; slot <= kModSlots; ++slot) {
        std::string p = "mod" + std::to_string(slot);
        if (label(p + ".src") == "Macro 1" && label(p + ".dst") == "Cutoff") amount += number(p + ".amt", 0);
    }
    if (amount <= 0) return;
    double cutoff = number("filter.cutoff", 6000);
    // the matrix adds amount * macro * 96 semitones; at 0.5 that is amount * 48
    preset.values.push_back({"filter.cutoff", std::max(20.0, cutoff / std::exp2(amount * 4.0))});
    preset.values.push_back({"macro1", 0.5});
}

}  // namespace

const std::vector<FactoryPresetDef>& factoryPresetDefs() {
    static const std::vector<FactoryPresetDef> defs = [] {
        auto d = build();
        for (auto& preset : d) {
            centreBrightness(preset);
            for (auto& [name, db] : levels())
                if (std::string_view(name) == preset.name) preset.values.push_back({"master.volume", db});
        }
        return d;
    }();
    return defs;
}

}  // namespace wr
