#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include "state/LatestValue.h"
#include "state/MacroEngine.h"
#include "state/MetaState.h"
#include "state/PresetManager.h"
#include "synth/SynthEngine.h"

#include <array>
#include <bitset>
#include <vector>

class PolyBriskAudioProcessor final : public juce::AudioProcessor,
                                      private juce::AudioProcessorValueTreeState::Listener,
                                      private juce::MidiKeyboardState::Listener,
                                      private juce::Timer,
                                      private polybrisk::GlobalModSink
{
public:
    /** presetRoot を省略すると既定の場所 (Application Support/POLYBRISK) を使う。テストでは一時フォルダーを渡す。 */
    explicit PolyBriskAudioProcessor (const juce::File& presetRoot = {});
    ~PolyBriskAudioProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using juce::AudioProcessor::processBlock;
    void processBlockBypassed (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using juce::AudioProcessor::processBlockBypassed;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    // 製品版は "POLYBRISK"、開発用のビルドは "POLYBRISK Dev" (D-078)。プラグインとしてビルドしていないとき (テスト) は製品名
   #ifdef JucePlugin_Name
    const juce::String getName() const override { return JucePlugin_Name; }
   #else
    const juce::String getName() const override { return "POLYBRISK"; }
   #endif
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 20.0; }   // Reverb Decay 最大 15 s + Delay

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    juce::AudioProcessorValueTreeState& getValueTreeState() noexcept { return apvts; }

    /** マクロ名・割当・CC (ホストパラメーターにしない状態)。変更は自動的にオーディオスレッドへ渡る。 */
    polybrisk::MetaState& getMetaState() noexcept { return meta; }

    polybrisk::PresetManager& getPresetManager() noexcept { return presets; }

    /** ホスト (ラッパー) のリスナーは、中継 (HostNotifier) が預かる。音色全体を入れ替えるあいだのパラメーターの通知を、
        状態のロックを離してから渡すため (ロックを持ったままホストを呼ばない。R-1)。 */
    void addListener (juce::AudioProcessorListener* listener) override { hostNotifier.add (listener); }
    void removeListener (juce::AudioProcessorListener* listener) override { hostNotifier.remove (listener); }

    /** Standalone の画面内鍵盤・UI からのノート入力。メッセージスレッド専用。
        オーディオスレッドは、この状態に触れない (LEGACY-001): 画面で弾いたノートは、確保も待機もしない受け渡しで
        次のブロックへ渡り、外部の MIDI で届いたノートは、タイマーでここへ反映される (鍵盤の表示用)。
        画面内鍵盤のない形式 (AU / VST3) では、どちらも行わない。 */
    juce::MidiKeyboardState& getKeyboardState() noexcept { return keyboardState; }

    /** 画面内鍵盤があるか (Standalone)。生成時のラッパーの種類で決まる。 */
    bool hasOnScreenKeyboard() const noexcept { return onScreenKeyboard; }

    /** 画面内のホイール (Standalone) からのピッチベンド (-1..1) とモジュレーション (0..1)。
        次のブロックの先頭でエンジンへ渡す。外部の MIDI と同じ値を上書きする (後から来た方が有効)。 */
    void setUiPitchBend (float normalised) noexcept { uiPitchBend.store (normalised); uiPitchBendDirty.store (true); }
    void setUiModWheel (float normalised) noexcept { uiModWheel.store (normalised); uiModWheelDirty.store (true); }

    /** 外部の MIDI で届いたピッチベンド / モジュレーションを、画面のホイールの表示用に取り出す。
        前回の呼び出しのあとに届いていれば true を返し、値を書く。メッセージスレッド用。 */
    bool takeMidiPitchBend (float& normalised) noexcept
    {
        if (! midiPitchBendDirty.exchange (false)) return false;
        normalised = midiPitchBend.load();
        return true;
    }

    bool takeMidiModWheel (float& normalised) noexcept
    {
        if (! midiModWheelDirty.exchange (false)) return false;
        normalised = midiModWheel.load();
        return true;
    }

    /** MIDI Learn: 次に届いた割当可能な CC を、指定したマクロ (0..3) に割り当てる。 */
    void beginMidiLearn (int macroIndex) noexcept;
    void cancelMidiLearn() noexcept { learnTarget.store (nothing); }
    int getMidiLearnTarget() const noexcept { const auto t = learnTarget.load(); return t == nothing ? -1 : static_cast<int> (payloadOf (t)); }

    /** テスト用: 音色を入れ替えた直後の、無音時のスムージングの始め直し (D-082) を止める。
        止めると、0.1.0 と同じ動作になる (比較のための基準)。 */
    void setRestartOnSoundSwitchForTests (bool shouldRestart) noexcept { restartOnSoundSwitch.store (shouldRestart); }

    /** オーディオスレッドで受けた CC の結果 (マクロ値・MIDI Learn) をパラメーターと MetaState に反映する。
        タイマーから定期的に呼ばれる。メッセージスレッド専用。 */
    void syncFromAudioThread();

    /** 出力メーター用: 前回の呼び出しからあとの出力のピーク (絶対値の最大、0..1)。読むと 0 に戻る。メッセージスレッド用。 */
    float takeOutputPeak (int channel) noexcept { return outputPeak[static_cast<size_t> (channel & 1)].exchange (0.0f, std::memory_order_relaxed); }

    /** Trance Gate がいま再生しているステップ (UI のインジケーター用。動作していなければ -1)。 */
    int getGateStep() const noexcept { return gateStepForUi.load (std::memory_order_relaxed); }

    /** マクロと Mod Matrix (Global の行き先) を適用した後の実効値 (実値)。UI の表示用。任意のスレッドから読める。 */
    float getEffectiveValue (int parameterIndex) const noexcept;

    /** Mod Matrix の画面の表示用 (任意のスレッド)。オーディオスレッドが書いた値を読むだけ (D-096)。
        getModSource: ソースの今の値 (自然な範囲)。getModSum: 行き先への今の合計 (Σ Amount × ソース)。
        getMacroEffective: マクロの実効値 (0..1。基準値 + Matrix)。 */
    float getModSource (polybrisk::mod::Source source) const noexcept { return engine.getModSourceForUi (source); }
    float getModSum (polybrisk::mod::Dest dest) const noexcept { return engine.getModSumForUi (dest); }
    std::uint32_t getModUiTicks() const noexcept { return engine.getUiTicks(); }
    bool getModNoteSounds() const noexcept { return engine.getUiNoteSounds(); }
    float getMacroEffective (int macroIndex) const noexcept { return macroEffectiveForUi[static_cast<size_t> (macroIndex & 3)].load (std::memory_order_relaxed); }

private:
    void timerCallback() override { syncFromAudioThread(); }
    void parameterChanged (const juce::String&, float) override { parametersTouched.store (true, std::memory_order_relaxed); }

    // 画面内鍵盤 (メッセージスレッド) → オーディオスレッド
    void handleNoteOn (juce::MidiKeyboardState*, int midiChannel, int midiNoteNumber, float velocity) override;
    void handleNoteOff (juce::MidiKeyboardState*, int midiChannel, int midiNoteNumber, float velocity) override;
    void queueUiKey (const juce::MidiMessage& message) noexcept;
    int takeUiKeys (int numSamples) noexcept;                       // オーディオスレッド: このブロックで処理する分を並べる
    void noteForKeyboardDisplay (const juce::MidiMessageMetadata& metadata) noexcept;   // オーディオスレッド
    void showExternalNotesOnKeyboard();                             // メッセージスレッド
    void startNewSoundGeneration();                                // 音色全体を入れ替えたとき

    void pushMacroSnapshot();
    void handleMidiMessage (const juce::MidiMessage& message) noexcept;
    void readBaseValues (int numSamples) noexcept;
    void computeEffectiveValues (const polybrisk::mod::GlobalOffsets& offsets) noexcept;
    void applyGlobalModulation (const polybrisk::mod::GlobalOffsets& offsets, polybrisk::EngineParams& params) noexcept override;
    polybrisk::EngineParams makeEngineParams() const noexcept;

    polybrisk::HostNotifier hostNotifier;       // ほかのメンバーより先に作り、あとに壊す
    juce::AudioProcessorValueTreeState apvts;
    polybrisk::MetaState meta;
    polybrisk::PresetManager presets;
    juce::MidiKeyboardState keyboardState;                      // メッセージスレッド専用 (LEGACY-001)
    const bool onScreenKeyboard;

    // --- 画面内鍵盤の受け渡し (どちらも 1 書き手・1 読み手、固定長、確保なし・待機なし) ---
    struct ShortMidi { juce::uint8 bytes[3]; };
    struct UiKey { juce::uint32 timeMs; ShortMidi midi; };
    struct TimedKey { int position; ShortMidi midi; };
    static constexpr int uiKeyCapacity = 512, displayCapacity = 1024;    // 入るのは、それぞれ 511 件と 1023 件 (AbstractFifo は 1 つ空ける)

    juce::AbstractFifo uiKeyFifo { uiKeyCapacity };             // メッセージスレッド → オーディオスレッド
    std::array<UiKey, uiKeyCapacity> uiKeyQueue {};
    std::atomic<bool> uiKeyOverflow { false };                  // 受け渡しが一杯でノートを落とした (音声が止まっていた)
    std::array<TimedKey, uiKeyCapacity> uiKeysThisBlock {};     // オーディオスレッド専用
    // オーディオスレッド専用: 画面内鍵盤の Note On をエンジンへ渡して、まだ Note Off を渡していない数 (ノートごと)。
    // 鍵は 1 つにつき押下と解放が 1 対 1 なので、ふつうは 0 か 1 (複数のチャンネルで同じ音を押したときだけ 2 以上)
    std::array<juce::uint8, 128> uiHeldNotes {};
    // ホストのバイパスの間は processBlock が呼ばれず、その間の Note Off やペダルを離す操作はエンジンに届かない。
    // バイパスから戻った最初のブロックで、鳴っていた音と押鍵・ペダル・Latch の保持を捨てる (鳴り続ける音を残さない)。
    // 音声スレッドだけが読み書きする
    bool bypassedSinceLastBlock = false;

    juce::AbstractFifo displayFifo { displayCapacity };         // オーディオスレッド → メッセージスレッド (鍵盤の表示)
    std::array<ShortMidi, displayCapacity> displayQueue {};
    std::atomic<bool> displayOverflow { false };
    bool showingExternalNotes = false;                          // メッセージスレッド専用: 表示への反映中 (弾いたノートとして扱わない)
    std::array<std::bitset<128>, 16> externallyLitKeys;         // メッセージスレッド専用: 外部 MIDI が表示させている鍵 (チャンネルごと)
    std::array<std::bitset<128>, 16> screenHeldKeys;            // メッセージスレッド専用: 画面で押している鍵

    std::atomic<bool> parametersTouched { false };  // 任意のスレッドから立つ。Dirty 表示への反映はタイマーで行う
    std::atomic<float> uiPitchBend { 0.0f }, uiModWheel { 0.0f };             // 画面内のホイール (D-067)
    std::atomic<bool> uiPitchBendDirty { false }, uiModWheelDirty { false };
    std::atomic<float> midiPitchBend { 0.0f }, midiModWheel { 0.0f };         // 外部 MIDI の値 (表示用)
    std::atomic<bool> midiPitchBendDirty { false }, midiModWheelDirty { false };
    std::atomic<bool> arpResetRequested { false };  // プリセット切替・状態復元の後、オーディオスレッドで処理する

    // 同上 (D-082): 音色全体を入れ替え終えた。次のブロックの先頭で、無音なら、スムージングを新しい音色の値から始め直す。
    // 鳴っていれば、この要求は捨てる (これまでどおりスムージングで移る)
    std::atomic<bool> soundReplaced { false };
    std::atomic<bool> restartOnSoundSwitch { true };    // テスト用: false なら、上の要求を出さない (0.1.0 と同じ動作)

    // --- パラメーター: レジストリ順の atomic と、その添字 (構築時に一度だけ解決) ---
    static constexpr int maxParameters = 256;
    std::vector<std::atomic<float>*> rawValues;
    std::array<float, maxParameters> base {};                       // オーディオスレッド: このブロックの基準値 (ホストのパラメーター)
    std::array<float, maxParameters> effective {};                  // オーディオスレッド: マクロと Mod Matrix を適用した後の実値
    std::array<std::atomic<float>, maxParameters> effectiveForUi {}; // UI 表示用のコピー

    struct OscIndex
    {
        int enabled, wave, octave, semitone, fine, level, unisonVoices, detune, spread, phaseMode, pulseWidth, unisonMix;
    };

    struct Index
    {
        OscIndex oscA, oscB;
        int ampAttack, ampDecay, ampSustain, ampRelease, ampVelocity;
        int transientEnabled, transientMode, transientAmount, transientDuration, transientNoiseColor, transientPitchSnap;
        int filterCharacter, filterMode, filterCutoff, filterResonance, filterDrive, filterEnvAmount, filterKeyTrack, filterVelocity;
        int filterEnvAttack, filterEnvDecay, filterEnvSustain, filterEnvRelease;
        int bendUp, bendDown, bendMode, vibratoDepth, vibratoRate, vibratoDelay, aftertouchVibrato, aftertouchCutoff;
        int voiceMode, voiceGlide, subLevel, subOctave, subWave, noiseLevel, noiseColor;
        int lfoWave, lfoSync, lfoRate, lfoDivision, lfoFade, lfoRetrigger, lfoCutoff, lfoPulseWidth, lfoPitch, lfoAmp;
        int phaserEnabled, phaserType, phaserRate, phaserDepth, phaserFeedback, phaserMix;
        std::array<int, polybrisk::macro::numMacros> macros;
        int fxBypass;
        int driveEnabled, driveType, driveDrive, driveTone, driveMix, driveOutput, driveAutoGain;
        int chorusEnabled, chorusType, chorusRate, chorusDepth, chorusWidth, chorusMix;
        int eqEnabled, eqLowGain, eqMidFreq, eqMidGain, eqHighGain;
        int imagerEnabled, imagerWidth, imagerMonoBass;
        int delayEnabled, delayMode, delaySync, delayDivision, delayTime, delayFeedback, delayTone, delayMix, delayDucking;
        int reverbEnabled, reverbType, reverbSize, reverbDecay, reverbPreDelay, reverbTone, reverbMix;
        int gateEnabled, gateSteps, gateRate, gateDepth, gateSmooth, gateSwing, gateRestart, gateStereo, gateWidth;
        int arpEnabled, arpMode, arpRate, arpOctaves, arpGate, arpSwing, arpVelocity, arpLatch, arpRestart;
        int outputGain, presetLevel;
        int lfo2Wave, lfo2Sync, lfo2Rate, lfo2Division, lfo2Scope, lfo2Trigger;
        struct Env { int attack, decay, sustain, release; };
        std::array<Env, 2> modEnv;
        std::array<int, polybrisk::mod::numParamDests> modParamDest;    // Mod Matrix の Global の行き先 → パラメーターの添字
    };

    Index index {};

    // --- 音色の世代 (D-101) ---
    // 音色全体を入れ替えるたびに 1 つ進む (状態のロックの中)。オーディオスレッドは、設定と一緒に受け取った世代で 1 ブロックを
    // 処理し、その結果 (CC のマクロの値、MIDI Learn) に世代を付けて返す。今の世代でない結果は、どの音色にも書き込まない
    std::atomic<juce::uint32> soundGeneration { 1 };
    static constexpr juce::uint64 nothing = 0;      // 世代は 1 から始まるので、付けた値が 0 になることはない
    static constexpr juce::uint64 tagged (juce::uint32 generation, juce::uint32 payload) noexcept { return (static_cast<juce::uint64> (generation) << 32) | payload; }
    static constexpr juce::uint32 generationOf (juce::uint64 value) noexcept { return static_cast<juce::uint32> (value >> 32); }
    static constexpr juce::uint32 payloadOf (juce::uint64 value) noexcept { return static_cast<juce::uint32> (value & 0xffffffffu); }

    // --- マクロ: メッセージスレッド → オーディオスレッドの受け渡し (オーディオ側は待たず、必ず最新を受け取る) ---
    struct SoundSettings
    {
        juce::uint32 generation = 0;
        polybrisk::macro::Snapshot macros;
        polybrisk::GatePattern gatePattern;
        polybrisk::mod::RouteTable routes;
    };

    juce::CriticalSection publishLock;              // 設定を組み立ててから渡すまでを直列にする (オーディオスレッドは取らない)
    polybrisk::LatestValue<SoundSettings> settingsForAudio;
    SoundSettings active;                           // オーディオスレッド専用

    struct MacroRuntime
    {
        float smoothed = 0.5f;
        bool ccActive = false;      // CC の値がパラメーターより新しい
        float ccValue = 0.5f;       // 0..1
        float rawAtCc = 50.0f;      // CC を受けた時点のパラメーター値 (%)
    };

    std::array<MacroRuntime, polybrisk::macro::numMacros> macroRuntime;   // オーディオスレッド専用
    bool macrosInitialised = false;
    std::array<float, polybrisk::macro::numMacros> macroBase { 0.5f, 0.5f, 0.5f, 0.5f };   // オーディオスレッド: 基準値 (0..1、スムージング済み)
    std::array<std::atomic<float>, polybrisk::macro::numMacros> macroEffectiveForUi;

    // --- オーディオスレッド → メッセージスレッド ---
    // どれも世代つき (tagged。nothing = なし)
    std::array<std::atomic<juce::uint64>, polybrisk::macro::numMacros> pendingMacroValue {};  // % (float のビット)
    std::atomic<juce::uint64> learnTarget { nothing };      // マクロの番号。世代は、Learn を始めたときのもの
    std::atomic<juce::uint64> learnResult { nothing };      // (macro << 8) | cc

    std::atomic<int> gateStepForUi { -1 };
    std::array<std::atomic<float>, 2> outputPeak {};    // 出力メーター用 (D-071)。画面が読むまでの最大値を持つ
    double currentSampleRate = 44100.0;
    polybrisk::SynthEngine engine;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PolyBriskAudioProcessor)
};
