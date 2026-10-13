#include "engine.hpp"

#include <algorithm>

namespace wr {

namespace {

constexpr float kOutputGain = 1.0f;  // with Volume at its -6 dB default, a single saw peaks around -9 dBFS

template <typename T>
void eraseIf(std::vector<T>& v, auto pred) {
    v.erase(std::remove_if(v.begin(), v.end(), pred), v.end());
}

}  // namespace

Engine::Engine(const ParamStore& store) : params(store) {
    heldKeys.reserve(128);
    sustainedKeys.reserve(128);
    arpInput.reserve(128);
    arpPhysical.reserve(128);
    arpSequence.reserve(1024);  // 128 keys x 4 octaves, up and back
    arpSounding.reserve(256);
    arpScratch.reserve(128);
    heldScratch.reserve(128);
    keyScratch.reserve(128);
}

void Engine::prepare(double sampleRate, uint32_t frames) {
    sr = sampleRate;
    maxFrames = frames;
    dryL.assign(frames, 0.0f);
    dryR.assign(frames, 0.0f);
    for (int i = 0; i < kMaxVoices; ++i) voices[i].prepare(float(sr), 0x51ED270Bu + uint32_t(i) * 0x9E3779B9u);
    pump.prepare(float(sr));
    dist.prepare(float(sr));
    lofi.prepare(float(sr));
    chorus.prepare(float(sr));
    tape.prepare(float(sr));
    doubler.prepare(float(sr));
    glue.prepare(float(sr));
    air.prepare(float(sr));
    phaser.prepare(float(sr));
    delay.prepare(float(sr));
    reverb.prepare(float(sr));
    eq.prepare(float(sr));
    limiter.prepare(float(sr));
    sideLowpass.set(110.0f, 0.7071f, float(sr));
    volume.setTime(0.02f, float(sr));
    width.setTime(0.02f, float(sr));
    vs.sampleRate = float(sr);
    readSettings();
    volume.reset(dbToGain(fx.volumeDb));
    width.reset(fx.width);
    reset();
}

void Engine::reset() {
    for (auto& v : voices) v.kill();
    heldKeys.clear();
    sustainedKeys.clear();
    arpInput.clear();
    arpPhysical.clear();
    arpSequence.clear();
    arpSounding.clear();
    arpNextBeat = -1;
    pump.reset();
    dist.reset();
    lofi.reset();
    chorus.reset();
    tape.reset();
    doubler.reset();
    glue.reset();
    air.reset();
    phaser.reset();
    delay.reset();
    reverb.reset();
    eq.reset();
    limiter.reset();
    sideLowpass.reset();
    silentSamples = 0;
    freeBeat = 0;
    lastHostBeat = -1;
}

// Settings ------------------------------------------------------------------------------------

void Engine::readSettings() {
    auto& defs = paramDefs();
    auto raw = [&](uint32_t id) { return params.byId(id); };
    auto real = [&](uint32_t id) {
        int i = paramIndex(id);
        return float(toReal(defs[i], params.get(i)));
    };
    auto integer = [&](uint32_t id) { return int(std::lround(raw(id))); };
    auto flag = [&](uint32_t id) { return raw(id) >= 0.5; };
    auto div = [&](uint32_t id) { return float(kDivBeats[std::clamp(integer(id), 0, kDivCount - 1)]); };
    const float bpm = float(std::max(transport.bpm, 1.0));
    auto beatsToSec = [&](float beats) { return beats * 60.0f / bpm; };

    voiceMode = integer(P::VoiceMode_);
    polyphony = std::clamp(integer(P::VoicePolyphony), 1, 16);
    bendRange = float(integer(P::VoiceBend));
    vs.glide = real(P::VoiceGlide);
    vs.glideMode = integer(P::VoiceGlideMode);
    vs.velocitySens = real(P::VoiceVelocity);
    vs.drift = real(P::VoiceDrift);
    vs.transpose = float(integer(P::VoiceTranspose));

    const float era = real(P::EraAmount);
    vs.era = era;
    gmod.era = era;
    for (int o = 0; o < 2; ++o) {
        uint32_t base = o == 0 ? P::OscAOn : P::OscBOn;
        auto& os = vs.osc[o];
        os.on = flag(base + 0);
        os.type = std::clamp(integer(base + 1), 0, OscTypeCount - 1);
        os.pitch = float(integer(base + 2) * 12 + integer(base + 3)) + real(base + 4) / 100.0f;
        os.level = real(base + 5);
        os.pw = real(base + 6);
        os.shape = integer(base + 7);
        os.unison = integer(base + 8);
        os.detune = real(base + 9);
        os.blend = real(base + 10);
        // Modern widens the unison a little too
        os.width = clampf(real(base + 11) * (1.0f + 0.3f * real(P::ModernWidth) * era), 0.0f, 1.0f);
        os.retrig = flag(base + 12);
    }
    vs.fm = real(P::OscBFM);
    vs.sync = flag(P::OscBSync);
    vs.ring = real(P::OscBRing);
    vs.subLevel = real(P::SubLevel);
    vs.subWave = integer(P::SubWave_);
    vs.subOctave = integer(P::SubOctave) + 1;
    vs.noiseLevel = real(P::NoiseLevel);
    vs.noiseColor = real(P::NoiseColor);
    vs.noisePost = flag(P::NoisePostFilter);
    vs.modernSub = real(P::ModernSub);

    vs.fmAlgorithm = std::clamp(integer(P::FmAlgorithm), 1, kFmAlgorithms) - 1;
    vs.fmFeedback = real(P::FmFeedback);
    vs.fmStyle = integer(P::FmStyle_);
    for (int op = 0; op < kFmOps; ++op) {
        auto& o = vs.op[op];
        o.ratio = float(fmRatio(integer(P::fmOp(op, P::OpRatio))) * (1.0 + real(P::fmOp(op, P::OpFine))) *
                        std::exp2(real(P::fmOp(op, P::OpDetune)) / 1200.0));
        o.level = real(P::fmOp(op, P::OpLevel));
        o.wave = integer(P::fmOp(op, P::OpWave));
        o.a = real(P::fmOp(op, P::OpAttack));
        o.d = real(P::fmOp(op, P::OpDecay));
        o.s = real(P::fmOp(op, P::OpSustain));
        o.r = real(P::fmOp(op, P::OpRelease));
        o.velocity = real(P::fmOp(op, P::OpVelocity));
    }

    vs.seqOn = flag(P::SeqOn);
    vs.seqHz = flag(P::SeqSync) ? (bpm / 60.0f) / div(P::SeqDiv) : real(P::SeqRate);
    for (int l = 0; l < kSeqLanes; ++l) {
        auto& lane = vs.lane[l];
        lane.length = std::clamp(integer(P::seqLength(l)), 1, kSeqSteps);
        lane.loop = std::clamp(integer(P::seqLoop(l)), 0, kSeqSteps);
        for (int i = 0; i < kSeqSteps; ++i) lane.steps[i] = int8_t(integer(P::seqStep(l, i)));
    }

    vs.filterType = integer(P::FilterType_);
    vs.cutoff = real(P::FilterCutoff);
    vs.res = real(P::FilterRes);
    vs.drive = real(P::FilterDrive);
    vs.envAmt = real(P::FilterEnvAmt);
    vs.keyTrack = real(P::FilterKey);
    vs.velTrack = real(P::FilterVel);

    vs.ampA = real(P::AmpA), vs.ampD = real(P::AmpD), vs.ampS = real(P::AmpS), vs.ampR = real(P::AmpR);
    vs.filtA = real(P::FiltA), vs.filtD = real(P::FiltD), vs.filtS = real(P::FiltS), vs.filtR = real(P::FiltR);
    vs.modA = real(P::ModA), vs.modD = real(P::ModD), vs.modS = real(P::ModS), vs.modR = real(P::ModR);

    for (int l = 0; l < 2; ++l) {
        uint32_t base = l == 0 ? P::Lfo1Shape : P::Lfo2Shape;
        bool sync = flag(base + 1);
        float divBeats = div(base + 3);
        float hz = sync ? 1.0f / beatsToSec(divBeats) : real(base + 2);
        vs.lfo[l].shape = integer(base + 0);
        vs.lfo[l].retrig = flag(base + 4);
        vs.lfo[l].hz = hz;
        vs.lfo[l].delay = real(base + 5);
        glfo[l] = {vs.lfo[l].shape, sync, hz, divBeats};
    }

    for (int m = 0; m < kMacros; ++m) gmod.macros[m] = real(P::Macro1 + m);
    glideRouted = false;
    for (int s = 0; s < kModSlots; ++s) {
        uint32_t base = P::MatrixBase + 3 * s;
        vs.matrix[s] = {std::clamp(integer(base), 0, SrcCount - 1), std::clamp(integer(base + 1), 0, DstCount - 1),
                        real(base + 2)};
        if (vs.matrix[s].dst == DstGlide && vs.matrix[s].src != SrcNone) glideRouted = true;
    }

    bool arpOn = flag(P::ArpOn);
    bool latch = flag(P::ArpLatch);
    arp.mode = integer(P::ArpMode_);
    // in Hz the step is fixed in time, so it is re-resolved against the tempo every block
    arp.stepBeats = flag(P::ArpSync) ? div(P::ArpDiv) : (bpm / 60.0f) / std::max(real(P::ArpRate), 0.5f);
    arp.retrig = flag(P::ArpRetrig);
    arp.octaves = std::clamp(integer(P::ArpOctaves), 1, 4);
    arpOctavesNow = std::clamp(arp.octaves + int(std::lround(globalDst[DstArpOctaves] * 3.0f)), 1, 4);
    arp.gate = real(P::ArpGate);
    arp.swing = real(P::ArpSwing);
    arp.patternLength = std::clamp(integer(P::ArpPatternLength), 1, kArpSteps);
    arp.accent = real(P::ArpAccent);
    for (int i = 0; i < kArpSteps; ++i) arp.steps[i] = uint8_t(std::clamp(integer(P::ArpStepBase + i), 0, 2));
    if (arpOn != arp.on) {
        // switching the arp hands the held keys over between the arp and the voices
        for (auto& v : voices)
            if (v.active) v.release();
        arpSounding.clear();
        arpInput.clear();
        arpPhysical.clear();
        arpNextBeat = -1;
        arp.on = arpOn;
        heldScratch.assign(heldKeys.begin(), heldKeys.end());
        for (auto& h : heldScratch) {
            if (arp.on) arpKeyDown(h.key, h.velocity);
            else voiceNoteOn(h.key, h.channel, h.velocity, h.noteId);
        }
    }
    if (arp.latch && !latch) {
        // latch off: the arp keeps only the keys still held
        eraseIf(arpInput, [&](const ArpNote& n) {
            return std::find(arpPhysical.begin(), arpPhysical.end(), n.key) == arpPhysical.end();
        });
        arpBuildSequence();
        if (arpInput.empty()) {
            arpReleaseAll();
            arpNextBeat = -1;
        }
    }
    arp.latch = latch;
    if (arp.on) arpBuildSequence();

    fx.pump = {flag(P::PumpOn), div(P::PumpDiv), real(P::PumpDepth), real(P::PumpRelease)};
    fx.dist = {flag(P::DistOn), integer(P::DistType_), real(P::DistDrive), real(P::DistTone), real(P::DistMix)};
    fx.lofi = {flag(P::LofiOn), real(P::LofiBits), real(P::LofiRate), real(P::LofiMix)};
    fx.tape = {flag(P::TapeOn), real(P::TapeWow), real(P::TapeFlutter), real(P::TapeAge), real(P::TapeHiss)};
    fx.chorus = {flag(P::ChorusOn), real(P::ChorusRate), real(P::ChorusDepth), real(P::ChorusMix), integer(P::ChorusMode)};
    fx.phaser = {flag(P::PhaserOn), real(P::PhaserRate), real(P::PhaserDepth), real(P::PhaserFeedback),
                 real(P::PhaserMix)};
    bool delaySync = flag(P::DelaySync);
    fx.delay.on = flag(P::DelayOn);
    fx.delay.mode = integer(P::DelayMode_);
    fx.delay.timeL = delaySync ? beatsToSec(div(P::DelayDivL)) : real(P::DelayTimeL) / 1000.0f;
    fx.delay.timeR = delaySync ? beatsToSec(div(P::DelayDivR)) : real(P::DelayTimeR) / 1000.0f;
    fx.delay.timeL = std::min(fx.delay.timeL, 3.9f);
    fx.delay.timeR = std::min(fx.delay.timeR, 3.9f);
    fx.delay.feedback = real(P::DelayFeedback);
    fx.delay.lowCut = real(P::DelayLowCut);
    fx.delay.highCut = real(P::DelayHighCut);
    fx.delay.mix = real(P::DelayMix);
    fx.delay.width = real(P::DelayWidth);
    fx.delay.mod = real(P::DelayMod);
    fx.delay.duck = real(P::DelayDuck);
    fx.reverb = {flag(P::ReverbOn),   real(P::ReverbSize),   real(P::ReverbDecay), real(P::ReverbPredelay) / 1000.0f,
                 real(P::ReverbDamp), real(P::ReverbLowCut), real(P::ReverbMix),   real(P::ReverbWidth),
                 real(P::ReverbGate)};
    fx.modern = {real(P::ModernDouble) * era, real(P::ModernWidth) * era, real(P::ModernSpace) * era,
                 real(P::ModernGlue) * era, real(P::ModernAir) * era};
    // Modern's Space sends into the delay and reverb with their own settings, even when they are off
    if (fx.modern.space > 0.001f) {
        fx.delay.mix = (fx.delay.on ? fx.delay.mix : 0.0f) + 0.22f * fx.modern.space;
        fx.reverb.mix = (fx.reverb.on ? fx.reverb.mix : 0.0f) + 0.25f * fx.modern.space;
        fx.delay.on = fx.reverb.on = true;
    }
    fx.eq = {real(P::EqLowCut), real(P::EqLowGain), real(P::EqHighGain), real(P::EqHighCut)};
    // Sleep only after the output has been silent for longer than an echo takes to come round (and
    // the reverb's predelay), so a quiet stretch between delay repeats doesn't cut them off.
    float wait = 0.5f;
    if (fx.delay.on) wait += 1.25f * std::max(fx.delay.timeL, fx.delay.timeR) + 0.05f;
    if (fx.reverb.on) wait += fx.reverb.predelay;
    if (fx.tape.on) wait += 0.05f;
    sleepAfter = uint32_t(double(wait) * sr);
    fx.volumeDb = real(P::MasterVolume);
    fx.width = clampf(real(P::MasterWidth) * (1.0f + 0.35f * fx.modern.width), 0.0f, 2.0f);
    settingsDirty = false;
}

// Notes ---------------------------------------------------------------------------------------

void Engine::noteOn(int key, int channel, float velocity, int32_t noteId) {
    bool idle = std::none_of(voices.begin(), voices.end(), [](const Voice& v) { return v.active; });
    bool arpRunning = arpNextBeat >= 0 || !arpSounding.empty();
    if (idle && heldKeys.empty() && !arpRunning && !(transport.playing && transport.hasBeats)) {
        // free-running clock: the gate, pump and arp start their pattern on the first note
        blockBeat -= beatAt(nowOffset);
    }
    eraseIf(heldKeys, [&](const Held& h) { return h.key == key && h.channel == channel; });
    heldKeys.push_back({key, channel, velocity, noteId, ++noteCounter});
    eraseIf(sustainedKeys, [&](int k) { return k == key; });
    if (arp.on) arpKeyDown(key, velocity);
    else voiceNoteOn(key, channel, velocity, noteId);
}

void Engine::noteOff(int key, int channel, int32_t noteId) {
    eraseIf(heldKeys, [&](const Held& h) { return h.key == key && (channel < 0 || h.channel == channel); });
    if (arp.on) {
        arpKeyUp(key);
        return;
    }
    if (sustainDown) {
        if (std::find(sustainedKeys.begin(), sustainedKeys.end(), key) == sustainedKeys.end()) sustainedKeys.push_back(key);
        return;
    }
    voiceNoteOff(key, channel, noteId);
}

void Engine::choke(int key, int channel) {
    if (key < 0) {  // a wildcard choke: everything stops, the arp too
        allNotesOff();
        for (auto& v : voices)
            if (v.active) v.fastRelease();
        return;
    }
    eraseIf(heldKeys, [&](const Held& h) { return h.key == key && (channel < 0 || h.channel == channel); });
    for (auto& v : voices)
        if (v.active && v.key == key) v.fastRelease();
    if (arp.on) arpKeyUp(key);
}

void Engine::allNotesOff() {
    heldKeys.clear();
    sustainedKeys.clear();
    arpInput.clear();
    arpPhysical.clear();
    arpSequence.clear();
    arpSounding.clear();
    arpNextBeat = -1;
    for (auto& v : voices)
        if (v.active) v.release();
}

void Engine::setPitchBend(float normalized) {
    bend = std::clamp(normalized, -1.0f, 1.0f);
    gmod.bend = bend * bendRange;  // takes effect at the next control update, mid-block
}

void Engine::setPolyPressure(int key, float v) {
    for (auto& voice : voices)
        if (voice.active && voice.key == key) voice.setPressure(v);
}

void Engine::setSustain(bool down) {
    if (sustainDown && !down) {
        keyScratch.assign(sustainedKeys.begin(), sustainedKeys.end());
        sustainedKeys.clear();
        for (int k : keyScratch) {
            bool stillHeld = std::any_of(heldKeys.begin(), heldKeys.end(), [&](const Held& h) { return h.key == k; });
            if (!stillHeld) voiceNoteOff(k, -1, -1);
        }
    }
    sustainDown = down;
}

Voice* Engine::allocateVoice() {
    int used = 0;
    for (auto& v : voices)
        if (v.active && !v.stolen) ++used;
    if (used >= polyphony) {
        // steal: the quietest released voice, else the oldest held one
        Voice* victim = nullptr;
        for (auto& v : voices) {
            if (!v.active || v.stolen || v.held) continue;
            if (!victim || v.loudness() < victim->loudness()) victim = &v;
        }
        if (!victim)
            for (auto& v : voices)
                if (v.active && !v.stolen && (!victim || v.order < victim->order)) victim = &v;
        if (victim) victim->fastRelease();
    }
    for (auto& v : voices)
        if (!v.active) return &v;
    // every slot busy fading: take the quietest
    Voice* quietest = &voices[0];
    for (auto& v : voices)
        if (v.loudness() < quietest->loudness()) quietest = &v;
    quietest->kill();
    return quietest;
}

void Engine::voiceNoteOn(int key, int channel, float velocity, int32_t noteId, float accent) {
    bool anyHeld = std::any_of(voices.begin(), voices.end(), [](const Voice& v) { return v.active && v.held; });
    if (voiceMode == ModePoly) {
        for (auto& v : voices)  // same key again: let the old one ring out
            if (v.active && !v.stolen && v.key == key) v.release();
        float from = (glides() && lastPitch >= 0 && (vs.glideMode == GlideAlways || anyHeld)) ? lastPitch : -1;
        Voice* v = allocateVoice();
        v->setMirror((mirrorCoin.nextU32() >> 16) & 1);
        v->start(key, channel, noteId, velocity, from, vs, gmod, ++noteCounter);
        v->setAccent(accent);
        lastPitch = float(key);
        return;
    }
    // mono / legato: one voice, last-note priority
    Voice* mono = nullptr;
    for (auto& v : voices)
        if (v.active && !v.stolen) {
            if (!mono || v.order > mono->order) mono = &v;
        }
    bool glide = glides() && (vs.glideMode == GlideAlways || (mono && mono->held));
    if (mono && mono->held && voiceMode == ModeLegato) {
        mono->legato(key, noteId, velocity, glide);
    } else if (mono) {
        mono->start(key, channel, noteId, velocity, glide ? mono->currentPitch() : -1.0f, vs, gmod, ++noteCounter);
    } else {
        float from = (glides() && vs.glideMode == GlideAlways && lastPitch >= 0) ? lastPitch : -1.0f;
        mono = allocateVoice();
        mono->setMirror((mirrorCoin.nextU32() >> 16) & 1);
        mono->start(key, channel, noteId, velocity, from, vs, gmod, ++noteCounter);
    }
    mono->setAccent(accent);
    lastPitch = float(key);
}

void Engine::voiceNoteOff(int key, int channel, int32_t noteId) {
    if (voiceMode == ModePoly) {
        // with note ids, only that note's voice (two notes can overlap on one key)
        for (auto& v : voices)
            if (v.active && v.held && v.key == key && (noteId < 0 || v.noteId < 0 || v.noteId == noteId)) v.release();
        return;
    }
    Voice* mono = nullptr;
    for (auto& v : voices)
        if (v.active && !v.stolen && (!mono || v.order > mono->order)) mono = &v;
    if (!mono || mono->key != key) return;
    // fall back to the most recent key still held (arp notes are never in heldKeys)
    const Held* back = nullptr;
    if (!arp.on)
        for (auto& h : heldKeys)
            if (!back || h.order > back->order) back = &h;
    if (back) {
        mono->legato(back->key, back->noteId, back->velocity, glides());
        lastPitch = float(back->key);
    } else {
        mono->release();
    }
}

// Arpeggiator ---------------------------------------------------------------------------------

void Engine::arpKeyDown(int key, float velocity) {
    if (arp.latch && arpPhysical.empty()) {
        // a new chord replaces the latched one
        arpInput.clear();
    }
    eraseIf(arpPhysical, [&](int k) { return k == key; });
    arpPhysical.push_back(key);
    eraseIf(arpInput, [&](const ArpNote& n) { return n.key == key; });
    arpInput.push_back({key, velocity});
    arpBuildSequence();
    if (arpNextBeat < 0) {
        arpIndex = 0;
        arpDirection = 1;
        arpStepCount = 0;
        arpLastKey = -1;
        arpStep(beatAt(nowOffset));
    }
}

void Engine::arpKeyUp(int key) {
    eraseIf(arpPhysical, [&](int k) { return k == key; });
    if (arp.latch) return;
    eraseIf(arpInput, [&](const ArpNote& n) { return n.key == key; });
    arpBuildSequence();
    if (arpInput.empty()) {
        arpReleaseAll();
        arpNextBeat = -1;
    }
}

void Engine::arpBuildSequence() {
    auto& base = arpScratch;
    base.assign(arpInput.begin(), arpInput.end());
    if (arp.mode != ArpPlayed)
        std::sort(base.begin(), base.end(), [](const ArpNote& a, const ArpNote& b) { return a.key < b.key; });
    arpSequence.clear();
    for (int o = 0; o < arpOctavesNow; ++o)
        for (auto& n : base) arpSequence.push_back({n.key + 12 * o, n.velocity});
    if (arp.mode == ArpDown) std::reverse(arpSequence.begin(), arpSequence.end());
    if ((arp.mode == ArpUpDown || arp.mode == ArpDownUp) && arpSequence.size() > 2) {
        if (arp.mode == ArpDownUp) std::reverse(arpSequence.begin(), arpSequence.end());
        for (int i = int(arpSequence.size()) - 2; i >= 1; --i) arpSequence.push_back(arpSequence[i]);
    }
    // When the notes change (a chord's other keys arriving just after its first, or a new chord), carry on
    // from the note that played last instead of from wherever the old order's index points.
    const int size = int(arpSequence.size());
    if (arpLastKey >= 0 && size > 0 && arp.mode != ArpRandom && arp.mode != ArpChord) {
        int prev = (arpIndex - 1 + size) % size;
        if (arpIndex > size || arpSequence[size_t(prev)].key != arpLastKey) {
            for (int i = 0; i < size; ++i)
                if (arpSequence[size_t(i)].key == arpLastKey) {
                    arpIndex = (i + 1) % size;
                    break;
                }
        }
    }
}

void Engine::arpReleaseAll() {
    for (auto& s : arpSounding) voiceNoteOff(s.key, -1, -1);
    arpSounding.clear();
}

void Engine::arpStep(double beat) {
    if (arpSequence.empty()) {
        arpNextBeat = -1;
        return;
    }
    // Arp Rate modulation: up to two octaves of speed either way
    const double stepLen = arp.stepBeats / std::exp2(2.0 * double(clampf(globalDst[DstArpRate], -1.0f, 1.0f)));
    const float gateLen = clampf(arp.gate + globalDst[DstArpGate], 0.05f, 1.0f);
    const double offBeat = beat + std::max(0.02, double(gateLen)) * stepLen;
    // A note placed on a grid line can arrive a fraction of a sample early (hosts put events on whole
    // samples): within a sample of a line counts as on it, or the next step would follow at once.
    const double onLine = beatsPerSample / stepLen + 1e-6;
    // the pattern of rests and accents is locked to the song position while the host plays
    const uint64_t stepIndex = transport.playing && transport.hasBeats
                                   ? uint64_t(std::max(0.0, std::floor(beat / stepLen + onLine)))
                                   : arpStepCount;
    const int step = arp.steps[stepIndex % uint64_t(arp.patternLength)];
    auto velocity = [&](float v) { return step == ArpStepAccent ? std::min(1.0f, v + 0.45f * arp.accent) : v; };
    if (step == ArpStepRest) {
        // a rest: nothing plays and the note order waits for the next step
    } else if (arp.mode == ArpChord) {
        int octave = int(stepIndex % uint64_t(arpOctavesNow));
        for (auto& n : arpInput) {
            voiceNoteOn(n.key + 12 * octave, 0, velocity(n.velocity), -1, step == ArpStepAccent ? arp.accent : 0.0f);
            arpSounding.push_back({n.key + 12 * octave, offBeat});
        }
    } else {
        int size = int(arpSequence.size());
        int idx;
        if (arp.mode == ArpRandom) idx = int(arpRng.nextU32() % uint32_t(size));
        else idx = arpIndex % size;
        arpIndex = (idx + 1) % size;
        const auto& n = arpSequence[idx];
        arpLastKey = n.key;
        if (arp.retrig || !arpLegatoStep(n.key, velocity(n.velocity), offBeat)) {
            voiceNoteOn(n.key, 0, velocity(n.velocity), -1, step == ArpStepAccent ? arp.accent : 0.0f);
            arpSounding.push_back({n.key, offBeat});
        }
    }
    ++arpStepCount;
    double grid = std::floor(beat / stepLen + onLine) + 1.0;  // (stepLen includes the rate modulation)
    double swing = (int64_t(grid) & 1) ? double(arp.swing) * 0.33 * stepLen : 0.0;
    arpNextBeat = grid * stepLen + swing;
}

// The chip arpeggio: the arp's sounding note moves to the new key without restarting its envelopes
// (a tracker's 0xy effect). False when nothing is sounding to move.
bool Engine::arpLegatoStep(int key, float velocity, double offBeat) {
    if (arpSounding.empty()) return false;
    ArpSounding& last = arpSounding.back();
    Voice* v = nullptr;
    for (auto& voice : voices)
        if (voice.active && voice.held && !voice.stolen && voice.key == last.key && (!v || voice.order > v->order))
            v = &voice;
    if (!v) return false;
    v->legato(key, -1, velocity, false);
    last.key = key;
    last.offBeat = offBeat;
    lastPitch = float(key);
    return true;
}

double Engine::arpNextEventBeat() const {
    double next = arpNextBeat;
    for (auto& s : arpSounding)
        if (next < 0 || s.offBeat < next) next = s.offBeat;
    return next;
}

void Engine::arpProcessEvents(double beat) {
    // legato steps move the sounding note first, so its off (due at the same beat) doesn't end it
    if (!arp.retrig && arpNextBeat >= 0 && arpNextBeat <= beat + 1e-9) arpStep(arpNextBeat);
    // offs first, so a note that ends exactly on the next step doesn't cut the new one
    for (size_t i = 0; i < arpSounding.size();) {
        if (arpSounding[i].offBeat <= beat + 1e-9) {
            int key = arpSounding[i].key;
            arpSounding.erase(arpSounding.begin() + long(i));
            bool again = std::any_of(arpSounding.begin(), arpSounding.end(), [&](auto& s) { return s.key == key; });
            if (!again) voiceNoteOff(key, -1, -1);
        } else {
            ++i;
        }
    }
    if (arpNextBeat >= 0 && arpNextBeat <= beat + 1e-9) arpStep(arpNextBeat);
}

// Rendering -----------------------------------------------------------------------------------

void Engine::beginBlock(const Transport& t, uint32_t frames) {
    double prevBpm = transport.bpm;
    transport = t;
    if (!(transport.bpm > 1.0)) transport.bpm = 140;
    beatsPerSample = transport.bpm / 60.0 / sr;
    if (transport.playing && transport.hasBeats) {
        blockBeat = transport.beatPos;
        // a jump (loop, relocate, start) re-syncs the arp to the new position
        if (lastHostBeat < 0 || std::fabs(blockBeat - lastHostBeat) > 0.01) {
            if (arpNextBeat >= 0) {
                arpReleaseAll();
                arpNextBeat = blockBeat;
            }
        }
        lastHostBeat = blockBeat + double(frames) * beatsPerSample;
    } else {
        blockBeat = freeBeat;
        lastHostBeat = -1;
    }
    nowOffset = 0;
    if (frames > maxFrames) frames = maxFrames;
    std::fill(dryL.begin(), dryL.begin() + frames, 0.0f);
    std::fill(dryR.begin(), dryR.begin() + frames, 0.0f);
    if (prevBpm != transport.bpm) settingsDirty = true;
    readSettings();
    gmod.bend = bend * bendRange;
    gmod.wheel = modWheel;
    gmod.aftertouch = channelPressure;
}

void Engine::updateGlobalLfos(uint32_t n, double beat) {
    for (int l = 0; l < 2; ++l) {
        if (glfo[l].sync && transport.playing && transport.hasBeats) globalLfo[l].setPhase(beat / glfo[l].divBeats);
        else globalLfo[l].advance(double(glfo[l].hz) * double(n) / sr);
        gmod.lfo[l] = globalLfo[l].value(glfo[l].shape);
    }
    std::fill(std::begin(globalDst), std::end(globalDst), 0.0f);
    for (auto& slot : vs.matrix) {
        if (slot.dst < kFirstGlobalDst || slot.src == SrcNone) continue;
        float v = 0;
        switch (slot.src) {
            case SrcLfo1: v = gmod.lfo[0]; break;
            case SrcLfo2: v = gmod.lfo[1]; break;
            case SrcModWheel: v = gmod.wheel; break;
            case SrcAftertouch: v = gmod.aftertouch; break;
            case SrcMacro1: case SrcMacro2: case SrcMacro3: case SrcMacro4: v = gmod.macros[slot.src - SrcMacro1]; break;
            default: break;  // per-note sources don't reach global destinations
        }
        globalDst[slot.dst] += slot.amount * v;
    }
    int octaves = std::clamp(arp.octaves + int(std::lround(globalDst[DstArpOctaves] * 3.0f)), 1, 4);
    if (octaves != arpOctavesNow) {
        arpOctavesNow = octaves;
        if (arp.on) arpBuildSequence();
    }
}

void Engine::renderVoices(uint32_t offset, uint32_t n) {
    float* L = dryL.data() + offset;
    float* R = dryR.data() + offset;
    for (auto& v : voices)
        if (v.active) v.render(L, R, int(n), vs, gmod);
}

void Engine::render(uint32_t offset, uint32_t n) {
    if (settingsDirty) readSettings();
    if (offset + n > maxFrames) n = offset < maxFrames ? maxFrames - offset : 0;
    uint32_t pos = offset, end = offset + n;
    int guard = 0;
    while (pos < end) {
        uint32_t chunk = std::min<uint32_t>(end - pos, kControlBlock);
        if (arp.on) {
            double next = arpNextEventBeat();
            if (next >= 0) {
                double b0 = beatAt(pos);
                if (next <= b0 + 1e-9) {
                    if (++guard < 64) {
                        nowOffset = pos;
                        arpProcessEvents(b0);
                        continue;
                    }
                } else {
                    double samples = (next - b0) / beatsPerSample;
                    if (samples < double(chunk)) chunk = std::max<uint32_t>(1, uint32_t(std::ceil(samples)));
                }
            }
        }
        guard = 0;
        updateGlobalLfos(chunk, beatAt(pos));
        renderVoices(pos, chunk);
        pos += chunk;
    }
    nowOffset = end;
}

void Engine::endBlock(float* outL, float* outR, uint32_t frames) {
    if (frames > maxFrames) {  // hosts mustn't send more than activate() allowed: silence the rest
        std::fill(outL + maxFrames, outL + frames, 0.0f);
        std::fill(outR + maxFrames, outR + frames, 0.0f);
        frames = maxFrames;
    }
    // The free clock carries on from wherever the host's stopped, so the arp's pending steps and
    // note-offs stay in the same time base when the transport stops.
    freeBeat = blockBeat + double(frames) * beatsPerSample;

    // Switching an effect crossfades over ~10 ms (it runs on a copy while fading) instead of cutting.
    const float fadeStep = 1.0f / (0.01f * float(sr));
    auto run = [&](int slot, bool on, auto& effect, float* L, float* R, int n, auto&& apply) {
        float& f = fxFade[slot];
        if (!on && f <= 0.0f) {
            wasOn[slot] = false;
            return;
        }
        if (on && !wasOn[slot] && f <= 0.0f) effect.reset();
        wasOn[slot] = on;
        if (on && f >= 1.0f) {
            apply(L, R);
            return;
        }
        std::copy(L, L + n, fadeL.begin());
        std::copy(R, R + n, fadeR.begin());
        apply(fadeL.data(), fadeR.data());
        for (int i = 0; i < n; ++i) {
            f = clampf(f + (on ? fadeStep : -fadeStep), 0.0f, 1.0f);
            L[i] += (fadeL[i] - L[i]) * f;
            R[i] += (fadeR[i] - R[i]) * f;
        }
    };
    auto c01 = [](float v) { return clampf(v, 0.0f, 1.0f); };
    float peakL = 0, peakR = 0, blockGr = 0;

    for (uint32_t pos = 0; pos < frames; pos += kFxBlock) {
        uint32_t n = std::min<uint32_t>(kFxBlock, frames - pos);
        float* L = dryL.data() + pos;
        float* R = dryR.data() + pos;
        double beat = beatAt(pos);
        int ni = int(n);

        // Era's doubler first, so the effects see the doubled part
        doubler.set(fx.modern.dbl);
        if (!doubler.idle()) doubler.process(L, R, ni);
        run(1, fx.dist.on, dist, L, R, ni, [&](float* l, float* r) {
            dist.set(fx.dist.type, c01(fx.dist.drive + globalDst[DstDistDrive]), fx.dist.tone, fx.dist.mix);
            dist.process(l, r, ni);
        });
        run(0, fx.lofi.on, lofi, L, R, ni, [&](float* l, float* r) {
            lofi.set(fx.lofi.bits, fx.lofi.rate, c01(fx.lofi.mix + globalDst[DstLofiMix]));
            lofi.process(l, r, ni);
        });
        run(2, fx.chorus.on, chorus, L, R, ni, [&](float* l, float* r) {
            chorus.set(fx.chorus.rate, fx.chorus.depth, c01(fx.chorus.mix + globalDst[DstChorusMix]), fx.chorus.mode);
            chorus.process(l, r, ni);
        });
        run(3, fx.phaser.on, phaser, L, R, ni, [&](float* l, float* r) {
            phaser.set(fx.phaser.rate, fx.phaser.depth, fx.phaser.feedback, c01(fx.phaser.mix + globalDst[DstPhaserMix]));
            phaser.process(l, r, ni);
        });
        run(4, fx.delay.on, delay, L, R, ni, [&](float* l, float* r) {
            delay.set(fx.delay.mode, fx.delay.timeL, fx.delay.timeR, c01(fx.delay.feedback + globalDst[DstDelayFeedback]),
                      fx.delay.lowCut, fx.delay.highCut, c01(fx.delay.mix + globalDst[DstDelayMix]), fx.delay.width,
                      fx.delay.mod, fx.delay.duck);
            delay.process(l, r, ni);
        });
        run(5, fx.reverb.on, reverb, L, R, ni, [&](float* l, float* r) {
            reverb.set(c01(fx.reverb.size + globalDst[DstReverbSize]), fx.reverb.decay, fx.reverb.predelay,
                       fx.reverb.damp, fx.reverb.lowCut, c01(fx.reverb.mix + globalDst[DstReverbMix]), fx.reverb.width,
                       fx.reverb.gate);
            reverb.process(l, r, ni);
        });
        // the whole part on tape (after the reverb, as if the mix was recorded to a cassette)
        run(7, fx.tape.on, tape, L, R, ni, [&](float* l, float* r) {
            tape.set(c01(fx.tape.wow + globalDst[DstTapeWow]), fx.tape.flutter, fx.tape.age, fx.tape.hiss);
            tape.process(l, r, ni);
        });
        eq.set(fx.eq.lowCut, fx.eq.lowGain, fx.eq.highGain, fx.eq.highCut);
        eq.process(L, R, ni);
        air.set(fx.modern.air);
        if (!air.idle()) air.process(L, R, ni);
        glue.set(fx.modern.glue);
        if (!glue.idle()) glue.process(L, R, ni);
        run(6, fx.pump.on, pump, L, R, ni, [&](float* l, float* r) {
            pump.set(fx.pump.periodBeats, c01(fx.pump.depth + globalDst[DstPumpDepth]), fx.pump.release);
            pump.process(l, r, ni, beat, beatsPerSample);
        });

        volume.set(dbToGain(fx.volumeDb));
        width.set(fx.width);
        for (int i = 0; i < ni; ++i) {
            float w = width.next();
            float g = volume.next() * kOutputGain;
            // side minus its low-pass rather than a high-pass: no phase shift on the side channel
            // above the corner, so hard-panned sounds stay where they are
            float mid = 0.5f * (L[i] + R[i]), side = 0.5f * (L[i] - R[i]) * w;
            side -= sideLowpass.lowpass(side);
            L[i] = (mid + side) * g;
            R[i] = (mid - side) * g;
        }
        limiter.process(L, R, ni);
        blockGr = std::max(blockGr, limiter.gainReductionDb());
        for (int i = 0; i < ni; ++i) {
            outL[pos + i] = L[i];
            outR[pos + i] = R[i];
            peakL = std::max(peakL, std::fabs(L[i]));
            peakR = std::max(peakR, std::fabs(R[i]));
        }
    }

    meterL.store(std::max(meterL.load(std::memory_order_relaxed), peakL), std::memory_order_relaxed);
    meterR.store(std::max(meterR.load(std::memory_order_relaxed), peakR), std::memory_order_relaxed);
    limiterDb.store(std::max(limiterDb.load(std::memory_order_relaxed), blockGr), std::memory_order_relaxed);
    int count = 0;
    const Voice* newest = nullptr;
    for (auto& v : voices)
        if (v.active && !v.stolen) {
            ++count;
            if (!newest || v.order > newest->order) newest = &v;
        }
    seqStep.store(vs.seqOn && newest ? newest->seqStepNow(vs) : -1, std::memory_order_relaxed);
    voiceCount.store(count, std::memory_order_relaxed);

    if (count == 0 && std::max(peakL, peakR) < 3e-6f) silentSamples += frames;
    else silentSamples = 0;
}

bool Engine::isSleeping() const {
    bool anyVoice = std::any_of(voices.begin(), voices.end(), [](const Voice& v) { return v.active; });
    return !anyVoice && arpNextBeat < 0 && arpSounding.empty() && silentSamples > sleepAfter;
}

}  // namespace wr
