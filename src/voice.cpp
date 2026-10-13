#include "voice.hpp"

namespace wr {

namespace {

constexpr float kMixHeadroom = 0.5f;  // oscillator sum into the filter

// Pitch destinations get a squared amount curve so small vibrato depths are easy to dial in.
inline float pitchCurve(float a) { return a * std::fabs(a); }

inline bool isAnalog(int t) { return t <= OscSine; }

// The NES triangle without its DAC: the sub oscillator's "Chip Tri".
const float* chipTriTable() {
    static const std::array<float, 32> t = [] {
        std::array<float, 32> a{};
        for (int i = 0; i < 32; ++i) a[i] = (float(i < 16 ? 15 - i : i - 16) - 7.5f) / 7.5f;
        return a;
    }();
    return t.data();
}

}  // namespace

void Voice::prepare(float sampleRate, uint32_t seed) {
    sr = sampleRate;
    rng = Rng(seed);
    lfo[0] = Lfo(seed * 31u + 7u);
    lfo[1] = Lfo(seed * 17u + 3u);
    for (int i = 0; i < 2; ++i) {
        hwL[i].prepare(sr);
        hwR[i].prepare(sr);
        hwL[i].family = hwR[i].family = -1;
        tableKey[i] = -1;
    }
    active = false;
}

void Voice::start(int k, int ch, int32_t id, float vel, float glideFrom, const VoiceSettings& s, const GlobalMod& g,
                  uint64_t ord) {
    bool wasActive = active && !stolen;
    key = k;
    channel = ch;
    noteId = id;
    velocity = clampf(vel, 0.0f, 1.0f);
    order = ord;
    active = true;
    held = true;
    stolen = false;
    fadeGain = 1;
    fadeStep = 0;
    pressure = 0;
    random = rng.bipolar();
    accent = 0;
    driftSemis = s.drift * rng.bipolar() * 0.12f;
    driftCutoff = s.drift * rng.bipolar() * 0.25f;
    targetPitch = float(k);
    pitch = glideFrom >= 0 ? glideFrom : targetPitch;
    glideStart = glideFrom >= 0;
    glideLeft = 0;
    noteAge = 0;
    releaseAge = 0;
    syncPending = -1;
    for (int i = 0; i < 2; ++i) {
        // a retriggered voice that is still sounding keeps its phases and filter memory (no click);
        // chips and FM key on from phase 0 like the hardware
        bool chip = !isAnalog(s.osc[i].type);
        if (!wasActive) osc[i].start(s.osc[i].retrig, rng, chip);
        lastUnison[i] = -1;
        if (s.lfo[i].retrig) lfo[i].restart(0);
    }
    if (!wasActive) {
        subPhase = weightPhase = 0;
        filterL.reset();
        filterR.reset();
        noiseTone.reset();
        noiseToneR.reset();
        for (int i = 0; i < 2; ++i) {
            hwL[i].reset();
            hwR[i].reset();
        }
    }
    amp.gate(true);
    filtEnv.gate(true);
    modEnv.gate(true);
    for (auto& e : fmEnv) e.gate(true);
    counter = 0;
    controlUpdate(s, g, 0);
    // first block starts from its own values rather than ramping in from stale ones
    gPrev = gNext;
    ampModPrev = ampModNext;
    panLPrev = panL;
    panRPrev = panR;
    levelAPrev = levelA;
    levelBPrev = levelB;
    subLvlPrev = subLvl;
    noiseLvlPrev = noiseLvl;
    weightLvlPrev = weightLvl;
    fmPrev = fmAmt;
    seqLevelPrev = seqLevel;
    counter = 0;
}

void Voice::legato(int k, int32_t id, float vel, bool glide) {
    key = k;
    noteId = id;
    held = true;
    targetPitch = float(k);
    if (glide) glideStart = true;
    else pitch = targetPitch, glideLeft = 0;
    (void)vel;  // legato notes keep the first note's velocity, like a mono synth
}

void Voice::release() {
    held = false;
    releaseAge = 0;
    amp.gate(false);
    filtEnv.gate(false);
    modEnv.gate(false);
    for (auto& e : fmEnv) e.gate(false);
}

void Voice::fastRelease() {
    stolen = true;
    held = false;
    fadeStep = 1.0f / (0.004f * sr);
}

// The tracker lanes at the voice's age: each plays its steps once, then loops from its loop step or
// holds the last.
void Voice::seqValues(const VoiceSettings& s, float& pitchOff, int& shapeOverride, float& level) const {
    pitchOff = 0;
    shapeOverride = kSeqShapeHold;
    level = 1;
    if (!s.seqOn) return;
    const long step = long(std::floor(noteAge * s.seqHz + 1e-4));
    auto at = [&](const SeqLaneSettings& l) {
        int len = std::clamp(l.length, 1, kSeqSteps);
        long i = step;
        if (i >= len) {
            int loop = l.loop;
            if (loop >= 1 && loop <= len) {
                long start = loop - 1, span = len - start;
                i = start + (i - start) % span;
            } else {
                i = len - 1;
            }
        }
        return int(l.steps[std::clamp(int(i), 0, kSeqSteps - 1)]);
    };
    pitchOff = float(at(s.lane[LanePitch]));
    shapeOverride = at(s.lane[LaneShape]);
    level = float(std::clamp(at(s.lane[LaneLevel]), 0, 15)) / 15.0f;
}

void Voice::controlUpdate(const VoiceSettings& s, const GlobalMod& g, int n) {
    float dtBlock = float(n) / sr;
    noteAge += dtBlock;
    if (!held) releaseAge += dtBlock;
    hw = clampf(1.0f - s.era, 0.0f, 1.0f);

    // Per-voice matrix sum in two passes. The first gathers what shapes the modulators themselves
    // (LFO rates, LFO and mod-envelope depths) from the other sources; the second everything else.
    float src[SrcCount] = {};
    float mods[DstCount] = {};
    src[SrcModEnv] = modEnv.level;
    src[SrcFiltEnv] = filtEnv.level;
    src[SrcAmpEnv] = amp.level;
    src[SrcVelocity] = velocity;
    src[SrcKey] = (float(key) - 60.0f) / 48.0f;
    src[SrcModWheel] = g.wheel;
    src[SrcAftertouch] = std::max(g.aftertouch, pressure);
    src[SrcRandom] = random;
    for (int m = 0; m < kMacros; ++m) src[SrcMacro1 + m] = g.macros[m];
    src[SrcEra] = g.era;
    // over the first half of the amp release, eased out, so a release dive moves while the note is still loud
    float rel = held ? 0.0f : clampf(releaseAge / std::max(0.5f * s.ampR, 0.005f), 0.0f, 1.0f);
    src[SrcRelease] = 1.0f - (1.0f - rel) * (1.0f - rel);

    // A depth that a macro is routed to starts from zero (the macro sets it); other sources, like the mod
    // wheel, add to the full depth.
    float rateMod[2] = {0, 0}, depth[3] = {1, 1, 1};  // LFO 1, LFO 2, mod env
    for (auto& slot : s.matrix) {
        if (slot.src < SrcMacro1 || slot.src > SrcMacro4) continue;
        if (slot.dst == DstLfo1Depth || slot.dst == DstLfo2Depth) depth[slot.dst - DstLfo1Depth] = 0;
        else if (slot.dst == DstModEnvDepth) depth[2] = 0;
    }
    for (auto& slot : s.matrix) {
        if (slot.src == SrcNone || slot.src == SrcLfo1 || slot.src == SrcLfo2 || slot.src == SrcModEnv) continue;
        float v = slot.amount * src[slot.src];
        // depths scale double: a full amount is 200%, so a macro at 50% gives the routing's own depth
        if (slot.dst == DstLfo1Rate || slot.dst == DstLfo2Rate) rateMod[slot.dst - DstLfo1Rate] += v;
        else if (slot.dst == DstLfo1Depth || slot.dst == DstLfo2Depth) depth[slot.dst - DstLfo1Depth] += 2.0f * v;
        else if (slot.dst == DstModEnvDepth) depth[2] += 2.0f * v;
    }
    src[SrcModEnv] *= clampf(depth[2], 0.0f, 4.0f);

    for (int i = 0; i < 2; ++i) {
        float v;
        if (s.lfo[i].retrig) {
            lfo[i].advance(double(s.lfo[i].hz * std::exp2(4.0f * rateMod[i]) * dtBlock));
            v = lfo[i].value(s.lfo[i].shape);
        } else {
            v = g.lfo[i];
        }
        if (s.lfo[i].delay > 0.0005f) v *= clampf(noteAge / s.lfo[i].delay, 0.0f, 1.0f);
        src[SrcLfo1 + i] = v * clampf(depth[i], 0.0f, 4.0f);
    }

    for (auto& slot : s.matrix) {
        if (slot.src == SrcNone || slot.dst == DstNone || slot.dst >= kFirstGlobalDst) continue;
        if (slot.dst == DstLfo1Rate || slot.dst == DstLfo2Rate || slot.dst == DstLfo1Depth ||
            slot.dst == DstLfo2Depth || slot.dst == DstModEnvDepth)
            continue;
        float a = slot.amount;
        if (slot.dst == DstPitch || slot.dst == DstOscAPitch || slot.dst == DstOscBPitch) a = pitchCurve(a);
        mods[slot.dst] += a * src[slot.src];
    }

    // envelope times can be modulated (seconds added, full amount = 2 s attack, 3 s decay, 4 s release)
    amp.set(std::max(0.0f, s.ampA + 2.0f * mods[DstAmpAttack]), std::max(0.0f, s.ampD + 3.0f * mods[DstAmpDecay]),
            s.ampS, std::max(0.0f, s.ampR + 4.0f * mods[DstAmpRelease]), sr);
    filtEnv.set(s.filtA, s.filtD, s.filtS, s.filtR, sr);
    modEnv.set(s.modA, s.modD, s.modS, s.modR, sr);

    // Glide: a straight line in pitch that arrives exactly after the glide time (an exponential
    // slide never quite gets there). Full amount adds 1 s.
    float glideTime = clampf(s.glide + mods[DstGlide], 0.0f, 3.0f);
    if (glideStart) {
        glideLeft = glideTime * sr;
        glideStart = false;
    }
    if (glideLeft > 0.0f && n > 0) {
        float frac = std::min(1.0f, float(n) / glideLeft);
        pitch += (targetPitch - pitch) * frac;
        glideLeft -= float(n);
        if (glideLeft <= 0.0f) pitch = targetPitch;
    } else if (glideLeft <= 0.0f) {
        pitch = targetPitch;
    }

    float seqPitch, seqLvl;
    int seqShape;
    seqValues(s, seqPitch, seqShape, seqLvl);
    seqLevelPrev = seqLevel;
    seqLevel = seqLvl;

    float note = pitch + s.transpose + g.bend + mods[DstPitch] * 24.0f + seqPitch;

    // FM: one frame for the note, shared by both oscillators when both play it
    useFm = (s.osc[0].on && s.osc[0].type == OscFm) || (s.osc[1].on && s.osc[1].type == OscFm);
    if (useFm) {
        const FmAlgorithmDef& alg = fmAlgorithm(s.fmAlgorithm);
        int carriers = 0;
        for (int op = 0; op < kFmOps; ++op) {
            const auto& o = s.op[op];
            fmEnv[op].set(o.a, o.d, o.s, o.r, sr);
            fmFrame.ratio[op] = o.ratio;
            fmFrame.wave[op] = o.wave;
            float lvl = clampf(o.level + mods[DstOp1Level + op] - o.velocity * (1.0f - velocity) * 0.5f, 0.0f, 1.0f);
            fmFrame.amp[op] = fmLevelAmp(lvl);
            if (alg.carriers & (1u << op)) ++carriers;
        }
        fmFrame.algorithm = s.fmAlgorithm;
        float fb = clampf(s.fmFeedback + mods[DstFmFeedback], 0.0f, 1.0f);
        fmFrame.feedback = fb * fb * kFmFbCycles / kFmModCycles;
        fmFrame.outGain = 1.0f / std::sqrt(float(std::max(carriers, 1)));
    }

    const float pitchDst[2] = {mods[DstOscAPitch], mods[DstOscBPitch]};
    const float pwDst[2] = {mods[DstOscAPW], mods[DstOscBPW]};
    const float detDst[2] = {mods[DstOscADetune], mods[DstOscBDetune]};
    float inc[2];
    for (int i = 0; i < 2; ++i) {
        const auto& o = s.osc[i];
        auto& f = frame[i];
        f.type = o.type;
        int shape = seqShape >= 0 ? seqShape : o.shape;
        f.shape = std::clamp(shape, 0, shapeCount(o.type) - 1);
        float pwNow = o.pw + pwDst[i];
        f.duty = (o.type == OscNesPulse || o.type == OscGbPulse) ? chipDuty(f.shape)
                 : o.type == OscPsgSquare                        ? 0.5f
                                                                 : pulseDuty(pwNow);
        if (o.type == OscSidCombo) f.duty = pulseDuty(pwNow);
        f.fm = &fmFrame;
        f.fmEnv = fmEnvNow;

        // stepped tables: rebuilt only when what they depend on changes
        int keyNow = -1;
        if (o.type == OscNesTriangle) keyNow = 1000 + int(hw * 200.0f);
        else if (o.type == OscAyBuzz) keyNow = 2000 + f.shape;
        else if (o.type == OscGbWave) keyNow = 3000 + f.shape;
        if (keyNow != tableKey[i]) {
            tableKey[i] = keyNow;
            if (o.type == OscNesTriangle) {
                nesTriangleTable(table[i], hw);
                f.tableSize = 32;
                f.table = table[i];
            } else if (o.type == OscAyBuzz) {
                f.tableSize = ayBuzzTable(f.shape, table[i]);
                f.table = table[i];
            } else if (o.type == OscGbWave) {
                f.table = gbWaveTable(f.shape);
                f.tableSize = 32;
            }
        }
        f.shortNoise = o.type == OscNesNoise && f.shape == 1;
        f.noiseMul = o.type == OscNesNoise ? (f.shortNoise ? kNesNoiseShort : kNesNoiseLong)
                     : o.type == OscSidNoise ? kSidNoiseClock
                                             : 1.0f;

        // the chips keep their crystal-clock pitch; only the analog oscillators drift
        float drift = isAnalog(o.type) ? driftSemis : 0.0f;
        double hz = noteToHz(note + o.pitch + pitchDst[i] * 24.0f + drift);
        if (isChip(o.type) && hw > 0.0f) {
            // what the chip's frequency registers can actually play, blended in by the hardware amount
            double clock = hz * f.noiseMul;
            double q = chipHz(o.type, clock);
            if (q > 0.0 && clock > 0.0) hz *= std::pow(q / clock, double(hw));
        }
        inc[i] = float(hz / sr);
        float det = clampf(o.detune + detDst[i], 0.0f, 1.0f);
        float wid = clampf(o.width + mods[DstWidth], 0.0f, 1.0f);
        if (o.unison != lastUnison[i] || det != lastDetune[i] || o.blend != lastBlend[i] || wid != lastWidth[i]) {
            osc[i].configure(o.unison, det, o.blend, wid, mirror);
            lastUnison[i] = o.unison;
            lastDetune[i] = det;
            lastBlend[i] = o.blend;
            lastWidth[i] = wid;
        }
        int fam = HardwareStage::familyOf(o.type, s.fmStyle);
        hwL[i].configure(fam, sr);
        hwR[i].configure(fam, sr);
        hwL[i].makeup = hwR[i].makeup = HardwareStage::levelMatch(o.type, float(hz));
    }
    incA = inc[0];
    incB = inc[1];
    incSub = std::min(noteToHz(note - 12.0f * float(s.subOctave)) / sr, 0.49f);  // like the main oscillators
    incWeight = std::min(noteToHz(note) / sr, 0.49f);

    levelAPrev = levelA;
    levelBPrev = levelB;
    subLvlPrev = subLvl;
    noiseLvlPrev = noiseLvl;
    fmPrev = fmAmt;
    levelA = s.osc[0].on ? clampf(s.osc[0].level + mods[DstOscALevel], 0.0f, 1.0f) : 0.0f;
    levelB = s.osc[1].on ? clampf(s.osc[1].level + mods[DstOscBLevel], 0.0f, 1.0f) : 0.0f;
    // Modern's Sub: weight under low notes, a sine at the note itself (so the pitch doesn't move), full
    // up to C3 and gone by C5
    weightLvlPrev = weightLvl;
    weightLvl = s.modernSub * s.era * 0.35f * clampf((72.0f - float(key)) / 24.0f + 1.0f, 0.0f, 1.0f) *
                clampf((84.0f - float(key)) / 12.0f, 0.0f, 1.0f);
    subLvl = clampf(s.subLevel + mods[DstSubLevel], 0.0f, 1.0f);
    noiseLvl = clampf(s.noiseLevel + mods[DstNoiseLevel], 0.0f, 1.0f);
    float fm = clampf(s.fm + mods[DstFM], 0.0f, 1.0f);
    fmAmt = s.osc[0].on && s.osc[1].on ? fm * fm * 1.2f : 0.0f;  // up to ~7.5 rad of phase deviation
    ringAmt = s.osc[0].on && s.osc[1].on ? clampf(s.ring + mods[DstRing], 0.0f, 1.0f) : 0.0f;
    noiseTone.set(200.0f * std::pow(100.0f, s.noiseColor), sr);
    noiseToneR.set(200.0f * std::pow(100.0f, s.noiseColor), sr);

    // filter
    float envAmt = clampf(s.envAmt + mods[DstEnvAmount] + 0.3f * accent, -1.0f, 1.0f);
    float semis = envAmt * filtEnv.level * 96.0f + s.keyTrack * (float(key) - 60.0f) +
                  s.velTrack * (velocity - 1.0f) * 48.0f + mods[DstCutoff] * 96.0f + driftCutoff * 12.0f;
    float cutoff = s.cutoff * std::exp2(semis / 12.0f);
    gPrev = gNext;
    gNext = filterG(cutoff, sr);
    resNow = clampf(s.res + mods[DstResonance], 0.0f, 1.0f);
    if (s.filterType == FltVowel) formants.set(Formants::position(cutoff), resNow, sr);
    float drv = clampf(s.drive + mods[DstDrive], 0.0f, 1.0f);
    driveNow = 1.0f + 7.0f * drv * std::sqrt(drv);

    // amp, pan
    velGain = (1.0f - s.velocitySens * (1.0f - velocity)) * dbToGain(7.0f * accent);
    ampModPrev = ampModNext;
    ampModNext = clampf(1.0f + mods[DstAmp], 0.0f, 2.0f);
    panLPrev = panL;
    panRPrev = panR;
    float pan = clampf(mods[DstPan], -1.0f, 1.0f);
    float angle = (pan + 1.0f) * kPi * 0.25f;
    panL = std::cos(angle) * 1.41421356f;
    panR = std::sin(angle) * 1.41421356f;
}

bool Voice::render(float* outL, float* outR, int n, const VoiceSettings& s, const GlobalMod& g) {
    if (!active) return false;
    const int typeA = s.osc[0].type, typeB = s.osc[1].type;
    const bool useA = s.osc[0].on, useB = s.osc[1].on;
    const bool stepA = hasSteppedGain(typeA), stepB = hasSteppedGain(typeB);
    const bool ringChip = isChip(typeB);
    const int subW = s.subWave;
    const int ftype = s.filterType;
    const float inv = 1.0f / float(kControlBlock);

    int i = 0;
    while (i < n) {
        if (counter == 0) {
            controlUpdate(s, g, kControlBlock);
            counter = kControlBlock;
        }
        int len = std::min(counter, n - i);
        int pos = kControlBlock - counter;  // position inside the control block
        for (int j = 0; j < len; ++j, ++pos) {
            float t = float(pos + 1) * inv;

            // envelopes first: the chips step their volume, so the oscillators need the level
            float e = amp.next();
            filtEnv.next();
            modEnv.next();
            if (useFm)
                for (int op = 0; op < kFmOps; ++op) fmEnvNow[op] = fmEnv[op].next();
            if (fadeStep > 0) fadeGain = std::max(0.0f, fadeGain - fadeStep);
            float gain = e * velGain * lerp(ampModPrev, ampModNext, t) * fadeGain * lerp(seqLevelPrev, seqLevel, t);

            float aL = 0, aR = 0, bL = 0, bR = 0, monoA = 0;
            float ringPhase = osc[0].centrePhase();
            float syncThis = syncPending;
            if (useA) {
                monoA = osc[0].tick(frame[0], incA, 0.0f, -1.0f, aL, aR);
                syncPending = osc[0].wrapped ? osc[0].wrapTau : -1.0f;
            }
            if (useB) {
                osc[1].tick(frame[1], incB, lerp(fmPrev, fmAmt, t) * monoA, s.sync ? syncThis : -1.0f, bL, bR);
                if (ringAmt > 0.0f) {
                    // a chip ring-modulates the way the SID does, by the other oscillator's top bit
                    float r = ringChip ? (ringPhase < 0.5f ? 1.0f : -1.0f) : monoA;
                    bL += (bL * r - bL) * ringAmt;
                    bR += (bR * r - bR) * ringAmt;
                }
            }
            // the hardware: output stages, then volume in the chip's own steps
            if (useA) {
                aL = hwL[0].process(aL, hw);
                aR = hwR[0].process(aR, hw);
                if (stepA && hw > 0.0f && gain > 1e-6f) {
                    float k = lerp(1.0f, steppedGain(typeA, gain) / gain, hw);
                    aL *= k;
                    aR *= k;
                }
            }
            if (useB) {
                bL = hwL[1].process(bL, hw);
                bR = hwR[1].process(bR, hw);
                if (stepB && hw > 0.0f && gain > 1e-6f) {
                    float k = lerp(1.0f, steppedGain(typeB, gain) / gain, hw);
                    bL *= k;
                    bR *= k;
                }
            }
            float la = lerp(levelAPrev, levelA, t), lb = lerp(levelBPrev, levelB, t);
            float wl = lerp(weightLvlPrev, weightLvl, t), weight = 0;
            if (wl > 0.0001f) {
                weight = fastSin(weightPhase) * wl;
                weightPhase += incWeight;
                if (weightPhase >= 1.0f) weightPhase -= 1.0f;
            }
            float sl = lerp(subLvlPrev, subLvl, t), nl = lerp(noiseLvlPrev, noiseLvl, t);
            float sub = 0;
            if (sl > 0.0001f) {
                switch (subW) {
                    case SubSquare: sub = blepPulse(subPhase, incSub, 0.5f); break;
                    case SubTriangle: sub = triangleWave(subPhase); break;
                    case SubChip: sub = steppedSample(chipTriTable(), 32, subPhase, incSub); break;
                    default: sub = fastSin(subPhase); break;
                }
                sub *= sl;
                subPhase += incSub;
                if (subPhase >= 1.0f) subPhase -= 1.0f;
            }
            // stereo noise: the right side half shares the left's, half its own (correlation 0.5)
            float noiseL = 0, noiseR = 0;
            if (nl > 0.0001f) {
                float n1 = rng.bipolar(), n2 = rng.bipolar();
                noiseL = noiseTone.lowpass(n1) * nl * 1.4f;
                noiseR = noiseToneR.lowpass(0.5f * n1 + 0.866f * n2) * nl * 1.4f;
            }
            const bool pre = !s.noisePost;
            float inL = (aL * la + bL * lb + sub + weight + (pre ? noiseL : 0.0f)) * kMixHeadroom;
            float inR = (aR * la + bR * lb + sub + weight + (pre ? noiseR : 0.0f)) * kMixHeadroom;

            float yL, yR;
            if (ftype == FltVowel) {
                yL = filterL.vowel(inL, formants, driveNow);
                yR = filterR.vowel(inR, formants, driveNow);
            } else {
                float gg = lerp(gPrev, gNext, t);
                yL = filterL.process(ftype, inL, gg, resNow, driveNow);
                yR = filterR.process(ftype, inR, gg, resNow, driveNow);
            }
            if (!pre) {
                yL += noiseL * kMixHeadroom;
                yR += noiseR * kMixHeadroom;
            }

            outL[i + j] += yL * gain * lerp(panLPrev, panL, t);
            outR[i + j] += yR * gain * lerp(panRPrev, panR, t);
        }
        counter -= len;
        i += len;
    }

    bool silentSustain = amp.stage == Adsr::Sustain && amp.sustain < 0.0001f && amp.level < 0.00001f;
    if (!amp.active() || (stolen && fadeGain <= 0.0f) || silentSustain) {
        active = false;
        amp.reset();
        filtEnv.reset();
        modEnv.reset();
        for (auto& e : fmEnv) e.reset();
        return false;
    }
    return true;
}

}  // namespace wr
