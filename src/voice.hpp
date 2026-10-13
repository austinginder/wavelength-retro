// One synth voice: two unison oscillators (analog waves, sound chips or FM), sub, noise, filter, three
// envelopes, two LFOs, the tracker's per-note sequences and the per-voice half of the mod matrix.
#pragma once

#include <array>

#include "dsp/chips.hpp"
#include "dsp/envelope.hpp"
#include "dsp/filter.hpp"
#include "dsp/fm.hpp"
#include "dsp/lfo.hpp"
#include "dsp/osc.hpp"
#include "params.hpp"

namespace wr {

constexpr int kControlBlock = 32;  // samples between modulation updates

struct OscSettings {
    bool on = true;
    int type = OscSaw, unison = 1, shape = 1;
    float pitch = 0;  // semitones: octave*12 + semi + fine/100
    float level = 0.8f, pw = 0, detune = 0.25f, blend = 0.6f, width = 0.7f;
    bool retrig = false;
};

struct ModSlot {
    int src = SrcNone, dst = DstNone;
    float amount = 0;
};

struct FmOpSettings {
    float ratio = 1;  // coarse x (1 + fine) x detune
    float level = 0.5f, velocity = 0.3f;
    int wave = FmSine;
    float a = 0.001f, d = 1, s = 0.5f, r = 0.3f;
};

struct SeqLaneSettings {
    int length = 1, loop = 0;  // loop: 0 = hold the last step, n = loop from step n
    int8_t steps[kSeqSteps] = {};
};

// Every value a voice needs, in real units, read once per engine block.
struct VoiceSettings {
    float sampleRate = 48000;
    OscSettings osc[2];
    float fm = 0, ring = 0;
    bool sync = false;
    float subLevel = 0, noiseLevel = 0, noiseColor = 0.7f;
    bool noisePost = false;  // noise skips the filter
    int subWave = SubSine, subOctave = 1;
    int filterType = FltLadder;
    float cutoff = 6000, res = 0.1f, drive = 0, envAmt = 0, keyTrack = 0.3f, velTrack = 0;
    float ampA = 0.002f, ampD = 0.6f, ampS = 1, ampR = 0.25f;
    float filtA = 0, filtD = 0.5f, filtS = 0.3f, filtR = 0.3f;
    float modA = 0, modD = 0.5f, modS = 0, modR = 0.3f;
    struct Lfo {
        int shape = LfoSine;
        bool retrig = true;
        float hz = 5;  // already tempo-resolved when synced
        float delay = 0;
    } lfo[2];
    std::array<ModSlot, kModSlots> matrix{};
    float velocitySens = 0.5f, drift = 0.1f;
    float glide = 0;
    int glideMode = GlideLegato;
    float transpose = 0;
    // FM
    int fmAlgorithm = 4, fmStyle = FmGenesis;
    float fmFeedback = 0;
    FmOpSettings op[kFmOps];
    // tracker
    bool seqOn = false;
    float seqHz = 60;  // steps per second (tempo-resolved when synced)
    SeqLaneSettings lane[kSeqLanes];
    // era: 0 = the hardware, 1 = modern
    float era = 0;
    float modernSub = 0;
};

// Values shared by all voices this block (global modulation sources).
struct GlobalMod {
    float lfo[2] = {0, 0};  // free-running global LFO values (-1..1)
    float wheel = 0, aftertouch = 0, bend = 0;  // bend in semitones
    float macros[kMacros] = {0, 0, 0, 0};
    float era = 0;
};

class Voice {
public:
    void prepare(float sampleRate, uint32_t seed);

    // Starts a note. `glideFrom` is the pitch (semitones) to slide from, or < 0 for none.
    void start(int key, int channel, int32_t noteId, float velocity, float glideFrom, const VoiceSettings& s,
               const GlobalMod& g, uint64_t order);
    // Legato: change pitch without retriggering envelopes.
    void legato(int key, int32_t noteId, float velocity, bool glide);
    void release();
    void fastRelease();  // stolen: fade out in a few ms
    void kill() { active = false; }
    void setPressure(float p) { pressure = p; }
    void setAccent(float a) { accent = a; }  // the arp's accent steps (0..1): louder, with a filter kick
    // Alternate notes mirror the unison stereo layout (set before start()), so retriggered unisons, whose
    // fixed start phases put the same small imbalance on one side, average out across a phrase.
    void setMirror(bool m) { mirror = m; }

    // Adds n samples into outL/outR. Returns false when the voice finished.
    bool render(float* outL, float* outR, int n, const VoiceSettings& s, const GlobalMod& g);

    bool active = false;
    bool held = false;      // key is down (or sustained)
    bool stolen = false;
    int key = -1, channel = 0;
    int32_t noteId = -1;
    uint64_t order = 0;
    float currentPitch() const { return pitch; }
    // the tracker step this note is on (for the editor's playhead)
    int seqStepNow(const VoiceSettings& s) const { return int(std::floor(noteAge * s.seqHz + 1e-4)); }
    float loudness() const { return amp.level; }

private:
    void controlUpdate(const VoiceSettings& s, const GlobalMod& g, int n);
    void seqValues(const VoiceSettings& s, float& pitchOff, int& shapeOverride, float& level) const;

    float sr = 48000;
    UnisonOsc osc[2];
    OscFrame frame[2];
    FmFrame fmFrame;
    float table[2][kStepMax] = {};
    int tableKey[2] = {-1, -1};
    HardwareStage hwL[2], hwR[2];
    VoiceFilter filterL, filterR;
    Formants formants;
    Adsr amp, filtEnv, modEnv;
    Adsr fmEnv[kFmOps];
    float fmEnvNow[kFmOps] = {};
    Lfo lfo[2];
    Rng rng;
    OnePole noiseTone, noiseToneR;
    float subPhase = 0, weightPhase = 0;  // weight: Modern's Sub, a sine at the note itself

    float velocity = 1, pressure = 0, random = 0;
    float accent = 0;
    bool mirror = false;
    float pitch = 60, targetPitch = 60;
    float glideLeft = 0;      // samples until the glide arrives
    bool glideStart = false;  // a glide was requested; it starts at the next control update
    float releaseAge = 0;     // seconds since note-off, for the Release source
    float driftSemis = 0, driftCutoff = 0;
    float noteAge = 0;  // seconds since start, for LFO fade-in and the tracker
    float fadeGain = 1, fadeStep = 0;
    float syncPending = -1;  // Osc A wrapped this many samples before the next sample (-1: it didn't)

    // control-rate values, ramped across each control block
    float gPrev = 0, gNext = 0;
    float ampModPrev = 1, ampModNext = 1;
    float panL = 1, panR = 1, panLPrev = 1, panRPrev = 1;
    float levelA = 0, levelB = 0, levelAPrev = 0, levelBPrev = 0;
    float subLvl = 0, subLvlPrev = 0, noiseLvl = 0, noiseLvlPrev = 0;
    float weightLvl = 0, weightLvlPrev = 0, incWeight = 0;
    float fmAmt = 0, fmPrev = 0, ringAmt = 0;
    float seqLevel = 1, seqLevelPrev = 1;
    float incA = 0, incB = 0, incSub = 0;
    float resNow = 0, driveNow = 1;
    float velGain = 1;
    float hw = 1;  // hardware amount (1 - Era)
    bool useFm = false;
    int lastUnison[2] = {-1, -1};
    float lastDetune[2] = {-1, -1}, lastBlend[2] = {-1, -1}, lastWidth[2] = {-1, -1};
    int counter = 0;  // samples left in the current control block
};

}  // namespace wr
