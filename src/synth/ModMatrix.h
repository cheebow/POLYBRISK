#pragma once

#include <array>
#include <cstdint>
#include <cstring>

/** Mod Matrix (D-096、SPEC §7.8): ソース 1 つを行き先 1 つへ、Amount と Polarity で結ぶルートの表。
    JUCE に依存しない POD と純粋関数だけで構成し、オーディオスレッドから安全に使える。
    ルートの編集と保存は MetaState (メッセージスレッド)、評価は Voice / SynthEngine (オーディオスレッド)。

    - ファイルには、下の表の文字列の ID で保存する (enum の番号は保存しない。並べ替えてよいが、ID は変えない)。
    - 既存の固定の変調 (Filter Env → Cutoff、LFO の 4 つの深さ、Velocity、ビブラートなど) には触れない。Matrix は、
      固定の変調と同じ行き先に加算で効く。 */
namespace polybrisk::mod
{

inline constexpr int maxRoutes = 16;

enum class Source : std::uint8_t
{
    none,
    lfo1,       // 既存の LFO (lfo.*)。Fade・Key Sync もそのまま
    lfo2,       // lfo2.*
    modEnv1,    // modEnv1.* (ボイスごとの ADSR)
    modEnv2,
    ampEnv,
    filterEnv,
    velocity,
    keyTrack,   // ノート 60 を中心に -1..+1 (ノート 0 / 120)
    modWheel,   // CC 1
    aftertouch,
    macro1,     // マクロの実効値 (基準値 + Matrix)
    macro2,
    macro3,
    macro4
};

inline constexpr int numSources = 15;   // none を含む

enum class Dest : std::uint8_t
{
    none,

    // --- Voice: ボイスごとに計算する ---
    pitch,              // OSC A・B と Sub の共通の音程
    oscAPitch,
    oscBPitch,
    oscAPulseWidth,
    oscBPulseWidth,
    oscALevel,
    oscBLevel,
    subLevel,
    noiseLevel,
    cutoff,
    resonance,
    filterDrive,
    amp,
    pan,

    // --- Global (パラメーター): 全ボイス・FX に共通の値。正規化した値に足す ---
    oscADetune,
    oscBDetune,
    driveAmount,
    driveTone,
    driveMix,
    driveOutput,
    phaserRate,
    phaserDepth,
    phaserFeedback,
    phaserMix,
    chorusRate,
    chorusDepth,
    chorusWidth,
    chorusMix,
    eqLowGain,
    eqMidFreq,
    eqMidGain,
    eqHighGain,
    imagerWidth,
    delayFeedback,
    delayTone,
    delayMix,
    delayDucking,
    reverbTone,
    reverbMix,

    // --- Global (マクロ): マクロの実効値 = 基準値 + ここ ---
    macro1,
    macro2,
    macro3,
    macro4
};

inline constexpr int numDests = 44;         // none を含む
inline constexpr int firstVoiceDest = 1;
inline constexpr int numVoiceDests = 14;
inline constexpr int firstParamDest = firstVoiceDest + numVoiceDests;   // 15
inline constexpr int numParamDests = 25;
inline constexpr int firstMacroDest = firstParamDest + numParamDests;   // 40
inline constexpr int numMacroDests = 4;

/** Amount 100 % × ソース 1 のときの移動量 (音楽的な単位で決めた行き先)。ほかの行き先は、ノブの全範囲 (正規化の幅 1)。 */
inline constexpr double pitchDepthSemitones = 24.0;
inline constexpr double cutoffDepthOctaves = 10.0;      // 20 Hz 〜 20 kHz のほぼ全域
inline constexpr double pulseWidthDepth = 0.9;          // デューティー比 5 % 〜 95 %

struct SourceInfo
{
    Source source;
    const char* id;         // 保存に使う文字列
    const char* name;       // 画面の名前
    bool bipolar;           // 自然な範囲が -1..+1 か (そうでなければ 0..1)
};

struct DestInfo
{
    Dest dest;
    const char* id;             // 保存に使う文字列。ノブのある行き先は Parameter ID と同じ
    const char* name;
    const char* group;          // 画面のメニューのまとまり
    const char* parameterId;    // リングを出すノブのパラメーター。なければ nullptr
};

inline constexpr std::array<SourceInfo, numSources> sources { {
    { Source::none,       "",           "None",       false },
    { Source::lfo1,       "lfo1",       "LFO 1",      true },
    { Source::lfo2,       "lfo2",       "LFO 2",      true },
    { Source::modEnv1,    "modEnv1",    "Mod Env 1",  false },
    { Source::modEnv2,    "modEnv2",    "Mod Env 2",  false },
    { Source::ampEnv,     "ampEnv",     "Amp Env",    false },
    { Source::filterEnv,  "filterEnv",  "Filter Env", false },
    { Source::velocity,   "velocity",   "Velocity",   false },
    { Source::keyTrack,   "keyTrack",   "Key Track",  true },
    { Source::modWheel,   "modWheel",   "Mod Wheel",  false },
    { Source::aftertouch, "aftertouch", "Aftertouch", false },
    { Source::macro1,     "macro1",     "Macro 1",    false },
    { Source::macro2,     "macro2",     "Macro 2",    false },
    { Source::macro3,     "macro3",     "Macro 3",    false },
    { Source::macro4,     "macro4",     "Macro 4",    false },
} };

inline constexpr std::array<DestInfo, numDests> dests { {
    { Dest::none,           "",                   "None",            "",        nullptr },
    { Dest::pitch,          "pitch",              "Pitch",           "Pitch",   nullptr },
    { Dest::oscAPitch,      "osc.a.pitch",        "OSC A Pitch",     "OSC A",   "osc.a.semitone" },
    { Dest::oscBPitch,      "osc.b.pitch",        "OSC B Pitch",     "OSC B",   "osc.b.semitone" },
    { Dest::oscAPulseWidth, "osc.a.pulseWidth",   "OSC A Pulse Width", "OSC A", "osc.a.pulseWidth" },
    { Dest::oscBPulseWidth, "osc.b.pulseWidth",   "OSC B Pulse Width", "OSC B", "osc.b.pulseWidth" },
    { Dest::oscALevel,      "osc.a.level",        "OSC A Level",     "OSC A",   "osc.a.level" },
    { Dest::oscBLevel,      "osc.b.level",        "OSC B Level",     "OSC B",   "osc.b.level" },
    { Dest::subLevel,       "sub.level",          "Sub Level",       "Sub / Noise", "sub.level" },
    { Dest::noiseLevel,     "noise.level",        "Noise Level",     "Sub / Noise", "noise.level" },
    { Dest::cutoff,         "filter.cutoff",      "Filter Cutoff",   "Filter",  "filter.cutoff" },
    { Dest::resonance,      "filter.resonance",   "Filter Resonance", "Filter", "filter.resonance" },
    { Dest::filterDrive,    "filter.drive",       "Filter Drive",    "Filter",  "filter.drive" },
    { Dest::amp,            "amp",                "Amp",             "Amp",     nullptr },
    { Dest::pan,            "pan",                "Pan",             "Amp",     nullptr },
    { Dest::oscADetune,     "osc.a.detune",       "OSC A Detune",    "OSC A",   "osc.a.detune" },
    { Dest::oscBDetune,     "osc.b.detune",       "OSC B Detune",    "OSC B",   "osc.b.detune" },
    { Dest::driveAmount,    "fx.drive.drive",     "Drive Amount",    "FX Drive",  "fx.drive.drive" },
    { Dest::driveTone,      "fx.drive.tone",      "Drive Tone",      "FX Drive",  "fx.drive.tone" },
    { Dest::driveMix,       "fx.drive.mix",       "Drive Mix",       "FX Drive",  "fx.drive.mix" },
    { Dest::driveOutput,    "fx.drive.output",    "Drive Output",    "FX Drive",  "fx.drive.output" },
    { Dest::phaserRate,     "fx.phaser.rate",     "Phaser Rate",     "FX Phaser", "fx.phaser.rate" },
    { Dest::phaserDepth,    "fx.phaser.depth",    "Phaser Depth",    "FX Phaser", "fx.phaser.depth" },
    { Dest::phaserFeedback, "fx.phaser.feedback", "Phaser Feedback", "FX Phaser", "fx.phaser.feedback" },
    { Dest::phaserMix,      "fx.phaser.mix",      "Phaser Mix",      "FX Phaser", "fx.phaser.mix" },
    { Dest::chorusRate,     "fx.chorus.rate",     "Chorus Rate",     "FX Chorus", "fx.chorus.rate" },
    { Dest::chorusDepth,    "fx.chorus.depth",    "Chorus Depth",    "FX Chorus", "fx.chorus.depth" },
    { Dest::chorusWidth,    "fx.chorus.width",    "Chorus Width",    "FX Chorus", "fx.chorus.width" },
    { Dest::chorusMix,      "fx.chorus.mix",      "Chorus Mix",      "FX Chorus", "fx.chorus.mix" },
    { Dest::eqLowGain,      "fx.eq.lowGain",      "EQ Low Gain",     "FX EQ",     "fx.eq.lowGain" },
    { Dest::eqMidFreq,      "fx.eq.midFreq",      "EQ Mid Freq",     "FX EQ",     "fx.eq.midFreq" },
    { Dest::eqMidGain,      "fx.eq.midGain",      "EQ Mid Gain",     "FX EQ",     "fx.eq.midGain" },
    { Dest::eqHighGain,     "fx.eq.highGain",     "EQ High Gain",    "FX EQ",     "fx.eq.highGain" },
    { Dest::imagerWidth,    "fx.imager.width",    "Imager Width",    "FX Imager", "fx.imager.width" },
    { Dest::delayFeedback,  "fx.delay.feedback",  "Delay Feedback",  "FX Delay",  "fx.delay.feedback" },
    { Dest::delayTone,      "fx.delay.tone",      "Delay Tone",      "FX Delay",  "fx.delay.tone" },
    { Dest::delayMix,       "fx.delay.mix",       "Delay Mix",       "FX Delay",  "fx.delay.mix" },
    { Dest::delayDucking,   "fx.delay.ducking",   "Delay Ducking",   "FX Delay",  "fx.delay.ducking" },
    { Dest::reverbTone,     "fx.reverb.tone",     "Reverb Tone",     "FX Reverb", "fx.reverb.tone" },
    { Dest::reverbMix,      "fx.reverb.mix",      "Reverb Mix",      "FX Reverb", "fx.reverb.mix" },
    { Dest::macro1,         "macro.1",            "Macro 1",         "Macros",    "macro.1" },
    { Dest::macro2,         "macro.2",            "Macro 2",         "Macros",    "macro.2" },
    { Dest::macro3,         "macro.3",            "Macro 3",         "Macros",    "macro.3" },
    { Dest::macro4,         "macro.4",            "Macro 4",         "Macros",    "macro.4" },
} };

inline constexpr const SourceInfo& info (Source s) noexcept { return sources[static_cast<std::size_t> (s)]; }
inline constexpr const DestInfo& info (Dest d) noexcept { return dests[static_cast<std::size_t> (d)]; }

inline constexpr bool isVoiceDest (Dest d) noexcept
{
    return static_cast<int> (d) >= firstVoiceDest && static_cast<int> (d) < firstParamDest;
}

inline constexpr bool isParamDest (Dest d) noexcept
{
    return static_cast<int> (d) >= firstParamDest && static_cast<int> (d) < firstMacroDest;
}

inline constexpr bool isMacroDest (Dest d) noexcept
{
    return static_cast<int> (d) >= firstMacroDest && static_cast<int> (d) < numDests;
}

inline constexpr bool isGlobalDest (Dest d) noexcept { return isParamDest (d) || isMacroDest (d); }

inline constexpr bool isMacroSource (Source s) noexcept
{
    return static_cast<int> (s) >= static_cast<int> (Source::macro1) && static_cast<int> (s) <= static_cast<int> (Source::macro4);
}

inline constexpr int macroIndex (Source s) noexcept { return static_cast<int> (s) - static_cast<int> (Source::macro1); }
inline constexpr int macroIndex (Dest d) noexcept { return static_cast<int> (d) - firstMacroDest; }
inline constexpr int paramDestIndex (Dest d) noexcept { return static_cast<int> (d) - firstParamDest; }
inline constexpr int voiceDestIndex (Dest d) noexcept { return static_cast<int> (d) - firstVoiceDest; }

/** そのソースからその行き先へのルートが評価されるか。マクロ → マクロは循環の元なので評価しない
    (画面では作らせない。読み込んだデータにあれば、消さずに無効にして理由を出す。PS-002 R15)。 */
inline constexpr bool canRoute (Source s, Dest d) noexcept
{
    return s != Source::none && d != Dest::none && ! (isMacroSource (s) && isMacroDest (d));
}

inline Source sourceFromId (const char* id) noexcept
{
    for (const auto& s : sources)
        if (s.source != Source::none && std::strcmp (s.id, id) == 0)
            return s.source;

    return Source::none;
}

inline Dest destFromId (const char* id) noexcept
{
    for (const auto& d : dests)
        if (d.dest != Dest::none && std::strcmp (d.id, id) == 0)
            return d.dest;

    return Dest::none;
}

/** 浮動小数の厳密な比較 (「変わったか」「0 のままか」を見るためのもの。近さの比較ではない)。 */
inline constexpr bool same (float a, float b) noexcept { return ! (a < b) && ! (a > b); }

struct Route
{
    Source source = Source::none;
    Dest dest = Dest::none;
    float amount = 0.0f;        // -1..+1 (画面では -100〜+100 %)
    bool bipolar = false;       // Polarity: false = 単極 (0..1)、true = 両極 (-1..+1)
    bool enabled = true;

    constexpr bool operator== (const Route& other) const noexcept
    {
        return source == other.source && dest == other.dest && same (amount, other.amount)
            && bipolar == other.bipolar && enabled == other.enabled;
    }
};

/** オーディオスレッドへ渡す immutable なルートの表。固定長で、コピーしても確保が起きない。 */
struct RouteTable
{
    std::array<Route, maxRoutes> routes {};
    int count = 0;

    constexpr bool operator== (const RouteTable& other) const noexcept
    {
        if (count != other.count)
            return false;

        for (std::size_t i = 0; i < routes.size(); ++i)
            if (! (routes[i] == other.routes[i]))
                return false;

        return true;
    }
};

/** 音に効くルートか (On、ソースと行き先があり、循環でなく、Amount が 0 でない)。 */
inline constexpr bool isEffective (const Route& r) noexcept
{
    return r.enabled && ! same (r.amount, 0.0f) && canRoute (r.source, r.dest);
}

/** ソースの値 (自然な範囲) を、ルートの Polarity の範囲に直す。 */
inline constexpr float shape (float value, bool sourceIsBipolar, bool routeIsBipolar) noexcept
{
    if (sourceIsBipolar == routeIsBipolar)
        return value;

    return routeIsBipolar ? 2.0f * value - 1.0f : 0.5f * (value + 1.0f);
}

/** Global の行き先への足し分 (オーディオスレッドが決まった格子で計算する)。
    macro: マクロの実効値への足し分 (0..1 の単位)。param: パラメーターの正規化した値への足し分。 */
struct GlobalOffsets
{
    std::array<float, numMacroDests> macro {};
    std::array<float, numParamDests> param {};

    bool operator== (const GlobalOffsets& other) const noexcept
    {
        for (std::size_t i = 0; i < macro.size(); ++i)
            if (! same (macro[i], other.macro[i]))
                return false;

        for (std::size_t i = 0; i < param.size(); ++i)
            if (! same (param[i], other.param[i]))
                return false;

        return true;
    }

    bool isZero() const noexcept
    {
        for (const float v : macro)
            if (! same (v, 0.0f))
                return false;

        for (const float v : param)
            if (! same (v, 0.0f))
                return false;

        return true;
    }
};

} // namespace polybrisk::mod
