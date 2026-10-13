// Parameter table: the one contract shared by the DSP, the host (CLAP params), state and presets
// (saved by key, so old presets survive new parameters) and the web GUI (sent as JSON).
// IDs are stable once released: add new parameters at the end of a module's ID block, never renumber.
#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace wr {

enum class Kind : uint8_t { Float, Int, Enum, Bool };

// How a continuous parameter's published value maps to its real value.
// Lin: published value is the real value. Exp: published 0..1, real = lo*(hi/lo)^v.
// Pow: published 0..1, real = lo + (hi-lo)*v^curve.
enum class Map : uint8_t { Lin, Exp, Pow };

enum class Unit : uint8_t { None, Percent, Bipolar, Db, Hz, Sec, Ms, Semi, Cents, Oct };

struct ParamDef {
    uint32_t id;
    const char* key;    // stable key used by presets and the GUI, e.g. "filter.cutoff"
    const char* name;   // short name shown on the knob
    const char* group;  // module name, e.g. "Filter"
    Kind kind;
    double min, max, def;  // published range (CLAP)
    Map map = Map::Lin;
    double lo = 0, hi = 1, curve = 1;
    Unit unit = Unit::None;
    std::vector<std::string> labels;  // Enum labels
};

// Shared enums --------------------------------------------------------------------------------

// Oscillator types: analog synth waves, then the console sound chips, then the FM engine.
enum OscType {
    OscSaw, OscPulse, OscTriangle, OscSine,           // analog
    OscNesPulse, OscNesTriangle, OscNesNoise,         // NES (Ricoh 2A03)
    OscGbPulse, OscGbWave,                            // Game Boy
    OscSidSaw, OscSidPulse, OscSidTriangle, OscSidNoise, OscSidCombo,  // Commodore 64 (MOS 6581 SID)
    OscPsgSquare, OscAyBuzz,                          // General Instrument AY-3-8910 / Yamaha YM2149
    OscFm,                                            // the 4-operator FM engine (FM tab)
    OscTypeCount
};
constexpr int kFirstChip = OscNesPulse;
inline bool isChip(int t) { return t >= kFirstChip && t < OscFm; }
// How many selections the Shape control has for a type (1 = Shape does nothing).
int shapeCount(int oscType);

enum FilterType {
    FltOff, FltLadder, FltJuno, FltSemLP, FltSemBP, FltSemHP, FltSemNotch, FltMs20LP, FltMs20HP,
    FltSidLP, FltSidBP, FltSidHP, FltVowel, FltCount
};
enum VoiceMode { ModePoly, ModeMono, ModeLegato };
enum GlideMode { GlideAlways, GlideLegato };
enum LfoShape { LfoSine, LfoTriangle, LfoSawUp, LfoSawDown, LfoSquare, LfoSampleHold, LfoSmoothRandom };
enum SubWave { SubSine, SubSquare, SubTriangle, SubChip };
enum ArpMode { ArpUp, ArpDown, ArpUpDown, ArpDownUp, ArpPlayed, ArpRandom, ArpChord };
enum ArpStep { ArpStepRest, ArpStepOn, ArpStepAccent };
enum DistType { DistSoft, DistHard, DistTube, DistFold, DistCrush };
enum DelayMode { DelayPingPong, DelayStereo, DelayMono };
enum ChorusType { ChorusClassic, ChorusJuno, ChorusString };
enum FmStyle { FmGenesis, FmDx, FmOpl, FmClean };
enum FmWave { FmSine, FmHalfSine, FmAbsSine, FmQuarterSine };

// Tempo divisions in quarter-note beats, slowest first.
constexpr int kDivCount = 21;
extern const double kDivBeats[kDivCount];
extern const char* const kDivNames[kDivCount];
constexpr int kDiv1_2 = 7, kDiv1_4 = 10, kDiv1_8D = 12, kDiv1_8 = 13, kDiv1_16 = 16, kDiv1_32 = 18, kDiv1Bar = 5;

enum ModSrc {
    SrcNone, SrcLfo1, SrcLfo2, SrcModEnv, SrcFiltEnv, SrcAmpEnv, SrcVelocity, SrcKey,
    SrcModWheel, SrcAftertouch, SrcRandom, SrcMacro1, SrcMacro2, SrcMacro3, SrcMacro4,
    SrcRelease,  // 0 while the key is held, rising to 1 over the first half of the amp release
    SrcEra,      // the Era knob (0 classic .. 1 modern)
    SrcCount
};
// Matrix sources and destinations are saved by index: append new ones within their group (and
// before the global group for per-voice ones) only until the first release.
enum ModDst {
    DstNone, DstPitch, DstOscAPitch, DstOscBPitch, DstOscALevel, DstOscBLevel, DstOscAPW, DstOscBPW,
    DstOscADetune, DstOscBDetune, DstFM, DstRing, DstSubLevel, DstNoiseLevel, DstCutoff, DstResonance,
    DstDrive, DstAmp, DstPan, DstLfo1Rate, DstLfo2Rate, DstEnvAmount,
    DstGlide, DstAmpAttack, DstAmpDecay, DstAmpRelease,
    DstLfo1Depth, DstLfo2Depth, DstModEnvDepth,  // scale everything that source modulates
    DstWidth,                                     // unison stereo width of both oscillators
    DstOp1Level, DstOp2Level, DstOp3Level, DstOp4Level, DstFmFeedback,
    // global destinations: only global sources (LFOs, wheel, aftertouch, macros, Era) reach them
    DstDelayMix, DstDelayFeedback, DstReverbMix, DstReverbSize, DstDistDrive, DstChorusMix,
    DstPhaserMix, DstPumpDepth, DstArpGate, DstArpOctaves, DstLofiMix, DstTapeWow, DstArpRate, DstCount
};
constexpr int kFirstGlobalDst = DstDelayMix;
constexpr int kModSlots = 8;
constexpr int kArpSteps = 16;
constexpr int kSeqSteps = 16;
constexpr int kMacros = 4;
constexpr int kFmOps = 4;
constexpr int kFmAlgorithms = 8;
// Tracker lanes: pitch (semitones), shape (chip duty / wave, or "-" to leave it alone), level (0..15).
enum SeqLane { LanePitch, LaneShape, LaneLevel, kSeqLanes };
constexpr int kSeqPitchRange = 24;
constexpr int kSeqShapeHold = -1;  // shape lane value that leaves the oscillator's Shape as set

// Parameter IDs -------------------------------------------------------------------------------
// Blocks of 100 per module (some modules share a block in halves).

namespace P {
enum : uint32_t {
    MasterVolume = 100, MasterWidth,
    EraAmount = 150,
    VoiceMode_ = 200, VoicePolyphony, VoiceGlide, VoiceGlideMode, VoiceBend, VoiceVelocity, VoiceTranspose, VoiceDrift,
    OscAOn = 300, OscAType, OscAOctave, OscASemi, OscAFine, OscALevel, OscAPW, OscAShape, OscAUnison, OscADetune,
    OscABlend, OscAWidth, OscARetrig,
    OscBOn = 400, OscBType, OscBOctave, OscBSemi, OscBFine, OscBLevel, OscBPW, OscBShape, OscBUnison, OscBDetune,
    OscBBlend, OscBWidth, OscBRetrig, OscBFM, OscBSync, OscBRing,
    SubLevel = 500, SubWave_, SubOctave, NoiseLevel, NoiseColor, NoisePostFilter,
    FilterType_ = 600, FilterCutoff, FilterRes, FilterDrive, FilterEnvAmt, FilterKey, FilterVel,
    AmpA = 700, AmpD, AmpS, AmpR, FiltA, FiltD, FiltS, FiltR, ModA, ModD, ModS, ModR,
    Lfo1Shape = 800, Lfo1Sync, Lfo1Rate, Lfo1Div, Lfo1Retrig, Lfo1Delay,
    Lfo2Shape = 820, Lfo2Sync, Lfo2Rate, Lfo2Div, Lfo2Retrig, Lfo2Delay,
    Macro1 = 900, Macro2, Macro3, Macro4,
    MatrixBase = 1000,  // slot n: src = 1000+3n, dst = +1, amt = +2
    ArpOn = 1100, ArpMode_, ArpDiv, ArpOctaves, ArpGate, ArpSwing, ArpLatch, ArpPatternLength, ArpAccent,
    ArpSync, ArpRate, ArpRetrig,
    ArpStepBase = 1120,  // step n = 1120+n: Rest, On or Accent
    SeqOn = 1200, SeqSync, SeqRate, SeqDiv,
    SeqLaneBase = 1210,  // lane l: length = 1210+2l, loop = +1
    SeqStepBase = 1220,  // lane l, step n = 1220 + 20l + n
    PumpOn = 1300, PumpDiv, PumpDepth, PumpRelease,
    DistOn = 1400, DistType_, DistDrive, DistTone, DistMix,
    LofiOn = 1450, LofiBits, LofiRate, LofiMix,
    ChorusOn = 1500, ChorusRate, ChorusDepth, ChorusMix, ChorusMode,
    TapeOn = 1550, TapeWow, TapeFlutter, TapeAge, TapeHiss,
    PhaserOn = 1600, PhaserRate, PhaserDepth, PhaserFeedback, PhaserMix,
    DelayOn = 1700, DelayMode_, DelaySync, DelayDivL, DelayDivR, DelayTimeL, DelayTimeR, DelayFeedback,
    DelayLowCut, DelayHighCut, DelayMix, DelayWidth, DelayMod, DelayDuck,
    ReverbOn = 1800, ReverbSize, ReverbDecay, ReverbPredelay, ReverbDamp, ReverbLowCut, ReverbMix, ReverbWidth,
    ReverbGate,
    EqLowCut = 1900, EqLowGain, EqHighGain, EqHighCut,
    FmAlgorithm = 2000, FmFeedback, FmStyle_,
    FmOpBase = 2010,  // operator n (0..3): 2010 + 10n + field
    ModernDouble = 2100, ModernWidth, ModernSub, ModernSpace, ModernGlue, ModernAir,
};
// fields of an FM operator, added to FmOpBase + 10n
enum FmField : uint32_t { OpRatio, OpFine, OpDetune, OpLevel, OpWave, OpAttack, OpDecay, OpSustain, OpRelease,
                          OpVelocity, kFmFields };
inline uint32_t fmOp(int op, FmField f) { return FmOpBase + 10u * uint32_t(op) + f; }
inline uint32_t seqLength(int lane) { return SeqLaneBase + 2u * uint32_t(lane); }
inline uint32_t seqLoop(int lane) { return SeqLaneBase + 2u * uint32_t(lane) + 1u; }
inline uint32_t seqStep(int lane, int step) { return SeqStepBase + 20u * uint32_t(lane) + uint32_t(step); }
}  // namespace P

// FM operator frequency ratios: index 0 is 0.5, then 1..16 (the YM2612's multipliers).
inline double fmRatio(int coarse) { return coarse <= 0 ? 0.5 : double(coarse); }

// Registry ------------------------------------------------------------------------------------

const std::vector<ParamDef>& paramDefs();
int paramIndex(uint32_t id);               // -1 if unknown
int paramIndexByKey(std::string_view key); // -1 if unknown
inline size_t paramCount() { return paramDefs().size(); }

// Published value -> real value (Hz, seconds, dB, ...). Stepped kinds return the value itself.
double toReal(const ParamDef& d, double v);
double fromReal(const ParamDef& d, double real);  // inverse of toReal, clamped
std::string valueText(const ParamDef& d, double v);
bool textToValue(const ParamDef& d, const std::string& text, double& out);
double clampValue(const ParamDef& d, double v);
const char* unitName(Unit u);

// The live values every thread reads. The audio thread writes host automation; the GUI and
// state loading write from the main thread. Each value is its own atomic, so readers never tear.
struct ParamStore {
    ParamStore();
    double get(int index) const { return values[index].load(std::memory_order_relaxed); }
    void set(int index, double v) { values[index].store(v, std::memory_order_relaxed); }
    double byId(uint32_t id) const { return get(paramIndex(id)); }
    void resetToDefaults();
    std::unique_ptr<std::atomic<double>[]> values;
};

// Every parameter as a JSON array (what the editor's wrGetParams() returns), with each
// parameter's current value and text when a store is given, else its default.
std::string paramsJson(const ParamStore* store);
std::string jsonEscape(std::string_view s);
// Turns a decimal comma that snprintf wrote under a host's C locale back into a point.
void cDecimal(char* s);

}  // namespace wr
