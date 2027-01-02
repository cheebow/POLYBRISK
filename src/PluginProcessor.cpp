#include "PluginProcessor.h"

#include "PluginEditor.h"
#include "state/Parameters.h"
#include "state/PeakHold.h"
#include "state/StateSerializer.h"

#include <bit>
#include <utility>

namespace
{
constexpr double macroSmoothingSeconds = 0.010;

bool isShortNoteOn (const juce::uint8* bytes) noexcept { return (bytes[0] & 0xf0) == 0x90 && bytes[2] != 0; }
} // namespace

PolyBriskAudioProcessor::PolyBriskAudioProcessor (const juce::File& presetRoot)
    : AudioProcessor (BusesProperties().withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "APVTS", polybrisk::params::createLayout()),
      presets (apvts, meta, presetRoot),
      onScreenKeyboard (wrapperType == juce::AudioProcessor::wrapperType_Standalone)
{
    namespace ids = polybrisk::params::id;

    const auto definitions = polybrisk::params::all();
    jassert (static_cast<int> (definitions.size()) <= maxParameters);

    for (size_t i = 0; i < definitions.size(); ++i)
    {
        auto* value = apvts.getRawParameterValue (definitions[i].id);
        jassert (value != nullptr);
        rawValues.push_back (value);
        effective[i] = definitions[i].defaultValue;
        effectiveForUi[i].store (definitions[i].defaultValue);
    }

    const auto at = [] (const char* parameterId)
    {
        const int i = polybrisk::params::indexOf (parameterId);
        jassert (i >= 0);
        return i;
    };

    const auto osc = [&at] (const polybrisk::params::OscIds& o)
    {
        return OscIndex { at (o.enabled), at (o.wave), at (o.octave), at (o.semitone), at (o.fine), at (o.level),
                          at (o.unisonVoices), at (o.detune), at (o.spread), at (o.phaseMode), at (o.pulseWidth), at (o.unisonMix) };
    };

    index.oscA = osc (ids::oscA);
    index.oscB = osc (ids::oscB);
    index.ampAttack = at (ids::ampAttack);
    index.ampDecay = at (ids::ampDecay);
    index.ampSustain = at (ids::ampSustain);
    index.ampRelease = at (ids::ampRelease);
    index.ampVelocity = at (ids::ampVelocity);
    index.transientEnabled = at (ids::transientEnabled);
    index.transientMode = at (ids::transientMode);
    index.transientAmount = at (ids::transientAmount);
    index.transientDuration = at (ids::transientDuration);
    index.transientNoiseColor = at (ids::transientNoiseColor);
    index.transientPitchSnap = at (ids::transientPitchSnap);
    index.filterCharacter = at (ids::filterCharacter);
    index.filterMode = at (ids::filterMode);
    index.filterCutoff = at (ids::filterCutoff);
    index.filterResonance = at (ids::filterResonance);
    index.filterDrive = at (ids::filterDrive);
    index.filterEnvAmount = at (ids::filterEnvAmount);
    index.filterKeyTrack = at (ids::filterKeyTrack);
    index.filterVelocity = at (ids::filterVelocity);
    index.filterEnvAttack = at (ids::filterEnvAttack);
    index.filterEnvDecay = at (ids::filterEnvDecay);
    index.filterEnvSustain = at (ids::filterEnvSustain);
    index.filterEnvRelease = at (ids::filterEnvRelease);
    index.bendUp = at (ids::bendUp);
    index.bendDown = at (ids::bendDown);
    index.bendMode = at (ids::bendMode);
    index.vibratoDepth = at (ids::vibratoDepth);
    index.vibratoRate = at (ids::vibratoRate);
    index.vibratoDelay = at (ids::vibratoDelay);
    index.outputGain = at (ids::outputGain);
    index.presetLevel = at (ids::presetLevel);
    index.aftertouchVibrato = at (ids::aftertouchVibrato);
    index.aftertouchCutoff = at (ids::aftertouchCutoff);
    index.voiceMode = at (ids::voiceMode);
    index.voiceGlide = at (ids::voiceGlide);
    index.subLevel = at (ids::subLevel);
    index.subOctave = at (ids::subOctave);
    index.subWave = at (ids::subWave);
    index.noiseLevel = at (ids::noiseLevel);
    index.noiseColor = at (ids::noiseColor);
    index.lfoWave = at (ids::lfoWave);
    index.lfoSync = at (ids::lfoSync);
    index.lfoRate = at (ids::lfoRate);
    index.lfoDivision = at (ids::lfoDivision);
    index.lfoFade = at (ids::lfoFade);
    index.lfoRetrigger = at (ids::lfoRetrigger);
    index.lfoCutoff = at (ids::lfoCutoff);
    index.lfoPulseWidth = at (ids::lfoPulseWidth);
    index.lfoPitch = at (ids::lfoPitch);
    index.lfoAmp = at (ids::lfoAmp);
    index.phaserEnabled = at (ids::phaserEnabled);
    index.phaserType = at (ids::phaserType);
    index.phaserRate = at (ids::phaserRate);
    index.phaserDepth = at (ids::phaserDepth);
    index.phaserFeedback = at (ids::phaserFeedback);
    index.phaserMix = at (ids::phaserMix);
    index.gateEnabled = at (ids::gateEnabled);
    index.gateSteps = at (ids::gateSteps);
    index.gateRate = at (ids::gateRate);
    index.gateDepth = at (ids::gateDepth);
    index.gateSmooth = at (ids::gateSmooth);
    index.gateSwing = at (ids::gateSwing);
    index.gateRestart = at (ids::gateRestart);
    index.gateStereo = at (ids::gateStereo);
    index.gateWidth = at (ids::gateWidth);
    index.arpEnabled = at (ids::arpEnabled);
    index.arpMode = at (ids::arpMode);
    index.arpRate = at (ids::arpRate);
    index.arpOctaves = at (ids::arpOctaves);
    index.arpGate = at (ids::arpGate);
    index.arpSwing = at (ids::arpSwing);
    index.arpVelocity = at (ids::arpVelocity);
    index.arpLatch = at (ids::arpLatch);
    index.arpRestart = at (ids::arpRestart);
    index.fxBypass = at (ids::fxBypass);
    index.driveEnabled = at (ids::driveEnabled);
    index.driveType = at (ids::driveType);
    index.driveDrive = at (ids::driveDrive);
    index.driveTone = at (ids::driveTone);
    index.driveMix = at (ids::driveMix);
    index.driveOutput = at (ids::driveOutput);
    index.driveAutoGain = at (ids::driveAutoGain);
    index.chorusEnabled = at (ids::chorusEnabled);
    index.chorusType = at (ids::chorusType);
    index.chorusRate = at (ids::chorusRate);
    index.chorusDepth = at (ids::chorusDepth);
    index.chorusWidth = at (ids::chorusWidth);
    index.chorusMix = at (ids::chorusMix);
    index.eqEnabled = at (ids::eqEnabled);
    index.eqLowGain = at (ids::eqLowGain);
    index.eqMidFreq = at (ids::eqMidFreq);
    index.eqMidGain = at (ids::eqMidGain);
    index.eqHighGain = at (ids::eqHighGain);
    index.imagerEnabled = at (ids::imagerEnabled);
    index.imagerWidth = at (ids::imagerWidth);
    index.imagerMonoBass = at (ids::imagerMonoBass);
    index.delayEnabled = at (ids::delayEnabled);
    index.delayMode = at (ids::delayMode);
    index.delaySync = at (ids::delaySync);
    index.delayDivision = at (ids::delayDivision);
    index.delayTime = at (ids::delayTime);
    index.delayFeedback = at (ids::delayFeedback);
    index.delayTone = at (ids::delayTone);
    index.delayMix = at (ids::delayMix);
    index.delayDucking = at (ids::delayDucking);
    index.reverbEnabled = at (ids::reverbEnabled);
    index.reverbType = at (ids::reverbType);
    index.reverbSize = at (ids::reverbSize);
    index.reverbDecay = at (ids::reverbDecay);
    index.reverbPreDelay = at (ids::reverbPreDelay);
    index.reverbTone = at (ids::reverbTone);
    index.reverbMix = at (ids::reverbMix);

    for (size_t m = 0; m < index.macros.size(); ++m)
    {
        index.macros[m] = at (ids::macros[m]);
        macroEffectiveForUi[m].store (0.5f);
    }

    index.lfo2Wave = at (ids::lfo2Wave);
    index.lfo2Sync = at (ids::lfo2Sync);
    index.lfo2Rate = at (ids::lfo2Rate);
    index.lfo2Division = at (ids::lfo2Division);
    index.lfo2Scope = at (ids::lfo2Scope);
    index.lfo2Trigger = at (ids::lfo2Trigger);

    for (size_t e = 0; e < index.modEnv.size(); ++e)
        index.modEnv[e] = { at (ids::modEnvs[e].attack), at (ids::modEnvs[e].decay), at (ids::modEnvs[e].sustain), at (ids::modEnvs[e].release) };

    // Mod Matrix の Global の行き先は、同じ ID のパラメーターの正規化した値に足す (D-096)
    for (int d = 0; d < polybrisk::mod::numParamDests; ++d)
        index.modParamDest[static_cast<size_t> (d)] = at (polybrisk::mod::dests[static_cast<size_t> (polybrisk::mod::firstParamDest + d)].parameterId);

    engine.setGlobalModSink (this);

    // Output Gain は音色の一部ではない (プリセットに保存しない) ので、動かしても Dirty にしない (D-055)
    for (const auto& d : definitions)
        if (juce::String (d.id) != ids::outputGain)
            apvts.addParameterListener (d.id, this);

    // マクロの割当・Gate パターン・Mod Matrix のルートの編集は「音色の変更」。スナップショットを作り直し、Dirty にする
    meta.onChange = [this]
    {
        pushMacroSnapshot();
        meta.setDirty (true);
    };

    // プリセットを読んだら、Arp の生成ノートを終了させる (SPEC §12)。読込による変更は Dirty にしない。
    // 読み込む前にオーディオスレッドが受けた結果 (CC で動かしたマクロの値、MIDI Learn) は、新しい音色には適用しない
    presets.onPresetLoaded = [this]
    {
        arpResetRequested.store (true);
        parametersTouched.store (false);
        startNewSoundGeneration();
    };
    pushMacroSnapshot();

    // ホストのリスナーは中継が預かる (addListener の上書き)。JUCE 側の一覧には、中継だけを入れる
    juce::AudioProcessor::addListener (&hostNotifier);
    presets.setHostNotifier (&hostNotifier);

    if (onScreenKeyboard)
        keyboardState.addListener (this);

    startTimerHz (30);
}

PolyBriskAudioProcessor::~PolyBriskAudioProcessor()
{
    stopTimer();

    if (onScreenKeyboard)
        keyboardState.removeListener (this);

    presets.onPresetLoaded = nullptr;
    presets.setHostNotifier (nullptr);
    juce::AudioProcessor::removeListener (&hostNotifier);
    meta.onChange = nullptr;

    for (const auto& d : polybrisk::params::all())
        apvts.removeParameterListener (d.id, this);
}

void PolyBriskAudioProcessor::prepareToPlay (double sampleRate, int)
{
    currentSampleRate = sampleRate > 0.0 ? sampleRate : 44100.0;
    engine.prepare (currentSampleRate);
    macrosInitialised = false;
    uiHeldNotes.fill (0);       // エンジンのボイスは消えた (音声処理は止まっている)
}

void PolyBriskAudioProcessor::releaseResources()
{
    engine.reset();
    uiHeldNotes.fill (0);
}

bool PolyBriskAudioProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    // 音声入力なし・ステレオ出力のみ (SPEC §1)
    return layouts.getMainOutputChannelSet() == juce::AudioChannelSet::stereo()
        && layouts.getMainInputChannelSet().isDisabled();
}

// ---------------------------------------------------------------------------
// マクロ設定の受け渡し
// ---------------------------------------------------------------------------
void PolyBriskAudioProcessor::pushMacroSnapshot()
{
    // 別々のスレッドの変更が、古い内容をあとから渡さないように、組み立てから渡すまでを直列にする
    const juce::ScopedLock sl (publishLock);
    settingsForAudio.publish ({ soundGeneration.load(), meta.buildSnapshot(), meta.getGatePattern(), meta.buildRouteTable() });
}

void PolyBriskAudioProcessor::beginMidiLearn (int macroIndex) noexcept
{
    learnTarget.store (macroIndex >= 0 && macroIndex < polybrisk::macro::numMacros
                           ? tagged (soundGeneration.load(), static_cast<juce::uint32> (macroIndex)) : nothing);
}

void PolyBriskAudioProcessor::startNewSoundGeneration()
{
    // 前の音色で受けた結果は、これで無効になる。今まさに前の設定で処理しているブロックが、あとから書き込むものも同じ (D-101)。
    // 新しい世代の設定を受け取ったオーディオスレッドは、CC で動かしたマクロの値より、読み込んだ値を優先する
    ++soundGeneration;
    pushMacroSnapshot();

    // 音色全体の適用が終わったところで呼ばれる (プリセットの読込、状態の復元。どちらも状態のロックの中):
    // ここで立てるので、オーディオスレッドがこの印を見たブロックは、入れ替えたあとの値を読む (D-082)
    if (restartOnSoundSwitch.load())
        soundReplaced.store (true);
}

void PolyBriskAudioProcessor::syncFromAudioThread()
{
    showExternalNotesOnKeyboard();

    // ホストへの通知は、状態のロックを離してから渡す (ロックより先に作るので、あとで消える。R-1)
    polybrisk::HostNotifier::Deferral notifications (&hostNotifier);

    // 音色全体の入れ替え (プリセットの読込、別スレッドからの状態の復元) の途中には割り込まない:
    // 入れ替えの前に受けた値を、入れ替えたあとの音色へ書き込まないようにする
    const juce::ScopedLock sl (presets.getStateLock());

    // 世代はこのロックの中でしか進まない。前の音色の設定で処理したブロックの結果は、ここで捨てる (D-101)
    const auto generation = soundGeneration.load();

    for (size_t m = 0; m < pendingMacroValue.size(); ++m)
    {
        const auto value = pendingMacroValue[m].exchange (nothing);

        if (generationOf (value) == generation)
            if (auto* parameter = apvts.getParameter (polybrisk::params::id::macros[m]))
                parameter->setValueNotifyingHost (parameter->convertTo0to1 (std::bit_cast<float> (payloadOf (value))));
    }

    notifications.valuesEdited();   // このあとに音色全体が入れ替わったら、この通知はホストへ渡さない

    // パラメーターが動いていたら Dirty にする (プリセット名の横の * 表示)
    if (parametersTouched.exchange (false))
        meta.setDirty (true);

    const auto learned = learnResult.exchange (nothing);

    if (generationOf (learned) == generation)
        meta.setMacroCc (static_cast<int> (payloadOf (learned) >> 8), static_cast<int> (payloadOf (learned) & 0xff));
}

float PolyBriskAudioProcessor::getEffectiveValue (int parameterIndex) const noexcept
{
    if (parameterIndex < 0 || parameterIndex >= static_cast<int> (rawValues.size()))
        return 0.0f;

    return effectiveForUi[static_cast<size_t> (parameterIndex)].load (std::memory_order_relaxed);
}

// ---------------------------------------------------------------------------
// オーディオスレッド
// ---------------------------------------------------------------------------
void PolyBriskAudioProcessor::readBaseValues (int numSamples) noexcept
{
    namespace macro = polybrisk::macro;

    // 新しい設定があれば受け取る (待たない)。音色が入れ替わっていたら、前の音色で CC が動かした値は使わない
    const auto previousGeneration = active.generation;

    if (settingsForAudio.take (active) && active.generation != previousGeneration)
        for (auto& runtime : macroRuntime)
            runtime.ccActive = false;

    // Base 値 (このブロックのあいだ、同じ値を使う)
    for (size_t i = 0; i < rawValues.size(); ++i)
        base[i] = rawValues[i]->load (std::memory_order_relaxed);

    // マクロの現在値 (CC で動かした直後は、パラメーターへ反映されるまで CC の値を使う)
    const float smoothing = static_cast<float> (1.0 - std::exp (-static_cast<double> (std::max (1, numSamples))
                                                                / (macroSmoothingSeconds * currentSampleRate)));
    auto& macroValues = macroBase;

    for (size_t m = 0; m < macroValues.size(); ++m)
    {
        auto& runtime = macroRuntime[m];
        const float raw = base[static_cast<size_t> (index.macros[m])];

        if (runtime.ccActive && ! juce::exactlyEqual (raw, runtime.rawAtCc))
            runtime.ccActive = false;   // ホスト / UI / 同期によってパラメーターが動いた

        const float target = runtime.ccActive ? runtime.ccValue : raw * 0.01f;

        if (! macrosInitialised)
            runtime.smoothed = target;
        else
            runtime.smoothed += (target - runtime.smoothed) * smoothing;

        // 目標にほぼ達したら目標値そのものにする (0.5 のニュートラルを厳密に保つ)
        if (std::abs (target - runtime.smoothed) < 1.0e-5f)
            runtime.smoothed = target;

        macroValues[m] = runtime.smoothed;
    }

    macrosInitialised = true;
}

void PolyBriskAudioProcessor::computeEffectiveValues (const polybrisk::mod::GlobalOffsets& offsets) noexcept
{
    namespace macro = polybrisk::macro;
    const auto definitions = polybrisk::params::all();

    for (size_t i = 0; i < rawValues.size(); ++i)
        effective[i] = base[i];

    // マクロの実効値 = 基準値 + Mod Matrix の足し分 (足し分がなければ、基準値そのもの)。割当は、実効値で計算する
    std::array<float, macro::numMacros> macroValues = macroBase;

    for (size_t m = 0; m < macroValues.size(); ++m)
    {
        if (! juce::exactlyEqual (offsets.macro[m], 0.0f))
            macroValues[m] = juce::jlimit (0.0f, 1.0f, macroValues[m] + offsets.macro[m]);

        macroEffectiveForUi[m].store (macroValues[m], std::memory_order_relaxed);
    }

    // Effective = clamp (Base + Σ delta)。正規化空間で合成してから実値へ戻す (SPEC §10.2)
    for (int e = 0; e < active.macros.numEntries; ++e)
    {
        const auto& entry = active.macros.entries[static_cast<size_t> (e)];
        const int target = entry.parameterIndex;

        if (target < 0 || target >= static_cast<int> (rawValues.size()))
            continue;

        // 同じパラメーターへの最初の割当のところで、全割当の合計をまとめて計算する
        bool first = true;
        for (int previous = 0; previous < e; ++previous)
            first = first && active.macros.entries[static_cast<size_t> (previous)].parameterIndex != target;

        if (! first)
            continue;

        float sum = 0.0f;
        for (int other = e; other < active.macros.numEntries; ++other)
        {
            const auto& o = active.macros.entries[static_cast<size_t> (other)];
            if (o.parameterIndex == target)
                sum += macro::delta (o, macroValues[static_cast<size_t> (o.macroIndex)]);
        }

        if (juce::exactlyEqual (sum, 0.0f))
            continue;   // ニュートラルでは Base 値をそのまま使う (変換の丸めも入れない)

        const auto& definition = definitions[static_cast<size_t> (target)];
        const float baseNormalised = polybrisk::params::toNormalised (definition, effective[static_cast<size_t> (target)]);
        effective[static_cast<size_t> (target)] = polybrisk::params::fromNormalised (definition, juce::jlimit (0.0f, 1.0f, baseNormalised + sum));
    }

    // Mod Matrix の Global の行き先: マクロの割当の後の値に、正規化した空間で足す (足し分がなければ触れない)
    for (size_t d = 0; d < offsets.param.size(); ++d)
    {
        if (juce::exactlyEqual (offsets.param[d], 0.0f))
            continue;

        const auto target = static_cast<size_t> (index.modParamDest[d]);
        const auto& definition = definitions[target];
        const float normalised = polybrisk::params::toNormalised (definition, effective[target]);
        effective[target] = polybrisk::params::fromNormalised (definition, juce::jlimit (0.0f, 1.0f, normalised + offsets.param[d]));
    }

    for (size_t i = 0; i < rawValues.size(); ++i)
        effectiveForUi[i].store (effective[i], std::memory_order_relaxed);
}

void PolyBriskAudioProcessor::applyGlobalModulation (const polybrisk::mod::GlobalOffsets& offsets, polybrisk::EngineParams& params) noexcept
{
    // オーディオスレッド (エンジンのコントロール周期から)。このブロックの基準値に、新しい足し分を適用し直す
    computeEffectiveValues (offsets);
    params = makeEngineParams();
}

polybrisk::EngineParams PolyBriskAudioProcessor::makeEngineParams() const noexcept
{
    const auto v = [this] (int i) { return effective[static_cast<size_t> (i)]; };
    const auto asInt = [&v] (int i) { return juce::roundToInt (v (i)); };

    const auto readOsc = [&] (const OscIndex& o)
    {
        polybrisk::OscParams p;
        p.enabled = v (o.enabled) >= 0.5f;
        p.waveform = static_cast<polybrisk::Waveform> (asInt (o.wave));
        p.octave = asInt (o.octave);
        p.semitone = asInt (o.semitone);
        p.fineCents = v (o.fine);
        p.level = v (o.level) * 0.01f;
        p.unisonVoices = asInt (o.unisonVoices);
        p.detune = v (o.detune) * 0.01f;
        p.spread = v (o.spread) * 0.01f;
        p.unisonMix = v (o.unisonMix) * 0.01f;
        p.retrigger = asInt (o.phaseMode) == 1;
        p.pulseWidth = v (o.pulseWidth) * 0.01f;
        return p;
    };

    polybrisk::EngineParams p;
    p.oscA = readOsc (index.oscA);
    p.oscB = readOsc (index.oscB);
    p.amp.attack = v (index.ampAttack) * 0.001f;
    p.amp.decay = v (index.ampDecay) * 0.001f;
    p.amp.sustain = v (index.ampSustain) * 0.01f;
    p.amp.release = v (index.ampRelease) * 0.001f;
    p.velocityToAmp = v (index.ampVelocity) * 0.01f;

    p.transient.enabled = v (index.transientEnabled) >= 0.5f;
    p.transient.mode = static_cast<polybrisk::TransientMode> (asInt (index.transientMode));
    p.transient.amount = v (index.transientAmount) * 0.01f;
    p.transient.duration = v (index.transientDuration) * 0.001f;
    p.transient.noiseColor = v (index.transientNoiseColor) * 0.01f;
    p.transient.pitchSnap = v (index.transientPitchSnap);

    p.filter.character = static_cast<polybrisk::FilterCharacter> (asInt (index.filterCharacter));
    p.filter.mode = static_cast<polybrisk::FilterMode> (asInt (index.filterMode));
    p.filter.cutoffHz = v (index.filterCutoff);
    p.filter.resonance = v (index.filterResonance) * 0.01f;
    p.filter.drive = v (index.filterDrive) * 0.01f;
    p.filter.envAmount = v (index.filterEnvAmount) * 0.01f;
    p.filter.keyTrack = v (index.filterKeyTrack) * 0.01f;
    p.filter.velocity = v (index.filterVelocity) * 0.01f;
    p.filterEnv.attack = v (index.filterEnvAttack) * 0.001f;
    p.filterEnv.decay = v (index.filterEnvDecay) * 0.001f;
    p.filterEnv.sustain = v (index.filterEnvSustain) * 0.01f;
    p.filterEnv.release = v (index.filterEnvRelease) * 0.001f;

    // Symmetric では Bend Up の値を上下両方に使う (SPEC §7.4)
    const bool independent = asInt (index.bendMode) == 1;
    p.performance.bendUp = v (index.bendUp);
    p.performance.bendDown = independent ? v (index.bendDown) : v (index.bendUp);
    p.performance.vibratoDepthCents = v (index.vibratoDepth);
    p.performance.vibratoRateHz = v (index.vibratoRate);
    p.performance.vibratoDelay = v (index.vibratoDelay) * 0.001f;

    p.performance.aftertouchVibratoCents = v (index.aftertouchVibrato);
    p.performance.aftertouchCutoff = v (index.aftertouchCutoff) * 0.01f;

    const auto on = [&v] (int i) { return v (i) >= 0.5f; };

    p.voiceMode = static_cast<polybrisk::VoiceMode> (asInt (index.voiceMode));
    p.glideSeconds = v (index.voiceGlide) * 0.001f;
    p.sub.level = v (index.subLevel) * 0.01f;
    p.sub.octave = asInt (index.subOctave) == 1 ? -2 : -1;
    p.sub.wave = static_cast<polybrisk::SubWave> (asInt (index.subWave));
    p.noise.level = v (index.noiseLevel) * 0.01f;
    p.noise.color = v (index.noiseColor) * 0.01f;

    p.lfo.wave = static_cast<polybrisk::LfoWave> (asInt (index.lfoWave));
    p.lfo.sync = on (index.lfoSync);
    p.lfo.rateHz = v (index.lfoRate);
    p.lfo.divisionBeats = polybrisk::params::lfoDivisionBeats (asInt (index.lfoDivision));
    p.lfo.fadeSeconds = v (index.lfoFade) * 0.001f;
    p.lfo.retrigger = on (index.lfoRetrigger);
    p.lfo.toCutoff = v (index.lfoCutoff) * 0.01f;
    p.lfo.toPulseWidth = v (index.lfoPulseWidth) * 0.01f;
    p.lfo.toPitchCents = v (index.lfoPitch);
    p.lfo.toAmp = v (index.lfoAmp) * 0.01f;

    // Mod Matrix (D-096)
    p.mod.routes = active.routes;
    p.mod.lfo2.wave = static_cast<polybrisk::LfoWave> (asInt (index.lfo2Wave));
    p.mod.lfo2.sync = on (index.lfo2Sync);
    p.mod.lfo2.rateHz = v (index.lfo2Rate);
    p.mod.lfo2.divisionBeats = polybrisk::params::lfoDivisionBeats (asInt (index.lfo2Division));
    p.mod.lfo2.voiceScope = asInt (index.lfo2Scope) == 0;
    p.mod.lfo2.retrigger = asInt (index.lfo2Trigger) == 1;

    for (size_t e = 0; e < p.mod.env.size(); ++e)
    {
        p.mod.env[e].attack = v (index.modEnv[e].attack) * 0.001f;
        p.mod.env[e].decay = v (index.modEnv[e].decay) * 0.001f;
        p.mod.env[e].sustain = v (index.modEnv[e].sustain) * 0.01f;
        p.mod.env[e].release = v (index.modEnv[e].release) * 0.001f;
    }

    p.mod.macroValues = macroBase;

    auto& fx = p.fx;
    fx.bypassAll = on (index.fxBypass);

    fx.drive.enabled = on (index.driveEnabled);
    fx.drive.type = static_cast<polybrisk::DriveType> (asInt (index.driveType));
    fx.drive.drive = v (index.driveDrive) * 0.01f;
    fx.drive.tone = v (index.driveTone) * 0.01f;
    fx.drive.mix = v (index.driveMix) * 0.01f;
    fx.drive.outputDb = v (index.driveOutput);
    fx.drive.autoGain = on (index.driveAutoGain);

    fx.phaser.enabled = on (index.phaserEnabled);
    fx.phaser.type = static_cast<polybrisk::PhaserType> (asInt (index.phaserType));
    fx.phaser.rateHz = v (index.phaserRate);
    fx.phaser.depth = v (index.phaserDepth) * 0.01f;
    fx.phaser.feedback = v (index.phaserFeedback) * 0.01f;
    fx.phaser.mix = v (index.phaserMix) * 0.01f;

    fx.chorus.enabled = on (index.chorusEnabled);
    fx.chorus.type = static_cast<polybrisk::ChorusType> (asInt (index.chorusType));
    fx.chorus.rateHz = v (index.chorusRate);
    fx.chorus.depth = v (index.chorusDepth) * 0.01f;
    fx.chorus.width = v (index.chorusWidth) * 0.01f;
    fx.chorus.mix = v (index.chorusMix) * 0.01f;

    fx.eq.enabled = on (index.eqEnabled);
    fx.eq.lowGainDb = v (index.eqLowGain);
    fx.eq.midFreqHz = v (index.eqMidFreq);
    fx.eq.midGainDb = v (index.eqMidGain);
    fx.eq.highGainDb = v (index.eqHighGain);

    fx.imager.enabled = on (index.imagerEnabled);
    fx.imager.width = v (index.imagerWidth) * 0.01f;
    fx.imager.monoBass = on (index.imagerMonoBass);

    fx.delay.enabled = on (index.delayEnabled);
    fx.delay.mode = static_cast<polybrisk::DelayMode> (asInt (index.delayMode));
    fx.delay.sync = on (index.delaySync);
    fx.delay.division = static_cast<polybrisk::DelayDivision> (asInt (index.delayDivision));
    fx.delay.timeSeconds = v (index.delayTime) * 0.001f;
    fx.delay.feedback = v (index.delayFeedback) * 0.01f;
    fx.delay.tone = v (index.delayTone) * 0.01f;
    fx.delay.mix = v (index.delayMix) * 0.01f;
    fx.delay.ducking = v (index.delayDucking) * 0.01f;

    fx.reverb.enabled = on (index.reverbEnabled);
    fx.reverb.type = static_cast<polybrisk::ReverbType> (asInt (index.reverbType));
    fx.reverb.size = v (index.reverbSize) * 0.01f;
    fx.reverb.decaySeconds = v (index.reverbDecay);
    fx.reverb.preDelaySeconds = v (index.reverbPreDelay) * 0.001f;
    fx.reverb.tone = v (index.reverbTone) * 0.01f;
    fx.reverb.mix = v (index.reverbMix) * 0.01f;

    p.gate.enabled = on (index.gateEnabled);
    p.gate.steps = polybrisk::params::gateStepCount (asInt (index.gateSteps));
    p.gate.rateBeats = polybrisk::params::gateRateBeats (asInt (index.gateRate));
    p.gate.depth = v (index.gateDepth) * 0.01f;
    p.gate.smoothSeconds = v (index.gateSmooth) * 0.001f;
    p.gate.swing = v (index.gateSwing) * 0.01f;
    p.gate.restartOnNote = asInt (index.gateRestart) == 1;
    p.gate.stereo = on (index.gateStereo);
    p.gate.width = v (index.gateWidth) * 0.01f;
    p.gate.pattern = active.gatePattern;

    p.arp.enabled = on (index.arpEnabled);
    p.arp.mode = static_cast<polybrisk::ArpMode> (asInt (index.arpMode));
    p.arp.rateBeats = polybrisk::params::arpRateBeats (asInt (index.arpRate));
    p.arp.octaves = asInt (index.arpOctaves);
    p.arp.gate = v (index.arpGate) * 0.01f;
    p.arp.swing = v (index.arpSwing) * 0.01f;
    p.arp.velocity = v (index.arpVelocity) * 0.01f;
    p.arp.latch = on (index.arpLatch);
    p.arp.restartOnNote = asInt (index.arpRestart) == 1;

    // 全体の音量 (Output Gain) × 音色ごとの補正 (Preset Level)。Output Gain の下限 -60 dB は無音として扱う
    p.outputGain = juce::Decibels::decibelsToGain (v (index.outputGain), -60.0f) * juce::Decibels::decibelsToGain (v (index.presetLevel));
    return p;
}

void PolyBriskAudioProcessor::handleMidiMessage (const juce::MidiMessage& message) noexcept
{
    if (message.isNoteOn())
    {
        engine.noteOn (message.getNoteNumber(), message.getFloatVelocity());
    }
    else if (message.isNoteOff()) // Velocity 0 の Note On も Note Off として扱われる
    {
        engine.noteOff (message.getNoteNumber());
    }
    else if (message.isChannelPressure())
    {
        engine.setAftertouch (static_cast<float> (message.getChannelPressureValue()) / 127.0f);
    }
    else if (message.isAftertouch())
    {
        // ポリフォニック・アフタータッチも、全体に効く 1 つの値として扱う (D-041)
        engine.setAftertouch (static_cast<float> (message.getAfterTouchValue()) / 127.0f);
    }
    else if (message.isPitchWheel())
    {
        const float bend = polybrisk::SynthEngine::pitchWheelToNormalised (message.getPitchWheelValue());
        engine.setPitchBend (bend);
        midiPitchBend.store (bend, std::memory_order_relaxed);        // 画面のホイールの表示用
        midiPitchBendDirty.store (true, std::memory_order_relaxed);
    }
    else if (message.isController())
    {
        const int controller = message.getControllerNumber();
        const int value = message.getControllerValue();

        if (controller == 1)
        {
            engine.setModWheel (static_cast<float> (value) / 127.0f);
            midiModWheel.store (static_cast<float> (value) / 127.0f, std::memory_order_relaxed);
            midiModWheelDirty.store (true, std::memory_order_relaxed);
        }
        else if (controller == 64)
            engine.setSustainPedal (value >= 64);
        else if (controller == 120)
        {
            engine.allSoundOff();
            uiHeldNotes.fill (0);   // 画面内鍵盤で鳴らしていたボイスも止まった: あとから届く Note Off は渡さない
        }
        else if (controller == 123)
        {
            engine.allNotesOff();
            uiHeldNotes.fill (0);
        }
        else if (polybrisk::macro::isAssignableCc (controller))
        {
            // MIDI Learn 待ちなら、この CC を対象のマクロへ割り当てる (反映はメッセージスレッド)
            // このブロックの音色より新しい音色で始めた Learn は、次のブロックに任せる。受けるあいだに取り消されたか、
            // 始め直されたら、それも消さない (D-101)
            auto target = learnTarget.load();

            if (target != nothing && generationOf (target) <= active.generation && learnTarget.compare_exchange_strong (target, nothing))
            {
                learnResult.store (tagged (active.generation, (payloadOf (target) << 8) | static_cast<juce::uint32> (controller)));
                active.macros.cc[payloadOf (target)] = controller;      // すぐ効くよう手元の設定にも入れる
            }

            for (size_t m = 0; m < active.macros.cc.size(); ++m)
            {
                if (active.macros.cc[m] != controller)
                    continue;

                auto& runtime = macroRuntime[m];
                runtime.ccValue = static_cast<float> (value) / 127.0f;
                runtime.rawAtCc = rawValues[static_cast<size_t> (index.macros[m])]->load (std::memory_order_relaxed);
                runtime.ccActive = true;
                pendingMacroValue[m].store (tagged (active.generation, std::bit_cast<juce::uint32> (runtime.ccValue * 100.0f)));
            }
        }
    }
}

// ---------------------------------------------------------------------------
// 画面内鍵盤 (Standalone)。LEGACY-001:
// 以前は juce::MidiKeyboardState::processNextMidiBuffer をオーディオスレッドで呼んでいた。この関数はロックを取り、
// バッファの全イベントを juce::MidiMessage にコピーし (長い SysEx はヒープを確保する)、画面で弾いたノートを
// ホストの MIDI バッファへ追加する (容量を超えれば確保する)。いまは、オーディオスレッドは MidiKeyboardState に触れない。
// ノートの位置と順序は、以前と同じ規則で決める。
// ---------------------------------------------------------------------------
void PolyBriskAudioProcessor::handleNoteOn (juce::MidiKeyboardState*, int midiChannel, int midiNoteNumber, float velocity)
{
    if (showingExternalNotes)
        return;

    // 画面内鍵盤は、1 つの鍵につき押下と解放が 1 対 1。MidiKeyboardState は、押したままの鍵の Note On をもう一度
    // 通知することがあるが、Note Off は 1 回しか通知しない。エンジンは Note On ごとに 1 声を鳴らすので、
    // 重なった Note On を渡すと 1 声が鳴り続ける (K-2)。外部 MIDI の同音連打は、この経路を通らない
    auto held = screenHeldKeys[static_cast<size_t> ((midiChannel - 1) & 15)][static_cast<size_t> (midiNoteNumber & 127)];

    if (held)
        return;

    held = true;
    queueUiKey (juce::MidiMessage::noteOn (midiChannel, midiNoteNumber, velocity));
}

void PolyBriskAudioProcessor::handleNoteOff (juce::MidiKeyboardState*, int midiChannel, int midiNoteNumber, float)
{
    if (showingExternalNotes)
        return;

    screenHeldKeys[static_cast<size_t> ((midiChannel - 1) & 15)].reset (static_cast<size_t> (midiNoteNumber & 127));
    queueUiKey (juce::MidiMessage::noteOff (midiChannel, midiNoteNumber));
}

void PolyBriskAudioProcessor::queueUiKey (const juce::MidiMessage& message) noexcept
{
    // MidiKeyboardState は、自分のロックを持ったままここを呼ぶ (書き手は常に 1 つ)
    const auto scope = uiKeyFifo.write (1);

    if (scope.blockSize1 + scope.blockSize2 < 1)
    {
        uiKeyOverflow.store (true);     // 一杯 (音声が止まっている)。オーディオスレッドが、鳴らしているノートを止める
        return;
    }

    const auto* raw = message.getRawData();
    auto& slot = uiKeyQueue[static_cast<size_t> (scope.blockSize1 > 0 ? scope.startIndex1 : scope.startIndex2)];
    slot.timeMs = juce::Time::getMillisecondCounter();
    slot.midi = { { raw[0], raw[1], raw[2] } };
}

int PolyBriskAudioProcessor::takeUiKeys (int numSamples) noexcept
{
    std::array<juce::uint32, uiKeyCapacity> times;
    int count = 0;

    {
        const auto scope = uiKeyFifo.read (uiKeyFifo.getNumReady());

        const auto take = [&] (int start, int size)
        {
            for (int i = 0; i < size && count < uiKeyCapacity; ++i)
            {
                const auto& key = uiKeyQueue[static_cast<size_t> (start + i)];
                times[static_cast<size_t> (count)] = key.timeMs;
                uiKeysThisBlock[static_cast<size_t> (count)].midi = key.midi;
                ++count;
            }
        };

        take (scope.startIndex1, scope.blockSize1);
        take (scope.startIndex2, scope.blockSize2);
    }

    if (count == 0)
        return 0;

    // 最後のノートより 500 ms 以上古い Note On は捨てる (音声が止まっていたあいだに弾いたノートを、あとからまとめて
    // 鳴らさない。MidiKeyboardState がしていたのと同じ)。
    // Note Off は、古くても捨てずにブロックの先頭へ置く: そのノートをエンジンで鳴らしているなら、止めなければ
    // 鳴り続ける (K-1)。渡すかどうかは、処理するところで決める (processBlock)
    const juce::uint32 last = times[static_cast<size_t> (count - 1)];
    int firstRecent = 0;

    while (firstRecent < count && static_cast<juce::int32> (last - times[static_cast<size_t> (firstRecent)]) > 500)
        ++firstRecent;

    // 弾いた時刻の間隔を保って、ブロックの中に並べる (以前と同じ式)
    const juce::uint32 firstTime = times[static_cast<size_t> (std::min (firstRecent, count - 1))];
    const double scale = numSamples / static_cast<double> (static_cast<juce::int32> (last - firstTime) + 1);
    const int lastPosition = std::max (0, numSamples - 1);
    int kept = 0;

    for (int i = 0; i < count; ++i)
    {
        const auto midi = uiKeysThisBlock[static_cast<size_t> (i)].midi;
        const bool recent = i >= firstRecent;

        if (! recent && isShortNoteOn (midi.bytes))
            continue;

        const double offset = recent ? static_cast<double> (static_cast<juce::int32> (times[static_cast<size_t> (i)] - firstTime)) : 0.0;
        uiKeysThisBlock[static_cast<size_t> (kept++)] = { juce::jlimit (0, lastPosition, juce::roundToInt (offset * scale)), midi };
    }

    return kept;
}

void PolyBriskAudioProcessor::noteForKeyboardDisplay (const juce::MidiMessageMetadata& metadata) noexcept
{
    // 鍵盤の表示に使うのは、Note On / Note Off / All Notes Off だけ
    const int status = metadata.data[0] & 0xf0;

    if (metadata.numBytes != 3 || ! (status == 0x90 || status == 0x80 || (status == 0xb0 && metadata.data[1] == 123)))
        return;

    const auto scope = displayFifo.write (1);

    if (scope.blockSize1 + scope.blockSize2 < 1)
    {
        displayOverflow.store (true, std::memory_order_relaxed);    // 表示だけの話。メッセージスレッドが鍵盤の表示を消す
        return;
    }

    displayQueue[static_cast<size_t> (scope.blockSize1 > 0 ? scope.startIndex1 : scope.startIndex2)] = { { metadata.data[0], metadata.data[1], metadata.data[2] } };
}

void PolyBriskAudioProcessor::showExternalNotesOnKeyboard()
{
    if (! onScreenKeyboard)
        return;

    showingExternalNotes = true;    // この中で起きる通知は「画面で弾いた」ではない

    // 外部 MIDI は、画面で押している鍵の状態を消さない: 消すと、その鍵を離したときに Note Off が出なくなる
    // (MidiKeyboardState は、押されていない鍵の Note Off を出さない)。外部 MIDI の Note Off と All Notes Off が
    // 表示から消すのは、外部 MIDI が表示させていて、画面では押していない鍵だけ
    const auto releaseExternalKey = [this] (int channel, int note)
    {
        const auto c = static_cast<size_t> (channel - 1), n = static_cast<size_t> (note);
        externallyLitKeys[c].reset (n);

        if (! screenHeldKeys[c].test (n))
            keyboardState.processNextMidiEvent (juce::MidiMessage::noteOff (channel, note));
    };

    const auto releaseExternalKeys = [this, &releaseExternalKey] (int channel)
    {
        for (int note = 0; note < 128; ++note)
            if (externallyLitKeys[static_cast<size_t> (channel - 1)].test (static_cast<size_t> (note)))
                releaseExternalKey (channel, note);
    };

    if (displayOverflow.exchange (false))
        for (int channel = 1; channel <= 16; ++channel)
            releaseExternalKeys (channel);      // 表示の更新を落とした: 外部 MIDI の分の表示を消して、やり直す

    const auto scope = displayFifo.read (displayFifo.getNumReady());

    const auto show = [this, &releaseExternalKey, &releaseExternalKeys] (int start, int size)
    {
        for (int i = 0; i < size; ++i)
        {
            const auto& m = displayQueue[static_cast<size_t> (start + i)];
            const juce::MidiMessage message (m.bytes[0], m.bytes[1], m.bytes[2]);

            if (message.isAllNotesOff())
            {
                releaseExternalKeys (message.getChannel());
                continue;
            }

            if (message.isNoteOn())
            {
                externallyLitKeys[static_cast<size_t> (message.getChannel() - 1)].set (static_cast<size_t> (message.getNoteNumber()));
                keyboardState.processNextMidiEvent (message);
            }
            else
            {
                releaseExternalKey (message.getChannel(), message.getNoteNumber());
            }
        }
    };

    show (scope.startIndex1, scope.blockSize1);
    show (scope.startIndex2, scope.blockSize2);
    showingExternalNotes = false;
}

void PolyBriskAudioProcessor::processBlockBypassed (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    bypassedSinceLastBlock = true;
    juce::AudioProcessor::processBlockBypassed (buffer, midiMessages);   // 出力を無音にする (前と同じ)
}

void PolyBriskAudioProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;

    if (std::exchange (bypassedSinceLastBlock, false))
    {
        // バイパスの間に届かなかった Note Off とペダルの分を片付ける。CC120 と同じ扱い (無音だったので、切っても音は飛ばない)
        engine.allSoundOff();
        engine.setSustainPedal (false);
        uiHeldNotes.fill (0);
    }

    const int numSamples = buffer.getNumSamples();
    const int numChannels = buffer.getNumChannels();

    if (numChannels < 2)
    {
        buffer.clear();
        return;
    }

    // 画面内鍵盤 (Standalone) で弾いたノート。ホストの MIDI バッファには足さず、下のループで位置の順に混ぜる。
    // 「一杯で落とした」の印は、取り出す前に読む: 印が立つより前に書かれたノートは、この取り出しに必ず含まれる
    const bool uiKeysWereDropped = onScreenKeyboard && uiKeyOverflow.exchange (false);
    const int numUiKeys = onScreenKeyboard ? takeUiKeys (numSamples) : 0;

    // 画面内のホイール (Standalone)。動かしたときだけ渡す (外部 MIDI の値を毎ブロック上書きしない)
    if (uiPitchBendDirty.exchange (false))
        engine.setPitchBend (uiPitchBend.load());

    if (uiModWheelDirty.exchange (false))
        engine.setModWheel (uiModWheel.load());

    if (arpResetRequested.exchange (false))
        engine.resetArp();

    // 音色全体が入れ替わった直後: 何も鳴っていなければ、スムージングを新しい音色の値から始め直す (前の音色の設定を、
    // 最初の発音に引きずらない。D-082)。鳴っていれば何もしない。パラメーターを読む前、このブロックのノートより前に行う
    if (soundReplaced.exchange (false) && engine.restartSmoothingIfIdle())
        macrosInitialised = false;

    readBaseValues (numSamples);
    computeEffectiveValues (engine.getGlobalOffsets());     // Mod Matrix の Global の足し分は、エンジンが直前に計算したもの
    engine.setParams (makeEngineParams());

    // ホストのトランスポート (JUCE に触れるのはここまで。DSP には POD で渡す)。
    // テンポや位置が得られないホストでは、内部クロック (120 BPM) にフォールバックする。
    polybrisk::TransportInfo transport;

    if (auto* playHead = getPlayHead())
    {
        if (const auto position = playHead->getPosition())
        {
            transport.playing = position->getIsPlaying();

            if (const auto hostBpm = position->getBpm())
                transport.bpm = *hostBpm;

            if (const auto ppq = position->getPpqPosition())
            {
                transport.ppq = *ppq;
                transport.positionValid = true;
            }
        }
    }

    engine.setTransport (transport);

    auto* left = buffer.getWritePointer (0);
    auto* right = buffer.getWritePointer (1);

    // MIDI イベントのサンプル位置でブロックを分割して処理する (SPEC §3)。
    // ホストの MIDI と画面内鍵盤のノートを、位置の順に混ぜる。同じ位置なら、ホストの MIDI が先
    // (以前、画面のノートを MIDI バッファへ追加していたときの並びと同じ)
    int position = 0;
    int uiKey = 0;
    auto hostEvent = midiMessages.cbegin();
    const auto hostEnd = midiMessages.cend();

    const auto renderUntil = [&] (int samplePosition)
    {
        const int eventPosition = juce::jlimit (position, numSamples, samplePosition);

        if (eventPosition > position)
        {
            engine.render (left + position, right + position, eventPosition - position, true);   // 終わりはイベントの位置
            position = eventPosition;
        }
    };

    while (hostEvent != hostEnd || uiKey < numUiKeys)
    {
        if (hostEvent != hostEnd && (uiKey >= numUiKeys || (*hostEvent).samplePosition <= uiKeysThisBlock[static_cast<size_t> (uiKey)].position))
        {
            const auto metadata = *hostEvent;
            ++hostEvent;
            renderUntil (metadata.samplePosition);

            // 3 バイトまでのチャンネルメッセージだけを見る。SysEx などの長いメッセージは使わないうえ、
            // juce::MidiMessage にするとヒープ確保が起きるので、作らずに捨てる
            if (metadata.numBytes <= 3)
            {
                handleMidiMessage (metadata.getMessage());

                if (onScreenKeyboard)
                    noteForKeyboardDisplay (metadata);
            }
        }
        else
        {
            const auto& key = uiKeysThisBlock[static_cast<size_t> (uiKey++)];
            renderUntil (key.position);

            auto& held = uiHeldNotes[static_cast<size_t> (key.midi.bytes[1] & 0x7f)];

            // エンジンは、Note On ごとに 1 声を鳴らし、Note Off 1 つにつき同じ高さのボイスを 1 つ離す (外部 MIDI の音と区別しない)。
            // 画面内鍵盤の Note Off は、対応する Note On をエンジンへ渡してあるときだけ渡す: Note On が古くて捨てられた、
            // All Notes Off で既に止まった、という場合に渡すと、外部 MIDI が鳴らしている同じ高さの音を止めてしまう
            if (isShortNoteOn (key.midi.bytes))
                held = static_cast<juce::uint8> (std::min (255, held + 1));
            else if (held > 0)
                --held;
            else
                continue;

            handleMidiMessage (juce::MidiMessage (key.midi.bytes[0], key.midi.bytes[1], key.midi.bytes[2]));
        }
    }

    if (position < numSamples)
        engine.render (left + position, right + position, numSamples - position);

    if (uiKeysWereDropped)
    {
        // 受け渡しが一杯でノートを落とした (Note Off かもしれない)。届いた分を処理し終えたところで、画面内鍵盤で
        // 鳴らしているノートをすべて止めて、鳴り続けを防ぐ (音声が長く止まっていたときにだけ起きる)
        for (int note = 0; note < 128; ++note)
            for (int count = std::exchange (uiHeldNotes[static_cast<size_t> (note)], juce::uint8 (0)); count > 0; --count)
                engine.noteOff (note);
    }

    for (int ch = 2; ch < numChannels; ++ch)
        buffer.clear (ch, 0, numSamples);

    gateStepForUi.store (engine.getGateStep(), std::memory_order_relaxed);

    // 出力メーター: このブロックのピークを、画面が次に読むまでの最大値として残す (確保・ロック・待ちなし。state/PeakHold.h)
    for (size_t ch = 0; ch < 2; ++ch)
        polybrisk::raisePeak (outputPeak[ch], buffer.getMagnitude (static_cast<int> (ch), 0, numSamples));
}

juce::AudioProcessorEditor* PolyBriskAudioProcessor::createEditor()
{
    return new PolyBriskAudioProcessorEditor (*this);
}

void PolyBriskAudioProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    // ホストは、状態の取得と復元を別々のスレッドから呼ぶことがある。プリセットの読込 (メッセージスレッド) とも重なり得る。
    // 音色全体の入れ替えと直列にして、別々の音色の値が混ざった状態を返さない。オーディオスレッドは、このロックを取らない
    const juce::ScopedLock sl (presets.getStateLock());
    polybrisk::state::toBinary (apvts, meta, destData);
}

void PolyBriskAudioProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    if (data == nullptr || sizeInBytes <= 0)
        return;

    // 解釈はロックの外で行う (ロックを持つのは、調べて適用するあいだだけ)
    const auto xml = juce::AudioProcessor::getXmlFromBinary (data, sizeInBytes);

    if (xml == nullptr)
        return;

    const auto tree = juce::ValueTree::fromXml (*xml);

    // ホストへのパラメーターの通知は、状態のロックを離してから渡す (ロックより先に作るので、あとで消える。R-1)
    polybrisk::HostNotifier::Deferral notifications (&hostNotifier);
    const juce::ScopedLock sl (presets.getStateLock());

    // 不正なデータは無視して現在の状態を維持する (先に全体を調べるので、一部だけ適用されることはない)
    if (polybrisk::state::fromTree (tree, apvts, meta))
    {
        // 復元による変更は Dirty にしない (Dirty の状態そのものは保存されている)。Arp の生成ノートは終了させる。
        // 復元の前にオーディオスレッドが受けた結果は、復元した音色には適用しない
        parametersTouched.store (false);
        arpResetRequested.store (true);
        startNewSoundGeneration();

        // プロジェクトと一緒に来た音色は、いまフォルダーにある同じプリセットのファイルと同じとは限らない:
        // 「このインスタンスが読み込んだ版」としては扱わない (そのファイルへの保存は、確認を取ってから。LEGACY-005)
        presets.forgetLoadedRevision();
        notifications.soundReplaced();
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PolyBriskAudioProcessor();
}
