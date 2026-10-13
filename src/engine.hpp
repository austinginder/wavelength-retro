// The synth engine: voice allocation (poly, mono, legato), arpeggiator, global LFOs and the effect
// chain. Knows nothing about CLAP; the plugin feeds it notes between render() segments.
#pragma once

#include <array>
#include <atomic>
#include <vector>

#include "fx/chorus.hpp"
#include "fx/delay.hpp"
#include "fx/distortion.hpp"
#include "fx/eq.hpp"
#include "fx/pump.hpp"
#include "fx/limiter.hpp"
#include "fx/phaser.hpp"
#include "fx/retro.hpp"
#include "fx/reverb.hpp"
#include "params.hpp"
#include "voice.hpp"

namespace wr {

constexpr int kMaxVoices = 32;  // slots; the Voices parameter limits how many sound at once
constexpr int kFxBlock = 512;

struct Transport {
    double bpm = 140;
    bool playing = false;
    bool hasBeats = false;
    double beatPos = 0;  // quarter notes at the block's first sample
};

struct FxSettings {
    struct { bool on; float periodBeats, depth, release; } pump{};
    struct { bool on; int type; float drive, tone, mix; } dist{};
    struct { bool on; float bits, rate, mix; } lofi{};
    struct { bool on; float rate, depth, mix; int mode; } chorus{};
    struct { bool on; float wow, flutter, age, hiss; } tape{};
    struct { bool on; float rate, depth, feedback, mix; } phaser{};
    struct { bool on; int mode; float timeL, timeR, feedback, lowCut, highCut, mix, width, mod, duck; } delay{};
    struct { bool on; float size, decay, predelay, damp, lowCut, mix, width, gate; } reverb{};
    struct { float lowCut, lowGain, highGain, highCut; } eq{};
    // Era's modern layers, already scaled by Era
    struct { float dbl, width, space, glue, air; } modern{};
    float volumeDb = 0, width = 1;
};

struct ArpSettings {
    bool on = false, latch = false;
    bool retrig = true;  // off: steps change one note's pitch without restarting it (chip arpeggio)
    int mode = ArpUp, octaves = 1;
    float stepBeats = 0.25f, gate = 0.5f, swing = 0;
    int patternLength = 16;
    float accent = 0.65f;
    uint8_t steps[kArpSteps] = {};  // ArpStep: rest, on, accent
};

struct GlobalLfoSettings {
    int shape = LfoSine;
    bool sync = false;
    float hz = 1, divBeats = 1;
};

class Engine {
public:
    explicit Engine(const ParamStore& store);

    void prepare(double sampleRate, uint32_t maxFrames);
    void reset();

    // Note input (raw keys; transpose and the arp are applied inside).
    void noteOn(int key, int channel, float velocity, int32_t noteId);
    void noteOff(int key, int channel, int32_t noteId);
    void choke(int key, int channel);
    void allNotesOff();
    void setPitchBend(float normalized);  // -1..1
    void setModWheel(float v) { gmod.wheel = modWheel = v; }
    void setChannelPressure(float v) { gmod.aftertouch = channelPressure = v; }
    void setPolyPressure(int key, float v);
    void setSustain(bool down);

    // Per host block: beginBlock, then render() segments between events, then endBlock().
    void beginBlock(const Transport& t, uint32_t frames);
    void paramsChanged() { settingsDirty = true; }
    void render(uint32_t offset, uint32_t n);
    void endBlock(float* outL, float* outR, uint32_t frames);

    bool isSleeping() const;

    // read by the GUI thread
    std::atomic<float> meterL{0}, meterR{0};
    std::atomic<float> limiterDb{0};  // deepest output-limiter gain reduction since the GUI last read it
    std::atomic<int> voiceCount{0};
    std::atomic<int> seqStep{-1};     // the tracker step the newest voice is on (-1: none)

private:
    void readSettings();
    bool glides() const { return vs.glide > 0.0005f || glideRouted; }  // base glide, or a slot modulating it
    Voice* allocateVoice();
    void voiceNoteOn(int key, int channel, float velocity, int32_t noteId, float accent = 0);
    void voiceNoteOff(int key, int channel, int32_t noteId);
    void updateGlobalLfos(uint32_t n, double beat);
    void renderVoices(uint32_t offset, uint32_t n);
    double beatAt(uint32_t offset) const { return blockBeat + double(offset) * beatsPerSample; }

    // arpeggiator
    void arpKeyDown(int key, float velocity);
    void arpKeyUp(int key);
    void arpBuildSequence();
    void arpStep(double beat);
    bool arpLegatoStep(int key, float velocity, double offBeat);
    void arpReleaseAll();
    double arpNextEventBeat() const;
    void arpProcessEvents(double beat);

    const ParamStore& params;
    double sr = 48000;
    uint32_t maxFrames = 0;

    VoiceSettings vs;
    FxSettings fx;
    ArpSettings arp;
    GlobalLfoSettings glfo[2];
    GlobalMod gmod;
    float globalDst[DstCount] = {};
    int voiceMode = ModePoly, polyphony = 12;
    bool glideRouted = false;
    // Which notes mirror their unison stereo layout: a seeded coin per voice start (strict alternation
    // lines up with repeating patterns, so the same pitches would always land on the same side).
    Rng mirrorCoin{0x5EEDu};
    int arpOctavesNow = 1;  // the Arp Octaves parameter plus its modulation
    float bendRange = 2;
    std::atomic<bool> settingsDirty{true};  // set from the main thread on preset loads

    std::array<Voice, kMaxVoices> voices;
    uint64_t noteCounter = 0;
    float lastPitch = -1;  // last played key, for poly glide

    // held keys (mono note stack and the arp's input)
    struct Held { int key; int channel; float velocity; int32_t noteId; uint64_t order; };
    std::vector<Held> heldKeys;
    bool sustainDown = false;
    std::vector<int> sustainedKeys;

    float modWheel = 0, channelPressure = 0, bend = 0;

    // transport
    Transport transport;
    double blockBeat = 0, beatsPerSample = 0, freeBeat = 0, lastHostBeat = -1;
    uint32_t nowOffset = 0;  // sample offset in the block that note events arrive at

    // global LFOs
    Lfo globalLfo[2]{Lfo(0xA5A5A5u), Lfo(0x5A5A5Au)};

    // arp state
    struct ArpNote { int key; float velocity; };
    std::vector<ArpNote> arpInput;     // notes the arp plays from
    std::vector<int> arpPhysical;      // keys physically down (for latch)
    std::vector<ArpNote> arpSequence;  // expanded pattern
    std::vector<ArpNote> arpScratch;
    std::vector<Held> heldScratch;
    std::vector<int> keyScratch;
    int arpIndex = 0, arpDirection = 1;
    int arpLastKey = -1;  // the last key the arp played, so a changed chord carries on after it
    uint64_t arpStepCount = 0;
    double arpNextBeat = -1;           // next step boundary, -1 = idle
    struct ArpSounding { int key; double offBeat; };
    std::vector<ArpSounding> arpSounding;
    Rng arpRng{0xC0FFEEu};

    // buffers and effects
    std::vector<float> dryL, dryR;
    Pump pump;
    Distortion dist;
    Lofi lofi;
    Chorus chorus;
    Tape tape;
    Phaser phaser;
    Delay delay;
    Reverb reverb;
    Eq eq;
    Doubler doubler;
    Glue glue;
    Air air;
    Limiter limiter;
    bool wasOn[12] = {};
    float fxFade[12] = {};  // 0 = bypassed, 1 = fully in
    std::array<float, kFxBlock> fadeL{}, fadeR{};
    Smoother volume, width;
    Svf sideLowpass;  // keeps everything below ~110 Hz mono
    uint32_t silentSamples = 0;
    uint32_t sleepAfter = 0;  // silent samples before isSleeping(): longer while echoes can come round
};

}  // namespace wr
