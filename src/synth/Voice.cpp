#include "synth/Voice.h"

#include <algorithm>
#include <cmath>

namespace polybrisk
{

namespace
{
constexpr double declickSeconds = 0.002;

inline double noteToHz (double midiNote) noexcept
{
    return 440.0 * std::exp2 ((midiNote - 69.0) / 12.0);
}
} // namespace

void Voice::prepare (double sampleRate, std::uint32_t seedValue) noexcept
{
    const double sr = sampleRate > 0.0 ? sampleRate : 44100.0;
    fadeLength = std::max (8, static_cast<int> (declickSeconds * sr));

    oscA.seed (seedValue * 2654435761u + 0x1234567u);
    oscB.seed (seedValue * 40503u + 0x7654321u);
    noiseBurst.seed (seedValue * 747796405u + 0x2545f491u);
    noiseState = seedValue * 1664525u + 0x3c6ef35fu;
    lfoSeed = seedValue * 0x85ebca6bu + 0x27d4eb2fu;
    reset();
}

void Voice::reset() noexcept
{
    amp.reset();
    filterEnv.reset();
    filter.reset();
    noiseBurst.stop();
    filterG = 0.0f;
    filterGStep = 0.0f;
    filterRampLeft = 0;
    pitchSnapOffset = 0.0;
    glidePitch = 0.0;
    glideStep = 0.0;
    glideTicksLeft = 0;
    pendingGlideFrom = -1.0;
    subPhase = 0.0;
    noiseLowPass = 0.0f;
    lfoPulseWidth = 0.0;
    ampMod = 1.0f;
    ampModTarget = 1.0f;
    samplesSinceStart = 0;

    for (auto& e : modEnv)
        e.reset();

    modSources = {};
    clearModMatrix();
    modLevel = {};
    modPan = 0.0f;
    active = false;
    keyDown = false;
    sustained = false;
    pendingStart = false;
    note = -1;
    noteId = 0;
    velocity = 0.0f;
    gainVelocity = 0.0f;
    age = 0;
    fadeSamplesLeft = 0;
}

void Voice::start (int midiNote, float newVelocity, std::uint64_t noteAge, const VoiceControl& control, std::uint32_t id,
                   double glideFromNote) noexcept
{
    noteId = id;
    pendingGlideFrom = glideFromNote;
    note = std::clamp (midiNote, 0, 127);
    velocity = std::clamp (newVelocity, 0.0f, 1.0f);
    age = noteAge;
    keyDown = true;
    sustained = false;

    if (active)
    {
        // スティール: 現在の音を短くフェードアウトしてから新しいノートを開始する
        pendingStart = true;

        if (fadeSamplesLeft <= 0)
            fadeSamplesLeft = fadeLength;
    }
    else
    {
        beginNote (control);
    }
}

void Voice::beginNote (const VoiceControl& control) noexcept
{
    pendingStart = false;
    fadeSamplesLeft = 0;
    active = true;
    gainVelocity = velocity;    // 新しいノートの音量は、ここで初めて反映する (スティールのフェード中は前のノートの音量のまま)

    if (control.oscA.retrigger)
        oscA.retrigger();

    if (control.oscB.retrigger)
        oscB.retrigger();

    amp.reset();
    amp.noteOn();
    filterEnv.reset();
    filterEnv.noteOn();

    for (auto& e : modEnv)
    {
        e.reset();
        e.noteOn();
    }

    filter.reset();
    samplesSinceStart = 0;
    subPhase = 0.0;
    noiseLowPass = 0.0f;
    modLevel = {};      // 前のノートの足し分を引きずらない (ルートがあれば、下の updateModulation が目標値にする)
    modPan = 0.0f;
    beginGlide (pendingGlideFrom, control);
    pendingGlideFrom = -1.0;

    if (control.transient.noiseActive)
        noiseBurst.trigger();
    else
        noiseBurst.stop();

    updateModulation (control, true);

    // フェード中に鍵盤が離されていた場合は、すぐに Release へ進める
    if (! keyDown && ! sustained)
        releaseEnvelopes();
}

void Voice::beginGlide (double fromPitch, const VoiceControl& control) noexcept
{
    const auto target = static_cast<double> (note);

    if (fromPitch < 0.0 || control.glideSamples <= 0.0 || fromPitch == target)
    {
        glidePitch = target;
        glideStep = 0.0;
        glideTicksLeft = 0;
        return;
    }

    // 指定時間で直線的に (semitone 単位で) 目標へ進む
    glideTicksLeft = std::max (1, static_cast<int> (control.glideSamples / controlBlockSize));
    glidePitch = fromPitch;
    glideStep = (target - fromPitch) / glideTicksLeft;
}

void Voice::changeNote (int midiNote, float newVelocity, bool retrigger, std::uint64_t noteAge, const VoiceControl& control) noexcept
{
    const double from = glidePitch;
    note = std::clamp (midiNote, 0, 127);
    age = noteAge;
    keyDown = true;
    sustained = false;

    if (pendingStart)
    {
        // スティールのフェード中: 始まる前のノートを差し替えるだけ
        velocity = std::clamp (newVelocity, 0.0f, 1.0f);
        return;
    }

    beginGlide (from, control);

    if (retrigger)
    {
        // いまのレベルから Attack をやり直す (レベルを 0 に戻さないのでクリックしない)
        velocity = std::clamp (newVelocity, 0.0f, 1.0f);
        amp.noteOn();
        filterEnv.noteOn();

        for (auto& e : modEnv)
            e.noteOn();

        samplesSinceStart = 0;

        if (control.transient.noiseActive)
            noiseBurst.trigger();
    }
}

void Voice::releaseEnvelopes() noexcept
{
    amp.noteOff();
    filterEnv.noteOff();

    for (auto& e : modEnv)
        e.noteOff();
}

void Voice::updateModulation (const VoiceControl& control, bool jump) noexcept
{
    // グライド: コントロール周期ごとに 1 歩進む
    if (! jump && glideTicksLeft > 0)
    {
        glidePitch += glideStep;

        if (--glideTicksLeft == 0)
            glidePitch = static_cast<double> (note);
    }

    // LFO: Key Sync ならノートオンからの経過時間、そうでなければ全ボイス共通の位相
    double lfoValue = 0.0;

    if (control.lfo.active)
    {
        const auto& l = control.lfo;
        const double phase = l.retrigger ? static_cast<double> (samplesSinceStart) * l.cyclesPerSample : l.globalPhase;
        const std::uint32_t seed = l.retrigger ? lfoSeed + static_cast<std::uint32_t> (age) * 2654435761u : 0x51ed270bu;
        lfoValue = lfo::value (l.wave, phase, seed);

        if (l.fadeSamples > 0.0)
        {
            const double x = std::clamp (static_cast<double> (samplesSinceStart) / l.fadeSamples, 0.0, 1.0);
            lfoValue *= x * x * (3.0 - 2.0 * x);
        }

        lfoPulseWidth = l.pulseWidth * lfoValue;
        ampModTarget = 1.0f - l.amp * 0.5f * (1.0f - static_cast<float> (lfoValue));
    }
    else
    {
        lfoPulseWidth = 0.0;
        ampModTarget = 1.0f;
    }

    // Mod Matrix (D-096): 効くルートがなければ何も計算しない。固定の変調の値 (上と下) には触れず、同じ行き先へ足す
    if (control.mod.anyActive)
        updateModMatrix (control, jump);
    else if (modApplied)
        clearModMatrix();

    if (modApplied)
        ampModTarget *= modAmp;

    if (jump)
        ampMod = ampModTarget;

    const auto& f = control.filter;
    double target = f.cutoffOctaves
                  + control.lfo.cutoffOctaves * lfoValue
                  + f.envOctaves * static_cast<double> (filterEnv.getLevel())
                  + f.keyTrack * (note - 60) / 12.0
                  + f.velocityOctaves * (static_cast<double> (velocity) - 1.0);

    if (modApplied)
        target += modCutoffOctaves;

    if (jump)
        cutoffLagOctaves = target;
    else
        cutoffLagOctaves += (target - cutoffLagOctaves) * f.lagCoeff;

    const float targetG = filter::cutoffToG (std::exp2 (std::clamp (cutoffLagOctaves, 0.0, 16.0)), control.sampleRate);

    if (jump)
    {
        filterG = targetG;
        filterGStep = 0.0f;
        filterRampLeft = 0;
    }
    else
    {
        filterGStep = (targetG - filterG) / static_cast<float> (controlBlockSize);
        filterRampLeft = controlBlockSize;
    }

    // Vibrato の Delay はボイスごと (ノートオンからの経過時間)。LFO の位相は全ボイス共通。
    double vibratoGate = 1.0;

    if (control.vibratoDelaySamples > 0.0)
    {
        const double x = std::clamp ((static_cast<double> (samplesSinceStart) - control.vibratoDelaySamples) / control.vibratoFadeSamples, 0.0, 1.0);
        vibratoGate = x * x * (3.0 - 2.0 * x);
    }

    pitchSnapOffset = control.transient.pitchOffsetAt (static_cast<double> (samplesSinceStart))
                    + control.pitchBendSemitones
                    + control.vibratoCents * vibratoGate / 100.0
                    + control.lfo.pitchSemitones * lfoValue;
}

void Voice::clearModMatrix() noexcept
{
    modSums = {};
    modPitch = modPitchA = modPitchB = 0.0;
    modWidthA = modWidthB = 0.0;
    modCutoffOctaves = 0.0;
    modAmp = 1.0f;
    modLevelTarget = {};
    modPanTarget = 0.0f;
    modFilterActive = false;
    modApplied = false;
}

void Voice::updateModMatrix (const VoiceControl& control, bool jump) noexcept
{
    using mod::Dest;
    using mod::Source;
    const auto& m = control.mod;
    auto& s = modSources;
    const auto at = [] (Source source) { return static_cast<std::size_t> (source); };

    // --- ソース (自然な範囲)。Global のソースは、エンジンが計算した値をそのまま使う ---
    s = m.global;

    if (m.uses (Source::lfo1))
    {
        // 固定の LFO と同じ値 (Key Sync、Fade を含む)。固定の深さがすべて 0 でも、ここでは計算する
        const auto& l = control.lfo;
        const double phase = l.retrigger ? static_cast<double> (samplesSinceStart) * l.cyclesPerSample : l.globalPhase;
        const std::uint32_t seed = l.retrigger ? lfoSeed + static_cast<std::uint32_t> (age) * 2654435761u : 0x51ed270bu;
        double value = lfo::value (l.wave, phase, seed);

        if (l.fadeSamples > 0.0)
        {
            const double x = std::clamp (static_cast<double> (samplesSinceStart) / l.fadeSamples, 0.0, 1.0);
            value *= x * x * (3.0 - 2.0 * x);
        }

        s[at (Source::lfo1)] = static_cast<float> (value);
    }

    if (m.uses (Source::lfo2) && m.lfo2Voice)
    {
        // Scope = Voice: Retrigger ならノートオンからの経過時間、Free なら全ボイス共通の位相
        const double phase = m.lfo2Retrigger ? static_cast<double> (samplesSinceStart) * m.lfo2CyclesPerSample : m.lfo2GlobalPhase;
        const std::uint32_t seed = m.lfo2Retrigger ? (lfoSeed ^ 0x9e3779b9u) + static_cast<std::uint32_t> (age) * 2246822519u : 0x2f6b1d35u;
        s[at (Source::lfo2)] = static_cast<float> (lfo::value (m.lfo2Wave, phase, seed));
    }

    s[at (Source::modEnv1)] = modEnv[0].getLevel();
    s[at (Source::modEnv2)] = modEnv[1].getLevel();
    s[at (Source::ampEnv)] = amp.getLevel();
    s[at (Source::filterEnv)] = filterEnv.getLevel();
    s[at (Source::velocity)] = velocity;
    s[at (Source::keyTrack)] = static_cast<float> (std::clamp ((glidePitch - 60.0) / 60.0, -1.0, 1.0));

    // --- Voice の行き先ごとの合計 (Σ Amount × ソース) ---
    std::array<float, mod::numVoiceDests> sums {};

    if (m.voiceActive)
        for (int i = 0; i < m.numRoutes; ++i)
        {
            const auto& r = m.routes[static_cast<std::size_t> (i)];

            if (mod::isVoiceDest (r.dest))
                sums[static_cast<std::size_t> (mod::voiceDestIndex (r.dest))]
                    += r.amount * mod::shape (s[at (r.source)], mod::info (r.source).bipolar, r.bipolar);
        }

    modSums = sums;
    const auto sum = [&sums] (Dest d) { return std::clamp (sums[static_cast<std::size_t> (mod::voiceDestIndex (d))], -4.0f, 4.0f); };

    modPitch = mod::pitchDepthSemitones * static_cast<double> (sum (Dest::pitch));
    modPitchA = mod::pitchDepthSemitones * static_cast<double> (sum (Dest::oscAPitch));
    modPitchB = mod::pitchDepthSemitones * static_cast<double> (sum (Dest::oscBPitch));
    modWidthA = mod::pulseWidthDepth * static_cast<double> (sum (Dest::oscAPulseWidth));
    modWidthB = mod::pulseWidthDepth * static_cast<double> (sum (Dest::oscBPulseWidth));
    modCutoffOctaves = mod::cutoffDepthOctaves * static_cast<double> (sum (Dest::cutoff));
    modAmp = std::clamp (1.0f + sum (Dest::amp), 0.0f, 2.0f);
    modLevelTarget = { sum (Dest::oscALevel), sum (Dest::oscBLevel), sum (Dest::subLevel), sum (Dest::noiseLevel) };
    modPanTarget = std::clamp (sum (Dest::pan), -1.0f, 1.0f);

    const float resonance = sum (Dest::resonance), drive = sum (Dest::filterDrive);
    modFilterActive = resonance != 0.0f || drive != 0.0f;

    if (modFilterActive)
        modFilterSettings = FilterSettings::make (control.filter.settings.character, control.filter.settings.mode,
                                                  std::clamp (control.filter.resonance + resonance, 0.0f, 1.0f),
                                                  std::clamp (control.filter.drive + drive, 0.0f, 1.0f));

    modApplied = true;

    if (jump)
    {
        modLevel = modLevelTarget;
        modPan = modPanTarget;
    }
}

void Voice::keyReleased (bool pedalDown) noexcept
{
    keyDown = false;

    if (pedalDown)
    {
        sustained = true;
        return;
    }

    if (! pendingStart)
        releaseEnvelopes();
}

void Voice::pedalReleased() noexcept
{
    if (! sustained)
        return;

    sustained = false;

    if (! keyDown && ! pendingStart)
        releaseEnvelopes();
}

void Voice::forceRelease() noexcept
{
    keyDown = false;
    sustained = false;

    if (! pendingStart)
        releaseEnvelopes();
}

void Voice::kill() noexcept
{
    keyDown = false;
    sustained = false;
    pendingStart = false;

    if (active && fadeSamplesLeft <= 0)
        fadeSamplesLeft = fadeLength;
}

void Voice::render (float* left, float* right, int numSamples, const VoiceControl& control, const VoiceLevels& levels, bool decideAtEnd) noexcept
{
    int offset = 0;

    while (active && offset < numSamples)
    {
        int chunk = numSamples - offset;

        if (fadeSamplesLeft > 0)
            chunk = std::min (chunk, fadeSamplesLeft);

        const bool wasFading = fadeSamplesLeft > 0;
        renderChunk (left + offset, right + offset, chunk, control, levels, offset);
        offset += chunk;

        // フェードの終わりはサンプルの数で決まる (ブロックの切り方によらない) ので、いつでも判定する。
        // アンプのエンベロープの終わりと Noise Burst の終わりは、決定点でだけ判定する
        const bool fadeFinished = wasFading && fadeSamplesLeft == 0;

        if (fadeFinished || (decideAtEnd && offset == numSamples))
        {
            finishIfEnded (control, fadeFinished);
            noiseBurst.decide();
        }
    }
}

void Voice::finishIfEnded (const VoiceControl& control, bool fadeFinished) noexcept
{
    if (pendingStart && (fadeFinished || ! amp.isActive()))
    {
        // 古い音が消えたので、待たせていた新しいノートを開始する
        beginNote (control);
    }
    else if (fadeFinished || ! amp.isActive())
    {
        amp.reset();
        filterEnv.reset();

        for (auto& e : modEnv)
            e.reset();

        noiseBurst.stop();
        fadeSamplesLeft = 0;
        active = false;
    }
}

void Voice::settle (const VoiceControl& control) noexcept
{
    if (! active)
        return;

    finishIfEnded (control, false);
    noiseBurst.decide();
}

void Voice::renderChunk (float* left, float* right, int numSamples, const VoiceControl& control, const VoiceLevels& levels, int offset) noexcept
{
    const float* levelA = levels.a + offset;
    const float* levelB = levels.b + offset;

    float aL[controlBlockSize] = {};
    float aR[controlBlockSize] = {};
    float bL[controlBlockSize] = {};
    float bR[controlBlockSize] = {};

    const double inverseSampleRate = 1.0 / control.sampleRate;
    const double basePitch = glidePitch + pitchSnapOffset; // Pitch Snap は OSC A/B 共通 (各 OSC の Tune は保持)

    // LFO → Pulse Width (深さ 0 のときは元の値をそのまま使う)。Mod Matrix の足し分は、ルートがあるときだけ足す
    const auto widthFor = [this, &control] (double base, double matrix)
    {
        if (modApplied && matrix != 0.0)
            return std::clamp (base + lfoPulseWidth + matrix, 0.05, 0.95);

        return control.lfo.active ? std::clamp (base + lfoPulseWidth, 0.05, 0.95) : base;
    };

    double pitchA = basePitch + control.oscA.pitchOffset;
    double pitchB = basePitch + control.oscB.pitchOffset;
    double pitchSub = basePitch + control.sub.pitchOffset;

    if (modApplied)
    {
        pitchA += modPitch + modPitchA;
        pitchB += modPitch + modPitchB;
        pitchSub += modPitch;
    }

    if (control.oscA.enabled)
        oscA.render (aL, aR, numSamples, control.oscA.waveform,
                     noteToHz (pitchA) * inverseSampleRate,
                     control.oscA.layout, widthFor (control.oscA.pulseWidth, modWidthA));

    if (control.oscB.enabled)
        oscB.render (bL, bR, numSamples, control.oscB.waveform,
                     noteToHz (pitchB) * inverseSampleRate,
                     control.oscB.layout, widthFor (control.oscB.pulseWidth, modWidthB));

    // Mod Matrix → レベル: エンジンのレベル (全ボイス共通) に、このボイスの足し分をなだらかに足す。
    // ルートがなく、足し分も 0 に戻っていれば、エンジンのレベルをそのまま使う
    float modLevelA[controlBlockSize], modLevelB[controlBlockSize], modLevelSub[controlBlockSize], modLevelNoise[controlBlockSize];
    const float* levelSub = levels.sub + offset;
    const float* levelNoise = levels.noise + offset;
    const bool levelsModulated = modLevelTarget[0] != 0.0f || modLevelTarget[1] != 0.0f || modLevelTarget[2] != 0.0f || modLevelTarget[3] != 0.0f
                              || modLevel[0] != 0.0f || modLevel[1] != 0.0f || modLevel[2] != 0.0f || modLevel[3] != 0.0f;

    if (levelsModulated)
    {
        const float k = control.mod.smoothing;

        for (int i = 0; i < numSamples; ++i)
        {
            for (std::size_t n = 0; n < 4; ++n)
            {
                modLevel[n] += (modLevelTarget[n] - modLevel[n]) * k;

                if (std::abs (modLevelTarget[n] - modLevel[n]) < 1.0e-6f)
                    modLevel[n] = modLevelTarget[n];
            }

            modLevelA[i] = std::clamp (levelA[i] + modLevel[0], 0.0f, 1.0f);
            modLevelB[i] = std::clamp (levelB[i] + modLevel[1], 0.0f, 1.0f);
            modLevelSub[i] = std::clamp (levelSub[i] + modLevel[2], 0.0f, 1.0f);
            modLevelNoise[i] = std::clamp (levelNoise[i] + modLevel[3], 0.0f, 1.0f);
        }

        levelA = modLevelA;
        levelB = modLevelB;
        levelSub = modLevelSub;
        levelNoise = modLevelNoise;
    }

    // Voice Mix: OSC A + OSC B + Transient → Filter → Amp (SPEC §2)
    float mixL[controlBlockSize];
    float mixR[controlBlockSize];

    for (int i = 0; i < numSamples; ++i)
    {
        mixL[i] = aL[i] * levelA[i] + bL[i] * levelB[i];
        mixR[i] = aR[i] * levelA[i] + bR[i] * levelB[i];
    }

    if (control.sub.enabled)
    {
        // Sub: ユニゾンなしの 1 声をセンターに足す
        const double inc = std::min (0.45, noteToHz (pitchSub) * inverseSampleRate);

        for (int i = 0; i < numSamples; ++i)
        {
            const double v = control.sub.wave == SubWave::square ? osc::pulse (subPhase, inc, 0.5) : osc::sine (subPhase);
            const float s = static_cast<float> (v) * levelSub[i];
            mixL[i] += s;
            mixR[i] += s;
            subPhase = osc::wrap01 (subPhase + inc);
        }
    }

    if (control.noise.enabled)
    {
        for (int i = 0; i < numSamples; ++i)
        {
            noiseState ^= noiseState << 13;
            noiseState ^= noiseState >> 17;
            noiseState ^= noiseState << 5;
            const float white = static_cast<float> (noiseState >> 8) * (2.0f / 16777216.0f) - 1.0f;

            noiseLowPass += (white - noiseLowPass) * control.noise.colourCoeff;
            const float s = (control.noise.colourHighPass ? white - noiseLowPass : noiseLowPass) * control.noise.gain * levelNoise[i];
            mixL[i] += s;
            mixR[i] += s;
        }
    }

    if (noiseBurst.isRunning())
        noiseBurst.render (mixL, mixR, numSamples, control.transient);

    const int rampSamples = std::min (numSamples, filterRampLeft);
    const float gStep = filterRampLeft > 0 ? filterGStep : 0.0f;
    const FilterSettings& filterSettings = modFilterActive ? modFilterSettings : control.filter.settings;

    if (rampSamples > 0)
        filter.process (mixL, mixR, rampSamples, filterSettings, filterG, gStep);

    filterG += gStep * static_cast<float> (rampSamples);
    filterRampLeft -= rampSamples;

    if (rampSamples < numSamples)
        filter.process (mixL + rampSamples, mixR + rampSamples, numSamples - rampSamples, filterSettings, filterG, 0.0f);

    // ベロシティ → 音量。Mono の Retrigger や Legato で鳴っている途中にベロシティが変わると、そのまま掛けると
    // 1 サンプルで音量が跳んでクリックになる。約 5 ms (48 kHz) でなめらかに追わせる
    constexpr float velocityFollow = 0.004f;
    const float fadeStep = 1.0f / static_cast<float> (fadeLength);

    const bool runModEnv1 = control.mod.uses (mod::Source::modEnv1);
    const bool runModEnv2 = control.mod.uses (mod::Source::modEnv2);
    const bool panModulated = modPanTarget != 0.0f || modPan != 0.0f;

    for (int i = 0; i < numSamples; ++i)
    {
        filterEnv.next (control.filter.env);

        if (runModEnv1)
            modEnv[0].next (control.mod.env[0]);

        if (runModEnv2)
            modEnv[1].next (control.mod.env[1]);

        ampMod += (ampModTarget - ampMod) * 0.06f;
        gainVelocity += ((pendingStart ? gainVelocity : velocity) - gainVelocity) * velocityFollow;
        const float baseGain = (1.0f - control.velocityToAmp + control.velocityToAmp * gainVelocity) * voiceGain;
        float gain = amp.next (control.amp) * baseGain * ampMod;

        if (fadeSamplesLeft > 0)
        {
            gain *= static_cast<float> (fadeSamplesLeft) * fadeStep;
            --fadeSamplesLeft;
        }

        if (panModulated)
        {
            // Mod Matrix → Pan: 左右のバランス (中央では何も変えない。右へ振ると左が下がる)
            modPan += (modPanTarget - modPan) * control.mod.smoothing;

            if (std::abs (modPanTarget - modPan) < 1.0e-6f)
                modPan = modPanTarget;

            left[i] += mixL[i] * gain * (modPan > 0.0f ? 1.0f - modPan : 1.0f);
            right[i] += mixR[i] * gain * (modPan < 0.0f ? 1.0f + modPan : 1.0f);
            continue;
        }

        left[i] += mixL[i] * gain;
        right[i] += mixR[i] * gain;
    }

    samplesSinceStart += numSamples;
}

} // namespace polybrisk
