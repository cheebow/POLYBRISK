#include "PluginProcessor.h"
#include "TestHelpers.h"
#include "state/Parameters.h"
#include "fx/FxChain.h"

#include <chrono>
#include <cmath>
#include <vector>

// サニタイザーの下では、全音色の比較は時間がかかりすぎるので、前の音色を 2 つに絞る
#if defined(__has_feature)
 #if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
  #define POLYBRISK_TEST_UNDER_SANITIZER 1
 #endif
#endif

namespace
{
namespace ids = polybrisk::params::id;
using polybrisk::test::TempFolder;
using polybrisk::test::TimedMidi;

constexpr double sampleRate = 48000.0;

struct Blocks
{
    const char* name;
    std::vector<int> sizes;     // この順に繰り返す
};

/** 準備済みのプロセッサーを、blocks の大きさで total サンプル分進める (prepareToPlay は呼ばない)。 */
juce::AudioBuffer<float> advance (PolyBriskAudioProcessor& processor, const Blocks& blocks, int total, const std::vector<TimedMidi>& events = {},
                                  size_t* blockIndex = nullptr)
{
    juce::AudioBuffer<float> output (2, total);
    output.clear();
    juce::AudioBuffer<float> buffer (2, 2048);
    size_t localIndex = 0;
    auto& index = blockIndex != nullptr ? *blockIndex : localIndex;

    for (int position = 0; position < total;)
    {
        const int n = std::min (blocks.sizes[index++ % blocks.sizes.size()], total - position);
        juce::MidiBuffer midi;

        for (const auto& e : events)
            if (e.samplePosition >= position && e.samplePosition < position + n)
                midi.addEvent (e.message, e.samplePosition - position);

        juce::AudioBuffer<float> view (buffer.getArrayOfWritePointers(), 2, n);
        processor.processBlock (view, midi);

        for (int ch = 0; ch < 2; ++ch)
            output.copyFrom (ch, position, view, ch, 0, n);

        position += n;
    }

    return output;
}

void prepare (PolyBriskAudioProcessor& processor)
{
    processor.setRateAndBufferSizeDetails (sampleRate, 2048);
    processor.prepareToPlay (sampleRate, 2048);
}

double maxDifference (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
{
    double diff = 0.0;

    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < a.getNumSamples(); ++i)
            diff = std::max (diff, static_cast<double> (std::abs (a.getSample (ch, i) - b.getSample (ch, i))));

    return diff;
}

double level (const juce::AudioBuffer<float>& buffer, int start, int length)
{
    return std::max (polybrisk::test::rms (buffer.getReadPointer (0, start), length), polybrisk::test::rms (buffer.getReadPointer (1, start), length));
}

/** b の音量が a に対して何 dB 違うか (どちらも -80 dBFS より小さければ 0)。 */
double levelDifferenceDb (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b, int start, int length)
{
    const double la = level (a, start, length), lb = level (b, start, length);
    return std::max (la, lb) < 1.0e-4 ? 0.0 : 20.0 * std::log10 (std::max (lb, 1.0e-6) / std::max (la, 1.0e-6));
}

double peakExcessDb (const juce::AudioBuffer<float>& reference, const juce::AudioBuffer<float>& out)
{
    const double a = polybrisk::test::peakLevel (reference), b = polybrisk::test::peakLevel (out);
    return 20.0 * std::log10 (std::max (b, 1.0e-6) / std::max (a, 1.0e-6));
}

juce::MemoryBlock stateOfPreset (const juce::File& root, int index)
{
    PolyBriskAudioProcessor source (root);
    source.getPresetManager().load (index);
    juce::MemoryBlock state;
    source.getStateInformation (state);
    return state;
}

void restore (PolyBriskAudioProcessor& processor, const juce::MemoryBlock& state)
{
    processor.setStateInformation (state.getData(), static_cast<int> (state.getSize()));
}

float value (PolyBriskAudioProcessor& processor, const char* id)
{
    return processor.getValueTreeState().getRawParameterValue (id)->load();
}

void setValue (PolyBriskAudioProcessor& processor, const char* id, float realValue)
{
    auto* param = processor.getValueTreeState().getParameter (id);
    param->setValueNotifyingHost (param->convertTo0to1 (realValue));
}

/** 全ボイス共通の LFO が、鍵に同期せずに走っている音色か (Key Sync が OFF で、LFO の行き先が 1 つでもある、または
    マクロが LFO の深さを動かせる)。この位相は「いつ鳴らしたか」で決まり、音色を入れ替えても戻さない (仕様)。 */
bool usesFreeRunningLfo (PolyBriskAudioProcessor& processor)
{
    if (value (processor, ids::lfoRetrigger) >= 0.5f)
        return false;

    for (const char* id : { ids::lfoCutoff, ids::lfoPulseWidth, ids::lfoPitch, ids::lfoAmp })
        if (! juce::exactlyEqual (value (processor, id), 0.0f))
            return true;

    for (int m = 0; m < polybrisk::macro::numMacros; ++m)
        for (const auto& mapping : processor.getMetaState().getMacro (m).mappings)
            if (mapping.target.startsWith ("lfo."))
                return true;

    // LFO 2 (D-096) が Free で、ルートのソースになっている音色 (0.2.0 で足した Factory 音色。D-098) も同じ:
    // 位相は鍵で始め直さないので、「いつ鳴らしたか」で決まる
    if (value (processor, ids::lfo2Trigger) < 0.5f)
        for (const auto& route : processor.getMetaState().getModRoutes())
            if (route.enabled && route.source == polybrisk::mod::Source::lfo2)
                return true;

    return false;
}

/** 音ごとのソース (Velocity、Key Track、エンベロープ、音ごとの LFO 2) を、全体の行き先 (FX、Detune、マクロ) へ送るルートが
    ある音色か (0.2.0 で足した Factory 音色。D-098)。全体の行き先のルートは、入れ替えの直後の約 5 ms でなだらかに効きはじめる
    (SPEC §7.8「切り替え」)。最初からこの音色だったインスタンスとは、波形がサンプル単位では一致しない (仕様)。 */
bool usesVoiceSourceIntoGlobalDest (PolyBriskAudioProcessor& processor)
{
    using polybrisk::mod::Source;

    for (const auto& route : processor.getMetaState().getModRoutes())
        if (route.enabled && polybrisk::mod::isGlobalDest (route.dest)
            && (route.source == Source::velocity || route.source == Source::keyTrack || route.source == Source::modEnv1
                || route.source == Source::modEnv2 || route.source == Source::ampEnv || route.source == Source::filterEnv
                || route.source == Source::lfo2))
            return true;

    return false;
}

/** 自走 LFO も Gate も Arpeggiator も使わない音色を、from 番目から順に count 個。 */
std::vector<int> plainPresets (const juce::File& root, int from, int count)
{
    std::vector<int> found;
    PolyBriskAudioProcessor probe (root);

    for (int i = from; i < probe.getPresetManager().getNumPresets() && static_cast<int> (found.size()) < count; ++i)
    {
        probe.getPresetManager().load (i);

        if (! usesFreeRunningLfo (probe) && value (probe, ids::gateEnabled) < 0.5f && value (probe, ids::arpEnabled) < 0.5f)
            found.push_back (i);
    }

    return found;
}

int findPreset (PolyBriskAudioProcessor& processor, const juce::String& name)
{
    auto& manager = processor.getPresetManager();

    for (int i = 0; i < manager.getNumPresets(); ++i)
        if (manager.getEntry (i).info.name == name)
            return i;

    return -1;
}

/** 無音のあいだに音色全体を入れ替えたとき、最初の発音が前の音色の設定を引きずらないこと (D-082)。
    鳴っているあいだの入れ替え、通常の編集は、これまでと同じであること。 */
class SoundSwitchTests final : public juce::UnitTest
{
public:
    SoundSwitchTests() : juce::UnitTest ("Sound switch", "soundswitch") {}

    void runTest() override
    {
        const std::vector<TimedMidi> chord { { 0, juce::MidiMessage::noteOn (1, 57, 0.8f) }, { 0, juce::MidiMessage::noteOn (1, 64, 0.8f) } };
        const std::vector<Blocks> blockShapes { { "fixed 64", { 64 } }, { "variable", { 37, 128, 1, 64, 26 } } };   // どちらも 256 サンプルで一巡する
        const int preRoll = 256, total = 24000, head = 1440;

        beginTest ("Silent switch or restore: the first note sounds as if the instance had always had this sound (128 sounds x previous sounds x block shapes)");
        {
            const TempFolder root;
            int count = 0;
            {
                PolyBriskAudioProcessor probe (root.folder);
                count = probe.getPresetManager().getNumPresets();
            }

           #if POLYBRISK_TEST_UNDER_SANITIZER
            const std::vector<int> previousPresets { 0, count / 2 };
           #else
            const std::vector<int> previousPresets { 0, 4, 9, 20, count / 2, count - 1 };
           #endif

            int exactCases = 0, exactMismatches = 0, lfoCases = 0, lfoSounds = 0;
            double worstHeadDb = 0.0, worstPeakDb = 0.0, worstOldHeadDb = 0.0, worstOldPeakDb = 0.0;
            juce::String firstMismatch;
            juce::StringArray mismatchNames;

            for (int target = 0; target < count; ++target)
            {
                const auto state = stateOfPreset (root.folder, target);
                bool freeLfo = false;
                juce::String name;

                for (const auto& blocks : blockShapes)
                {
                    // 基準: 最初からこの音色だったインスタンス (準備の前に復元)
                    PolyBriskAudioProcessor fresh (root.folder);
                    restore (fresh, state);
                    // 波形の一致を求めない音色: 自走 LFO と、音ごとのソースを全体の行き先へ送るルート (音量とピークは下で見る)
                    freeLfo = usesFreeRunningLfo (fresh) || usesVoiceSourceIntoGlobalDest (fresh);
                    name = fresh.getMetaState().getPresetInfo().name;
                    prepare (fresh);
                    advance (fresh, blocks, preRoll);
                    const auto reference = advance (fresh, blocks, total, chord);

                    for (const int previous : previousPresets)
                    {
                        for (const bool byPresetLoad : { true, false })
                        {
                            // 前の音色で準備 → 同じだけ無音を流す → 入れ替える → 発音
                            PolyBriskAudioProcessor processor (root.folder);
                            processor.getPresetManager().load (previous);
                            prepare (processor);
                            advance (processor, blocks, preRoll);

                            if (byPresetLoad)
                                processor.getPresetManager().load (target);
                            else
                                restore (processor, state);

                            const auto out = advance (processor, blocks, total, chord);
                            const double headDb = std::abs (levelDifferenceDb (reference, out, 0, head));
                            const double peakDb = peakExcessDb (reference, out);

                            if (freeLfo)
                            {
                                // 自走 LFO の位相は、無音のあいだも前の音色の Rate で進んでいた: 波形は一致しない (仕様)。
                                // 音量とピークが、前の音色の設定に引きずられていないことを見る
                                ++lfoCases;
                            }
                            else
                            {
                                ++exactCases;

                                if (maxDifference (reference, out) > 0.0)
                                {
                                    ++exactMismatches;
                                    mismatchNames.addIfNotAlreadyThere (name);
                                    if (firstMismatch.isEmpty())
                                        firstMismatch = name + " after preset " + juce::String (previous + 1) + ", " + blocks.name + (byPresetLoad ? ", preset load" : ", restore");
                                }
                            }

                            worstHeadDb = std::max (worstHeadDb, headDb);
                            worstPeakDb = std::max (worstPeakDb, peakDb);
                        }

                        // 陽性対照: 始め直しを止めると (0.1.0 と同じ動作)、差が出る
                        if (previous == previousPresets.front() && blocks.sizes.size() == 1)
                        {
                            PolyBriskAudioProcessor old (root.folder);
                            old.setRestartOnSoundSwitchForTests (false);
                            old.getPresetManager().load (previous);
                            prepare (old);
                            advance (old, blocks, preRoll);
                            old.getPresetManager().load (target);
                            const auto out = advance (old, blocks, total, chord);
                            worstOldHeadDb = std::max (worstOldHeadDb, std::abs (levelDifferenceDb (reference, out, 0, head)));
                            worstOldPeakDb = std::max (worstOldPeakDb, peakExcessDb (reference, out));
                        }
                    }
                }

                lfoSounds += freeLfo ? 1 : 0;
            }

            logMessage ("sounds with a free-running LFO: " + juce::String (lfoSounds) + " of " + juce::String (count)
                        + "; exact cases " + juce::String (exactCases) + " (mismatches " + juce::String (exactMismatches) + "), LFO cases " + juce::String (lfoCases)
                        + "; worst first-30-ms level difference " + juce::String (worstHeadDb, 3) + " dB, worst peak excess " + juce::String (worstPeakDb, 3) + " dB"
                        + "; without the restart (0.1.0 behaviour): " + juce::String (worstOldHeadDb, 2) + " dB and " + juce::String (worstOldPeakDb, 2) + " dB");

            // 自走 LFO を使わない音色: サンプル単位で一致
            expectEquals (exactMismatches, 0, "first mismatch: " + firstMismatch + "; sounds: " + mismatchNames.joinIntoString (", "));
            expect (exactCases > 0 && lfoCases > 0);

            // 全音色 (自走 LFO を含む): 最初の 30 ms の音量差が 1 dB 以内、ピークの超過が 0.5 dB 以内
            expect (worstHeadDb <= 1.0, "first 30 ms level difference: " + juce::String (worstHeadDb, 3) + " dB");
            expect (worstPeakDb <= 0.5, "peak excess: " + juce::String (worstPeakDb, 3) + " dB");

            // 対照が効いていること (止めれば、はっきり差が出る)
            expect (worstOldHeadDb > 3.0 && worstOldPeakDb > 1.0);
        }

        beginTest ("A Trance Gate whose first step is closed starts closed after a silent switch (no 10 ms fade-in from the previous sound)");
        {
            const TempFolder root;
            const Blocks blocks { "fixed 64", { 64 } };

            for (const char* name : { "Pump Saw", "Gated Noise Wash", "Ping Pong Gate Pad", "Split Gallop Organ" })
            {
                PolyBriskAudioProcessor fresh (root.folder);
                const int target = findPreset (fresh, name);
                expect (target >= 0, name);

                if (target < 0)
                    continue;

                fresh.getPresetManager().load (target);
                expect (value (fresh, ids::gateEnabled) >= 0.5f, name);
                prepare (fresh);
                advance (fresh, blocks, preRoll);
                const auto reference = advance (fresh, blocks, 4800, chord);

                PolyBriskAudioProcessor processor (root.folder), old (root.folder);
                old.setRestartOnSoundSwitchForTests (false);

                for (auto* p : { &processor, &old })
                {
                    p->getPresetManager().load (0);     // Gate のない音色
                    prepare (*p);
                    advance (*p, blocks, preRoll);
                    p->getPresetManager().load (target);
                }

                expectEquals (maxDifference (reference, advance (processor, blocks, 4800, chord)), 0.0, name);
                expect (maxDifference (reference, advance (old, blocks, 4800, chord)) > 0.0, name);     // 対照
            }
        }

        beginTest ("While something is sounding (held, releasing, FX tail), a switch or restore is smoothed exactly as before");
        {
            const TempFolder root;
            const Blocks blocks { "variable", { 37, 128, 1, 64, 26 } };

            struct Situation { const char* name; int previous; int switchAt; bool releaseFirst; };

            // previous: 5 = 長い音、Delay / Reverb のある音色を含める。switchAt: 入れ替えるサンプル位置
            int delayPreset = -1, reverbPreset = -1;
            {
                PolyBriskAudioProcessor probe (root.folder);

                for (int i = 0; i < probe.getPresetManager().getNumPresets() && (delayPreset < 0 || reverbPreset < 0); ++i)
                {
                    probe.getPresetManager().load (i);
                    if (delayPreset < 0 && value (probe, ids::delayEnabled) >= 0.5f && value (probe, ids::delayMix) > 10.0f) delayPreset = i;
                    if (reverbPreset < 0 && value (probe, ids::reverbEnabled) >= 0.5f && value (probe, ids::reverbMix) > 10.0f && value (probe, ids::delayEnabled) < 0.5f) reverbPreset = i;
                }
            }

            expect (delayPreset >= 0 && reverbPreset >= 0);

            const std::vector<Situation> situations {
                { "key held", 0, 9600, false },
                { "releasing", 3, 5000, true },                 // 4800 で離した直後
                { "delay tail", delayPreset, 24000, true },     // ボイスは止まり、ディレイの反復が残っている
                { "reverb tail", reverbPreset, 14400, true } };

            for (const auto& s : situations)
            {
                for (const bool byPresetLoad : { true, false })
                {
                    const int target = 40;
                    const auto state = stateOfPreset (root.folder, target);
                    std::vector<juce::AudioBuffer<float>> outputs;
                    bool wasSounding = false;

                    for (const bool restart : { true, false })
                    {
                        PolyBriskAudioProcessor processor (root.folder);
                        processor.setRestartOnSoundSwitchForTests (restart);
                        processor.getPresetManager().load (s.previous);
                        prepare (processor);
                        size_t blockIndex = 0;

                        std::vector<TimedMidi> first { { 0, juce::MidiMessage::noteOn (1, 60, 0.9f) } };
                        if (s.releaseFirst)
                            first.push_back ({ 4800, juce::MidiMessage::noteOff (1, 60) });

                        const auto before = advance (processor, blocks, s.switchAt, first, &blockIndex);
                        wasSounding = polybrisk::test::peakLevel (before, s.switchAt - 256, 256) > 1.0e-5f;

                        if (byPresetLoad)
                            processor.getPresetManager().load (target);
                        else
                            restore (processor, state);

                        // 入れ替えの直後に、新しいノート
                        outputs.push_back (advance (processor, blocks, 24000, { { 0, juce::MidiMessage::noteOn (1, 64, 0.8f) } }, &blockIndex));
                    }

                    expect (wasSounding, juce::String (s.name) + ": the situation was already silent, so it tests nothing");
                    expectEquals (maxDifference (outputs[0], outputs[1]), 0.0, juce::String (s.name) + (byPresetLoad ? " (preset load)" : " (restore)"));
                }
            }
        }

        beginTest ("Sustain pedal and a latched Arpeggiator: what they hold keeps the old smoothing; after they are silent, the next sound starts clean");
        {
            const TempFolder root;
            const Blocks blocks { "fixed 64", { 64 } };
            const auto plain = plainPresets (root.folder, 30, 2);
            expect (plain.size() == 2);
            const int target = plain[0];

            // ペダルで伸びている音がある: 鳴っているので、始め直さない
            {
                std::vector<juce::AudioBuffer<float>> outputs;

                for (const bool restart : { true, false })
                {
                    PolyBriskAudioProcessor processor (root.folder);
                    processor.setRestartOnSoundSwitchForTests (restart);
                    processor.getPresetManager().load (0);
                    prepare (processor);
                    advance (processor, blocks, 9600, { { 0, juce::MidiMessage::controllerEvent (1, 64, 127) },
                                                        { 64, juce::MidiMessage::noteOn (1, 60, 0.9f) },
                                                        { 4800, juce::MidiMessage::noteOff (1, 60) } });
                    processor.getPresetManager().load (target);
                    outputs.push_back (advance (processor, blocks, 24000, { { 0, juce::MidiMessage::noteOn (1, 64, 0.8f) },
                                                                             { 12000, juce::MidiMessage::controllerEvent (1, 64, 0) } }));
                }

                expectEquals (maxDifference (outputs[0], outputs[1]), 0.0);
                expect (polybrisk::test::peakLevel (outputs[0], 0, 4800) > 0.001f);
            }

            // ペダルを踏んでいるだけ (鳴っている音はない): 始め直す。ペダルの状態は残る (次の音は、離しても伸びる)
            {
                PolyBriskAudioProcessor fresh (root.folder);
                fresh.getPresetManager().load (target);
                prepare (fresh);
                advance (fresh, blocks, 256, { { 0, juce::MidiMessage::controllerEvent (1, 64, 127) } });
                const std::vector<TimedMidi> note { { 0, juce::MidiMessage::noteOn (1, 64, 0.8f) }, { 2400, juce::MidiMessage::noteOff (1, 64) } };
                const auto reference = advance (fresh, blocks, 24000, note);

                PolyBriskAudioProcessor processor (root.folder);
                processor.getPresetManager().load (0);
                prepare (processor);
                advance (processor, blocks, 256, { { 0, juce::MidiMessage::controllerEvent (1, 64, 127) } });
                processor.getPresetManager().load (target);
                const auto out = advance (processor, blocks, 24000, note);
                expectEquals (maxDifference (reference, out), 0.0);
                expect (polybrisk::test::peakLevel (out, 19200, 4800) > 0.001f, "the pedal should still be holding the note");
            }

            // Latch した Arpeggiator: 入れ替えは生成ノートを終わらせる (これまでどおり)。鳴り終わったあとの次の音は、きれいに始まる
            {
                PolyBriskAudioProcessor processor (root.folder);
                processor.getPresetManager().load (0);
                setValue (processor, ids::arpEnabled, 1.0f);
                setValue (processor, ids::arpLatch, 1.0f);
                setValue (processor, ids::ampRelease, 10.0f);
                prepare (processor);
                advance (processor, blocks, 48000, { { 0, juce::MidiMessage::noteOn (1, 60, 0.9f) }, { 2400, juce::MidiMessage::noteOff (1, 60) } });
                expect (polybrisk::test::peakLevel (advance (processor, blocks, 48000)) > 0.001f, "the latched arpeggio should be playing");

                processor.getPresetManager().load (target);
                advance (processor, blocks, 480000);                                               // 生成ノートと FX の尾が消えるまで
                expectEquals (polybrisk::test::peakLevel (advance (processor, blocks, 4800)), 0.0f);    // Arp は止まっている

                // 無音になったあとで、もう一度入れ替える: 最初からその音色だったインスタンスと、音量・ピークが合う
                const int next = plain[1];
                PolyBriskAudioProcessor fresh (root.folder);
                fresh.getPresetManager().load (next);
                prepare (fresh);
                advance (fresh, blocks, 256);
                const auto reference = advance (fresh, blocks, 24000, chord);

                processor.getPresetManager().load (next);
                const auto out = advance (processor, blocks, 24000, chord);
                expect (std::abs (levelDifferenceDb (reference, out, 0, head)) <= 1.0);
                expect (peakExcessDb (reference, out) <= 0.5);
            }
        }

        beginTest ("Restores and switches one after another: the last one is the sound, and it starts clean");
        {
            const TempFolder root;
            const Blocks blocks { "fixed 64", { 64 } };
            const auto plain = plainPresets (root.folder, 30, 2);
            expect (plain.size() == 2);
            const int a = 20, b = plain[0], c = plain[1];
            const auto stateB = stateOfPreset (root.folder, b), stateC = stateOfPreset (root.folder, c);

            const auto referenceFor = [&] (int preset)
            {
                PolyBriskAudioProcessor fresh (root.folder);
                fresh.getPresetManager().load (preset);
                prepare (fresh);
                advance (fresh, blocks, 512);
                return advance (fresh, blocks, 24000, chord);
            };

            const auto referenceB = referenceFor (b), referenceC = referenceFor (c);

            // 復元 → すぐ切り替え (あいだにブロックなし)、切り替え → すぐ復元、あいだにブロックあり
            for (int order = 0; order < 4; ++order)
            {
                PolyBriskAudioProcessor processor (root.folder);
                processor.getPresetManager().load (a);
                prepare (processor);
                advance (processor, blocks, 256);

                if (order == 0)      { restore (processor, stateC); processor.getPresetManager().load (b); advance (processor, blocks, 256); }
                else if (order == 1) { processor.getPresetManager().load (c); restore (processor, stateB); advance (processor, blocks, 256); }
                else if (order == 2) { restore (processor, stateC); advance (processor, blocks, 128); processor.getPresetManager().load (b); advance (processor, blocks, 128); }
                else                 { processor.getPresetManager().load (b); advance (processor, blocks, 128); restore (processor, stateC); advance (processor, blocks, 128); }

                const auto out = advance (processor, blocks, 24000, chord);
                expectEquals (maxDifference (order == 3 ? referenceC : referenceB, out), 0.0, "order " + juce::String (order));
            }
        }

        beginTest ("Ordinary edits, automation and CC macros in silence are still smoothed: they never restart anything");
        {
            const TempFolder root;
            const Blocks blocks { "fixed 64", { 64 } };
            std::vector<juce::AudioBuffer<float>> outputs;

            for (const bool restart : { true, false })
            {
                PolyBriskAudioProcessor processor (root.folder);
                processor.setRestartOnSoundSwitchForTests (restart);
                processor.getPresetManager().load (9);
                processor.getMetaState().setMacroCc (0, 21);
                prepare (processor);
                advance (processor, blocks, 256);       // 読み込みの分の始め直しは、ここで済む (両方のインスタンスで同じにするため、下では起こさない)
                processor.setRestartOnSoundSwitchForTests (true);

                // 無音のあいだの編集 (ノブ、オートメーション、FX の ON/OFF、Gate、CC のマクロ)。直後に発音する
                setValue (processor, ids::filterCutoff, 300.0f);
                setValue (processor, ids::outputGain, -12.0f);
                setValue (processor, ids::oscA.detune, 80.0f);
                setValue (processor, ids::delayEnabled, 1.0f);
                setValue (processor, ids::delayMix, 60.0f);
                setValue (processor, ids::gateEnabled, 1.0f);
                processor.getMetaState().setGateStep (0, 0.0f, 0);

                std::vector<TimedMidi> events { { 0, juce::MidiMessage::controllerEvent (1, 21, 127) },
                                                { 0, juce::MidiMessage::noteOn (1, 57, 0.8f) } };
                outputs.push_back (advance (processor, blocks, 24000, events));
            }

            // 始め直しが起きていれば、0.1.0 と同じ動作のインスタンスと違う音になる
            expectEquals (maxDifference (outputs[0], outputs[1]), 0.0);
            expect (polybrisk::test::peakLevel (outputs[0]) > 0.001f);
        }

        beginTest ("What a switch must not touch: the phase of a free-running LFO and of the vibrato, the clock, tempo sync");
        {
            // 同じ音色を、無音のあいだに読み込み直す。前の音色の設定は残りようがないので、始め直しを行っても行わなくても、
            // 音は変わらないはず。はっきり変わるなら、始め直しが位相やクロックなど、触れてはいけないものを動かしている。
            // 完全には一致しない: 始め直した直後の発音は、その場で計算し直したコントロール値から始まる (prepare の直後と同じ)。
            // そうでない発音は、直前の更新 (最大 1 周期前) の値から始まる。LFO の行き先がカットオフや音量の音色では、
            // 発音の頭にその分の差 (実測で 1e-3 未満) が出る。位相がずれた場合の差は、その 10 倍以上になる
            const TempFolder root;
            int checked = 0;
            double worst = 0.0;

            for (const char* name : { "Tremolo Keys", "PWM Brass", "Lo-Fi Tape Saw", "Wobble Bass", "Tidal Saw", "Acid Arp Line", "Hollow Night Pad",
                                      "Glide Saw Lead", "Growl Brass", "Anthem Saw" })   // Gate の音色は入れない: Gate のフェードは、始め直しの対象
            {
                for (const double bpm : { 0.0, 128.0 })
                {
                    for (const bool byPresetLoad : { true, false })
                    {
                        std::vector<juce::AudioBuffer<float>> outputs;

                        for (const bool restart : { true, false })
                        {
                            PolyBriskAudioProcessor processor (root.folder);
                            processor.setRestartOnSoundSwitchForTests (restart);
                            const int target = findPreset (processor, name);
                            expect (target >= 0, name);

                            if (target < 0)
                                continue;

                            processor.getPresetManager().load (target);
                            juce::MemoryBlock state;
                            processor.getStateInformation (state);

                            // 1.3 秒ほど無音を流し (LFO、ビブラート、クロックが進む)、読み込み直して発音する。
                            // renderProcessor は準備し直すので、続きは自前で進める
                            struct PlayHead final : juce::AudioPlayHead
                            {
                                juce::Optional<PositionInfo> getPosition() const override
                                {
                                    PositionInfo info;
                                    info.setBpm (bpm);
                                    info.setIsPlaying (true);
                                    info.setPpqPosition (static_cast<double> (samples) * bpm / (60.0 * sampleRate));
                                    return info;
                                }

                                double bpm = 120.0;
                                juce::int64 samples = 0;
                            } playHead;

                            playHead.bpm = bpm;

                            if (bpm > 0.0)
                                processor.setPlayHead (&playHead);

                            prepare (processor);
                            juce::AudioBuffer<float> buffer (2, 64), output (2, 24000);
                            juce::MidiBuffer midi;

                            // モジュレーションホイールは、最初のブロックで上げておく (ビブラートが掛かる。その値のスムージングは、
                            // 準備の直後なので、どちらのインスタンスでも最初から目標値)
                            midi.addEvent (juce::MidiMessage::controllerEvent (1, 1, 127), 0);

                            for (int i = 0; i < 1000; ++i)
                            {
                                processor.processBlock (buffer, midi);
                                midi.clear();
                                playHead.samples += 64;
                            }

                            if (byPresetLoad)
                                processor.getPresetManager().load (target);
                            else
                                restore (processor, state);

                            midi.addEvent (juce::MidiMessage::noteOn (1, 57, 0.8f), 0);
                            midi.addEvent (juce::MidiMessage::noteOn (1, 64, 0.8f), 0);

                            for (int position = 0; position < 24000; position += 64)
                            {
                                processor.processBlock (buffer, midi);
                                midi.clear();
                                playHead.samples += 64;

                                for (int ch = 0; ch < 2; ++ch)
                                    output.copyFrom (ch, position, buffer, ch, 0, std::min (64, 24000 - position));
                            }

                            processor.setPlayHead (nullptr);
                            outputs.push_back (output);
                        }

                        if (outputs.size() == 2)
                        {
                            ++checked;
                            const double difference = maxDifference (outputs[0], outputs[1]);
                            worst = std::max (worst, difference);
                            expect (difference < 3.0e-3, juce::String (name) + (bpm > 0.0 ? ", host playing" : ", no host tempo")
                                                             + (byPresetLoad ? ", preset load" : ", restore") + ": " + juce::String (difference, 6));
                            expect (polybrisk::test::peakLevel (outputs[0]) > 0.001f, name);
                        }
                    }
                }
            }

            expectEquals (checked, 40);
            logMessage ("reloading the same sound in silence, with and without the restart: largest difference " + juce::String (worst, 6));
        }

        beginTest ("Macro values belong to the sound too: after a silent switch, a macro does not glide in from the previous sound's value");
        {
            const TempFolder root;
            const Blocks blocks { "fixed 64", { 64 } };
            const auto plain = plainPresets (root.folder, 30, 1);
            expect (plain.size() == 1);

            // マクロ 1 を最大にして、カットオフを大きく開く音色
            juce::MemoryBlock state;
            {
                PolyBriskAudioProcessor source (root.folder);
                source.getPresetManager().load (plain[0]);
                setValue (source, ids::filterCutoff, 400.0f);
                expect (source.getMetaState().setMapping (0, { ids::filterCutoff, 0.0f, 0.6f, polybrisk::macro::Curve::linear }));
                setValue (source, ids::macros[0], 100.0f);
                source.getStateInformation (state);
            }

            PolyBriskAudioProcessor fresh (root.folder);
            restore (fresh, state);
            prepare (fresh);
            advance (fresh, blocks, 256);
            const auto reference = advance (fresh, blocks, 12000, chord);

            // 前の音色では、マクロ 1 は 0
            std::vector<double> differences;

            for (const bool restart : { true, false })
            {
                PolyBriskAudioProcessor processor (root.folder);
                processor.setRestartOnSoundSwitchForTests (restart);
                processor.getPresetManager().load (0);
                setValue (processor, ids::macros[0], 0.0f);
                prepare (processor);
                advance (processor, blocks, 256);
                restore (processor, state);
                differences.push_back (maxDifference (reference, advance (processor, blocks, 12000, chord)));
            }

            expectEquals (differences[0], 0.0);
            expect (differences[1] > 0.0);      // 対照: 0.1.0 と同じ動作では、マクロが前の値から 10 ms かけて動く
        }

        beginTest ("A sound loaded or restored before prepareToPlay plays exactly as in 0.1.0 (nothing to restart: the usual way a project opens)");
        {
            const TempFolder root;
            const Blocks blocks { "fixed 64", { 64 } };

            for (const char* name : { "Tremolo Keys", "PWM Brass", "Wobble Bass", "Sweep Gate Trance", "Pump Saw", "Acid Arp Line", "Anthem Saw" })
            {
                for (const bool byPresetLoad : { true, false })
                {
                    std::vector<juce::AudioBuffer<float>> outputs;

                    for (const bool restart : { true, false })
                    {
                        PolyBriskAudioProcessor processor (root.folder);
                        processor.setRestartOnSoundSwitchForTests (restart);
                        const int target = findPreset (processor, name);
                        expect (target >= 0, name);

                        if (target < 0)
                            continue;

                        if (byPresetLoad)
                            processor.getPresetManager().load (target);
                        else
                            restore (processor, stateOfPreset (root.folder, target));

                        prepare (processor);

                        // 最初のブロックの先頭で発音する (準備の直後の発音は、コントロール値をその場で計算する)
                        outputs.push_back (advance (processor, blocks, 24000, chord));
                    }

                    if (outputs.size() == 2)
                        expectEquals (maxDifference (outputs[0], outputs[1]), 0.0, juce::String (name) + (byPresetLoad ? " (preset load)" : " (restore)"));
                }
            }
        }

        beginTest ("The block that restarts the smoothing costs no more than any other block");
        {
            const TempFolder root;
            PolyBriskAudioProcessor processor (root.folder);
            int delayPreset = -1;

            for (int i = 0; i < processor.getPresetManager().getNumPresets() && delayPreset < 0; ++i)
            {
                processor.getPresetManager().load (i);
                if (value (processor, ids::delayEnabled) >= 0.5f && value (processor, ids::reverbEnabled) >= 0.5f)
                    delayPreset = i;
            }

            expect (delayPreset >= 0);
            processor.setRateAndBufferSizeDetails (96000.0, 64);
            processor.prepareToPlay (96000.0, 64);
            juce::AudioBuffer<float> buffer (2, 64);
            juce::MidiBuffer midi;

            const auto timeBlock = [&]
            {
                const auto start = std::chrono::steady_clock::now();
                processor.processBlock (buffer, midi);
                return std::chrono::duration<double, std::micro> (std::chrono::steady_clock::now() - start).count();
            };

            for (int i = 0; i < 200; ++i)
                timeBlock();

            // 無音のブロックと、入れ替えの直後 (始め直しを行う) のブロックを、交互に測る。それぞれの最小値を比べる
            // (最小値は、ほかの処理に邪魔されなかったときの時間)
            double ordinary = 1.0e9, restarting = 1.0e9;

            for (int i = 0; i < 60; ++i)
            {
                for (int k = 0; k < 4; ++k)
                    ordinary = std::min (ordinary, timeBlock());

                processor.getPresetManager().load (i % 2 == 0 ? delayPreset : 0);
                restarting = std::min (restarting, timeBlock());
            }

            logMessage ("silent 64-sample block at 96 kHz: " + juce::String (ordinary, 2) + " us; the block that restarts the smoothing: "
                        + juce::String (restarting, 2) + " us (one block of 64 samples lasts 667 us)");

            // 参考: FX 全体の reset() (Delay / Reverb のバッファを埋め直す) にかかる時間。始め直しでは、これを呼ばない
            {
                polybrisk::FxChain chain;
                chain.prepare (96000.0);
                double fullReset = 1.0e9;

                for (int i = 0; i < 50; ++i)
                {
                    const auto start = std::chrono::steady_clock::now();
                    chain.reset();
                    fullReset = std::min (fullReset, std::chrono::duration<double, std::micro> (std::chrono::steady_clock::now() - start).count());
                }

                logMessage ("for comparison, FxChain::reset() at 96 kHz (not used by the restart): " + juce::String (fullReset, 1) + " us");
            }

            // 余裕を見た上限: 1 ブロックの時間の 1/10 を超えない、かつ、ふつうのブロックの 20 倍 + 20 us を超えない
           #if ! POLYBRISK_TEST_UNDER_SANITIZER      // サニタイザーの下では、どのブロックも数十倍遅い: 絶対値は見ず、比だけを見る
            expect (restarting < 66.7, "restart block took " + juce::String (restarting, 2) + " us");
           #endif
            expect (restarting < ordinary * 20.0 + 20.0);
        }
    }
};

SoundSwitchTests soundSwitchTests;
} // namespace
