#pragma once

#include "fx/FxChain.h"
#include "rhythm/Arpeggiator.h"
#include "rhythm/RhythmClock.h"
#include "rhythm/TranceGate.h"
#include "synth/Halfband.h"
#include "synth/Voice.h"

#include <array>
#include <atomic>
#include <cstdint>

namespace polybrisk
{

inline constexpr int maxPolyphony = 16;

struct OscParams
{
    bool enabled = true;
    Waveform waveform = Waveform::saw;
    int octave = 0;             // -2..+2
    int semitone = 0;           // -12..+12
    float fineCents = 0.0f;     // -100..+100
    float level = 1.0f;         // 0..1
    int unisonVoices = 1;       // 1..9
    float detune = 0.35f;       // 0..1
    float spread = 0.5f;        // 0..1
    float unisonMix = 0.5f;     // 0..1 (0.5 で全声が同じ音量。D-045)
    bool retrigger = true;      // Phase Mode: true = Retrigger, false = Free
    float pulseWidth = 0.5f;    // 0.05..0.95
};

struct FilterParams
{
    FilterCharacter character = FilterCharacter::clean;
    FilterMode mode = FilterMode::lp24;
    float cutoffHz = 20000.0f;  // 20..20000
    float resonance = 0.0f;     // 0..1
    float drive = 0.0f;         // 0..1
    float envAmount = 0.0f;     // -1..+1 (±1 で ±envRangeOctaves)
    float keyTrack = 0.0f;      // 0..1
    float velocity = 0.0f;      // 0..1 (Velocity → Cutoff)
};

struct PerformanceParams
{
    float bendUp = 2.0f;             // semitones (0..48)。ベンド最大で上がる量
    float bendDown = 2.0f;           // semitones (0..48)。ベンド最小で下がる量
    float vibratoDepthCents = 35.0f; // CC1 = 127 のときの深さ (0..200)
    float vibratoRateHz = 5.5f;      // 0.1..12
    float vibratoDelay = 0.0f;       // 秒 (0..2)
    float aftertouchVibratoCents = 0.0f; // アフタータッチ最大のときに加わるビブラートの深さ (0..200)
    float aftertouchCutoff = 0.0f;       // -1..+1 (±1 で ±modRangeOctaves)
};

/** 発音モード。順序は voice.mode の選択肢と一致させる。 */
enum class VoiceMode { poly, mono, legato };

struct SubParams
{
    float level = 0.0f;         // 0..1
    int octave = -1;            // -1 / -2
    SubWave wave = SubWave::sine;
};

struct NoiseParams
{
    float level = 0.0f;         // 0..1
    float color = 0.5f;         // 0 = Dark, 0.5 = ほぼホワイト, 1 = Bright
};

struct LfoParams
{
    LfoWave wave = LfoWave::sine;
    bool sync = false;
    float rateHz = 2.0f;        // 0.05..20 (sync = false のとき)
    double divisionBeats = 4.0; // 1 周期の長さ (拍)。sync = true のとき
    float fadeSeconds = 0.0f;   // 0..5
    bool retrigger = false;     // Key Sync
    float toCutoff = 0.0f;      // -1..+1 (±1 で ±modRangeOctaves)
    float toPulseWidth = 0.0f;  // 0..1 (1 でデューティー比 ±0.45)
    float toPitchCents = 0.0f;  // 0..1200
    float toAmp = 0.0f;         // 0..1
};

/** LFO 2 (D-096)。Mod Matrix のソース専用で、固定の行き先を持たない。 */
struct Lfo2Params
{
    LfoWave wave = LfoWave::sine;
    bool sync = false;
    float rateHz = 2.0f;        // 0.05..20 (sync = false のとき)
    double divisionBeats = 4.0; // 1 周期の長さ (拍)。sync = true のとき
    bool voiceScope = true;     // Scope: true = Voice (ボイスごと)、false = Global (プラグインに 1 つ)
    bool retrigger = false;     // Trigger: false = Free、true = Retrigger
};

/** Mod Matrix (D-096、SPEC §7.8)。ルートがなければ (count = 0)、エンジンの処理は、この仕組みがないときと同じ。 */
struct ModParams
{
    mod::RouteTable routes;
    Lfo2Params lfo2;
    std::array<AdsrParams, 2> env {};
    std::array<float, mod::numMacroDests> macroValues { 0.5f, 0.5f, 0.5f, 0.5f };   // マクロの基準値 (0..1。スムージング済み)
};

/** ブロック単位で DSP に渡すパラメーターのスナップショット (POD)。
    DSP 層は APVTS / JSON / UI を知らず、この構造体だけを入力とする。 */
struct EngineParams
{
    OscParams oscA;
    OscParams oscB { .enabled = false, .level = 0.7f };
    AdsrParams amp;
    float velocityToAmp = 1.0f; // 0..1 (Velocity → Amp Level)
    FilterParams filter;
    AdsrParams filterEnv { 0.002f, 0.3f, 0.3f, 0.2f };
    TransientParams transient;
    PerformanceParams performance;
    VoiceMode voiceMode = VoiceMode::poly;
    float glideSeconds = 0.0f;  // 0..2
    SubParams sub;
    NoiseParams noise;
    LfoParams lfo;
    ModParams mod;
    FxParams fx;
    GateParams gate;
    ArpParams arp;
    float outputGain = 1.0f;    // linear
};

/** Mod Matrix の Global の行き先 (FX・共通のパラメーター・マクロ) を、エンジンの外のパラメーターへ反映する口 (D-096)。
    エンジンは、決まった格子 (コントロール周期) で足し分を計算し、変わったときだけこれを呼ぶ。実装は、基準値に
    足し分とマクロの割当を適用した EngineParams を params へ書く (ホストのパラメーターには書き戻さない)。
    オーディオスレッドから呼ばれる: 確保・ロック・I/O をしない。 */
class GlobalModSink
{
public:
    virtual ~GlobalModSink() = default;
    virtual void applyGlobalModulation (const mod::GlobalOffsets& offsets, EngineParams& params) noexcept = 0;
};

/** 16 ボイスのポリフォニック・エンジン (SPEC §3)。
    すべてのメソッドはリアルタイム安全 (確保・ロック・I/O なし)。 */
class SynthEngine final : private ArpSink
{
public:
    void prepare (double sampleRate) noexcept;
    void reset() noexcept;

    void setParams (const EngineParams& p) noexcept;

    /** Mod Matrix の Global の行き先の反映先 (nullptr なら、Global の行き先は効かない)。prepare の前後どちらでもよい。 */
    void setGlobalModSink (GlobalModSink* sink) noexcept { globalModSink = sink; }

    /** いまの Global の行き先への足し分 (直前のコントロール周期で計算した値)。
        ブロックの先頭でパラメーターを作る側が、同じ足し分を適用するために読む (オーディオスレッド)。 */
    const mod::GlobalOffsets& getGlobalOffsets() const noexcept { return globalOffsets; }

    /** 画面の表示用 (任意のスレッド): オーディオスレッドが直前のコントロール周期で書いた値。画面のために計算し直さない。
        - getModSourceForUi: ソースの値 (自然な範囲)。ボイスごとのソースは、いちばん新しく鳴らした、鳴っているボイスの値。
        - getModSumForUi: 行き先の合計 (Σ Amount × ソース。-1..+1 が Amount 100 % × ソース 1)。Voice の行き先は同じボイスの値。
        効くルートがなければ、どちらも 0。 */
    float getModSourceForUi (mod::Source s) const noexcept { return modSourceForUi[static_cast<std::size_t> (s)].load (std::memory_order_relaxed); }
    float getModSumForUi (mod::Dest d) const noexcept { return modSumForUi[static_cast<std::size_t> (d)].load (std::memory_order_relaxed); }
    /** 画面の表示用: 処理の回数 (オーディオが動いているか) と、鳴っている音があるか。 */
    std::uint32_t getUiTicks() const noexcept { return uiTicks.load (std::memory_order_relaxed); }
    bool getUiNoteSounds() const noexcept { return uiNoteSounds.load (std::memory_order_relaxed); }

    void noteOn (int midiNote, float velocity) noexcept;
    void noteOff (int midiNote) noexcept;
    void setSustainPedal (bool down) noexcept;
    void allNotesOff() noexcept;   // CC123: 全ボイスを Release へ
    void allSoundOff() noexcept;   // CC120: 短いフェードで即時消音

    /** ホストのトランスポート (テンポ・再生状態・位置)。ホストのブロックごとに、レンダリングの前に呼ぶ。
        呼ばなければ内部クロック (120 BPM) で動く。 */
    void setTransport (const TransportInfo& info) noexcept;

    /** テンポだけを指定する簡易版 (停止中・位置不明として扱う)。 */
    void setTempo (double beatsPerMinute) noexcept { setTransport ({ beatsPerMinute, false, false, 0.0 }); }

    /** Arpeggiator の生成ノートを終了し、押鍵・Latch の保持を捨てる (プリセット切替時)。 */
    void resetArp() noexcept { arp.reset (*this); heldKeys = 0; }

    /** Trance Gate がいま再生しているステップ (UI 用。動作していなければ -1)。 */
    int getGateStep() const noexcept { return gate.getCurrentStep(); }
    const Arpeggiator& getArpeggiator() const noexcept { return arp; }

    /** 音色全体が入れ替わった直後 (プリセットの切り替え、状態の復元) に、パラメーターを渡す前に呼ぶ (D-082)。
        ボイスが 1 つも鳴っておらず、FX の尾も消えている場合だけ、スムージングを「prepare の直後」と同じ状態に戻し、
        true を返す: 次の発音が、前の音色の値からではなく、新しい音色の値から始まる。
          - コントロール値のスムージング (ピッチ、Detune、Pulse Width、レベル、カットオフ、出力ゲインなど)
          - FX の ON/OFF のクロスフェードと、Delay / Reverb の Mix
          - Trance Gate のゲインと ON/OFF のフェード
        鳴っている (発音中、リリース中、FX の尾) ときは何もせず false を返す: これまでどおり、スムージングで移る。
        LFO・ビブラートの位相、クロック、Gate の起点、Arpeggiator、押鍵とペダルの状態には触れない。確保・ロックなし。 */
    bool restartSmoothingIfIdle() noexcept;

    /** FX の尾 (Delay / Reverb) まで含めて完全に無音か。 */
    bool isOutputSilent() const noexcept { return getActiveVoiceCount() == 0 && fx.isIdle(); }

    /** ピッチベンド。-1 (最小) .. 0 (中心) .. +1 (最大)。 */
    void setPitchBend (float normalised) noexcept { pitchBend = normalised < -1.0f ? -1.0f : (normalised > 1.0f ? 1.0f : normalised); }

    /** モジュレーションホイール (CC1)。0..1。 */
    void setModWheel (float normalised) noexcept { modWheel = normalised < 0.0f ? 0.0f : (normalised > 1.0f ? 1.0f : normalised); }

    /** アフタータッチ (チャンネルプレッシャー)。0..1。 */
    void setAftertouch (float normalised) noexcept { aftertouch = normalised < 0.0f ? 0.0f : (normalised > 1.0f ? 1.0f : normalised); }

    /** 14 bit の MIDI ピッチベンド値 (0..16383、中心 8192) を -1..+1 に変換する。両端で厳密に ±1。 */
    static float pitchWheelToNormalised (int value14Bit) noexcept
    {
        const int v = value14Bit < 0 ? 0 : (value14Bit > 16383 ? 16383 : value14Bit);
        return v >= 8192 ? static_cast<float> (v - 8192) / 8191.0f : static_cast<float> (v - 8192) / 8192.0f;
    }

    /** numSamples 分を left/right に上書きレンダリングする。

        endsAtEvent: この区間の終わりが、MIDI イベントの位置か (プロセッサーが、イベントの位置で区間を分けたとき)。
        ホストのブロックの終わりで区間が終わるだけなら false。声の終わりの判定を、ホストのブロックの境界でなく、
        コントロール周期の格子の点とイベントの位置で行うために使う (Voice::render。M11.1-4g)。 */
    void render (float* left, float* right, int numSamples, bool endsAtEvent = false) noexcept;

    int getActiveVoiceCount() const noexcept;
    bool isSilent() const noexcept { return getActiveVoiceCount() == 0; }
    const Voice& getVoice (int index) const noexcept { return voices[static_cast<std::size_t> (index)]; }

    static double midiNoteToHz (double midiNote) noexcept;

    /** 出力の安全用ソフトリミッター。|x| <= limiterThreshold では完全に線形、出力は ±1 を超えない。 */
    static float softLimit (float x) noexcept;
    static constexpr float limiterThreshold = 0.8f;

    /** Filter Env Amount ±100% のときのカットオフ移動量 (オクターブ)。docs/DECISIONS.md D-025 */
    static constexpr double envRangeOctaves = 8.0;

    /** LFO → Cutoff / Aftertouch → Cutoff が ±100% のときの移動量 (オクターブ)。 */
    static constexpr double modRangeOctaves = 4.0;

    /** Velocity → Cutoff 100% のとき、ベロシティ 0 で下がる量 (オクターブ)。 */
    static constexpr double velocityRangeOctaves = 5.0;

    /** ボイス処理の内部オーバーサンプリング倍率 (1 または 2)。prepare() で決まる。 */
    int getOversamplingFactor() const noexcept { return oversampling; }

    /** この値未満のサンプルレートでは、ボイス処理を 2 倍のレートで行う (docs/DECISIONS.md D-019)。 */
    static constexpr double oversamplingRateLimit = 70000.0;

private:
    void arpNoteOn (int midiNote, float velocity, std::uint32_t noteId) noexcept override;
    void arpNoteOff (std::uint32_t noteId) noexcept override;
    void startVoice (int midiNote, float velocity, std::uint32_t noteId) noexcept;

    void updateControl (int offsetInChunk = 0) noexcept;
    void initialiseControlForNote() noexcept;
    Voice* findHeldDirectVoice() noexcept;
    void pushHeldNote (int midiNote, float velocity) noexcept;
    void removeHeldNote (int midiNote) noexcept;
    void renderVoices (float* left, float* right, int numSamples, bool endsAtEvent) noexcept; // 内部レート
    void settleVoices() noexcept;
    Voice& chooseVoice() noexcept;

    struct OscSmoothingState
    {
        double pitchOffset = 0.0;
        double pulseWidth = 0.5;
        float detune = 0.0f;
        float spread = 0.0f;
        float unisonMix = 0.5f;
        float level = 0.0f;
    };

    void smoothOsc (OscControl& control, const OscParams& target, OscSmoothingState& state) noexcept;
    void smoothFilterControl() noexcept;
    void updateModControl (int offsetInChunk) noexcept;
    void updateGlobalMod() noexcept;
    Voice* newestSoundingVoice() noexcept;

    double sampleRate = 44100.0;         // ホスト側のレート
    double internalSampleRate = 44100.0; // ボイス処理のレート (sampleRate × oversampling)
    int oversampling = 1;
    HalfbandDecimator decimatorL;
    HalfbandDecimator decimatorR;
    FxChain fx;
    RhythmClock clock;
    TranceGate gate;
    Arpeggiator arp;
    double gateOrigin = 0.0;             // Gate の Note On 起点 (拍)
    int heldKeys = 0;                    // 物理的に押されている鍵の数
    int silentSamples = 0;               // 全ボイス停止後に経過した出力サンプル数
    EngineParams params;
    VoiceControl control;

    std::array<Voice, maxPolyphony> voices;
    std::uint64_t noteCounter = 0;
    bool pedalDown = false;

    OscSmoothingState smoothA;
    OscSmoothingState smoothB;

    struct FilterSmoothingState
    {
        double cutoffOctaves = 14.287712379549449;
        double envOctaves = 0.0;
        double keyTrack = 0.0;
        double velocityOctaves = 0.0;
        float resonance = 0.0f;
        float drive = 0.0f;
    };

    FilterSmoothingState smoothFilter;
    float smoothedVelocityToAmp = 1.0f;

    float pitchBend = 0.0f;              // -1..+1 (MIDI からの目標値)
    float modWheel = 0.0f;               // 0..1
    double smoothedBendSemitones = 0.0;
    double smoothedModWheel = 0.0;
    double vibratoPhase = 0.0;           // 全ボイス共通の LFO 位相 (0..1)
    float smoothedOutputGain = 1.0f;

    float aftertouch = 0.0f;             // 0..1 (MIDI からの目標値)
    double smoothedAftertouch = 0.0;

    // Mono / Legato: 押さえている鍵の履歴 (新しいものが後ろ)。Poly では使わない
    struct HeldNote { int note; float velocity; };
    std::array<HeldNote, 32> heldNotes {};
    int numHeldNotes = 0;
    int lastNote = -1;                   // グライドの起点 (直前に発音したノート)

    // Sub / Noise のレベル (内部レートでスムージング)
    float smoothedSubLevel = 0.0f;
    float smoothedNoiseLevel = 0.0f;

    // LFO
    double lfoPhase = 0.0;               // 全ボイス共通の位相 (周期の数)
    double chunkStartBeats = 0.0;        // いま処理している区間の先頭の音楽位置 (拍)
    double beatsPerInternalSample = 0.0;
    struct LfoSmoothingState { double cutoff = 0.0, pulseWidth = 0.0, pitch = 0.0; float amp = 0.0f; };
    LfoSmoothingState smoothLfo;

    // Mod Matrix (D-096)
    struct RouteRuntime
    {
        mod::Source source = mod::Source::none;
        mod::Dest dest = mod::Dest::none;
        bool bipolar = false;
        float amount = 0.0f;    // スムージング済み。ソース・行き先を切り替えるときは、0 へ絞ってから切り替える
    };

    std::array<RouteRuntime, mod::maxRoutes> routeRuntime {};
    double lfo2Phase = 0.0;              // 全ボイス共通の位相 (周期の数)
    bool modGlobalActive = false;        // Global の行き先への効くルートがある
    bool modUiDirty = false;             // 画面の表示用の値に 0 でないものを書いた
    mod::GlobalOffsets globalOffsets;    // 直前のコントロール周期で計算した足し分
    std::array<float, mod::numSources> heldVoiceSources {};   // Voice のソース → Global の行き先: 最新のボイスの値 (平滑化、無音で保持)
    GlobalModSink* globalModSink = nullptr;
    std::array<std::atomic<float>, mod::numSources> modSourceForUi {};
    std::atomic<std::uint32_t> uiTicks { 0 };
    std::atomic<bool> uiNoteSounds { false };
    std::array<std::atomic<float>, mod::numDests> modSumForUi {};

    bool controlInitialised = false;
    bool restartedWhileRunning = false;  // restartSmoothingIfIdle() で始め直した (prepare / reset の直後ではない)
    int samplesUntilControl = 0;
    double controlCoeff = 1.0;   // コントロールレートの一次スムージング係数
    double analogLagCoeff = 1.0; // Analog フィルターのカットオフ追従係数 (コントロール周期ごと)
    float levelCoeff = 1.0f;     // OSC レベルの一次スムージング係数 (内部レート)
    float gainCoeff = 1.0f;      // 出力ゲインの一次スムージング係数 (ホスト側レート)
};

} // namespace polybrisk
