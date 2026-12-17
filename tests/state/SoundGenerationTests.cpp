// 音色の入れ替え (状態の復元・プリセットの読込) が、オーディオスレッドの 1 ブロックの途中で終わった場合 (D-101)。
// そのブロックは前の音色の設定で動いている。そこで受けた CC と MIDI Learn の結果を、入れ替えたあとの音色へ書かないこと。
// 入れ替えたあとに受けた操作は、落とさないこと。
//
// 順序は決定的に作る: processBlock は、設定を取り込んだあと、MIDI を処理する前に、ホストの再生位置を尋ねる。
// テストの AudioPlayHead が、その中で音色を入れ替える。
#include "PluginProcessor.h"
#include "TestHelpers.h"
#include "state/Parameters.h"

#include <atomic>
#include <functional>
#include <thread>

namespace
{
namespace ids = polybrisk::params::id;
using polybrisk::test::TempFolder;
using polybrisk::test::stateAsXml;

struct MidBlock final : juce::AudioPlayHead
{
    juce::Optional<PositionInfo> getPosition() const override
    {
        if (auto run = std::exchange (action, nullptr))
            run();

        return {};
    }

    mutable std::function<void()> action;
};

struct Rig
{
    explicit Rig (const juce::File& folder) : processor (folder)
    {
        processor.setPlayHead (&playHead);
        processor.setRateAndBufferSizeDetails (48000.0, 256);
        processor.prepareToPlay (48000.0, 256);
    }

    ~Rig() { processor.setPlayHead (nullptr); }

    void block (int cc = -1, int value = 0)
    {
        juce::MidiBuffer midi;

        if (cc >= 0)
            midi.addEvent (juce::MidiMessage::controllerEvent (1, cc, value), 0);

        processor.processBlock (buffer, midi);
    }

    float raw (const char* id) { return processor.getValueTreeState().getRawParameterValue (id)->load(); }
    float effective (const char* id) { return processor.getEffectiveValue (polybrisk::params::indexOf (id)); }

    void set (const char* id, float value)
    {
        auto* param = processor.getValueTreeState().getParameter (id);
        param->setValueNotifyingHost (param->convertTo0to1 (value));
    }

    void restore (const juce::MemoryBlock& state) { processor.setStateInformation (state.getData(), static_cast<int> (state.getSize())); }

    MidBlock playHead;
    PolyBriskAudioProcessor processor;
    juce::AudioBuffer<float> buffer { 2, 256 };
};

/** マクロ 1 がカットオフを動かす音色。割り当てた CC とマクロの値を変えて作る。 */
juce::MemoryBlock makeState (const juce::File& folder, int cc, float macroValue)
{
    Rig source (folder);
    source.processor.getPresetManager().loadInit();
    source.processor.getMetaState().setMacroCc (0, cc);
    source.processor.getMetaState().setMapping (0, { ids::filterCutoff, -0.4f, 0.4f, polybrisk::macro::Curve::linear });
    source.set (ids::filterCutoff, 1000.0f);
    source.set (ids::macros[0], macroValue);
    juce::MemoryBlock state;
    source.processor.getStateInformation (state);
    return state;
}

class SoundGenerationTests final : public juce::UnitTest
{
public:
    SoundGenerationTests() : juce::UnitTest ("Sound generation", "state") {}

    void runTest() override
    {
        const TempFolder root;
        const auto before = makeState (root.folder, 20, 50.0f);     // 前の音色: CC 20
        const auto after = makeState (root.folder, 21, 10.0f);      // 次の音色: CC 21、Macro 1 = 10

        beginTest ("A CC handled in the block during which a state is restored does not touch the restored sound");
        {
            Rig rig (root.folder), reference (root.folder);
            rig.restore (before);
            rig.block();
            rig.playHead.action = [&] { rig.restore (after); };
            rig.block (20, 127);
            rig.processor.syncFromAudioThread();
            expectWithinAbsoluteError (rig.raw (ids::macros[0]), 10.0f, 0.001f, "the macro value");

            reference.restore (after);
            expectEquals (stateAsXml (rig.processor), stateAsXml (reference.processor));      // Dirty・割り当ても同じ

            for (int i = 0; i < 200; ++i)
            {
                rig.block();
                reference.block();
            }

            expectWithinAbsoluteError (rig.effective (ids::filterCutoff), reference.effective (ids::filterCutoff), 0.01f);
        }

        beginTest ("The same with a preset loaded during the block; the preset is not marked as edited");
        {
            Rig rig (root.folder), reference (root.folder);
            rig.restore (before);
            rig.block();
            rig.playHead.action = [&] { rig.processor.getPresetManager().load (117); };
            rig.block (20, 127);
            rig.processor.syncFromAudioThread();
            rig.processor.syncFromAudioThread();
            reference.processor.getPresetManager().load (117);
            reference.processor.syncFromAudioThread();

            for (const auto* id : ids::macros)
                expectEquals (rig.raw (id), reference.raw (id));

            expect (! rig.processor.getMetaState().isDirty());
        }

        beginTest ("MIDI Learn finished in the block during which the sound is replaced does not assign its CC to the new sound");
        {
            Rig rig (root.folder);
            rig.restore (before);
            rig.block();
            rig.processor.beginMidiLearn (2);
            rig.playHead.action = [&] { rig.restore (after); };
            rig.block (33, 64);
            rig.processor.syncFromAudioThread();
            expectEquals (rig.processor.getMetaState().getMacro (2).cc, -1);
            expectEquals (rig.processor.getMetaState().getMacro (0).cc, 21);
            rig.block (33, 100);
            rig.processor.syncFromAudioThread();
            expectWithinAbsoluteError (rig.raw (ids::macros[2]), 50.0f, 0.001f, "nothing follows CC 33");
        }

        beginTest ("MIDI Learn started for the new sound is not used up by the block of the old one");
        {
            Rig rig (root.folder);
            rig.restore (before);
            rig.block();
            rig.playHead.action = [&]
            {
                rig.restore (after);
                rig.processor.beginMidiLearn (2);
            };
            rig.block (33, 64);
            rig.processor.syncFromAudioThread();
            expectEquals (rig.processor.getMidiLearnTarget(), 2, "still waiting");
            expectEquals (rig.processor.getMetaState().getMacro (2).cc, -1);

            rig.block (34, 127);
            rig.processor.syncFromAudioThread();
            expectEquals (rig.processor.getMidiLearnTarget(), -1);
            expectEquals (rig.processor.getMetaState().getMacro (2).cc, 34);
            expectWithinAbsoluteError (rig.raw (ids::macros[2]), 100.0f, 0.001f);
        }

        beginTest ("What arrives after the replacement counts: the CC of the new sound, also when the block before was caught in it");
        {
            Rig rig (root.folder);
            rig.restore (before);
            rig.block();
            rig.playHead.action = [&] { rig.restore (after); };
            rig.block (20, 127);
            rig.block (21, 0);                              // 同期 (タイマー) の前に、次の音色の CC を受ける
            rig.processor.syncFromAudioThread();
            expectWithinAbsoluteError (rig.raw (ids::macros[0]), 0.0f, 0.001f);
            rig.block (20, 127);                            // 前の音色の CC は、もう何も動かさない
            rig.processor.syncFromAudioThread();
            expectWithinAbsoluteError (rig.raw (ids::macros[0]), 0.0f, 0.001f);
            expect (rig.processor.getMetaState().isDirty());

            rig.set (ids::macros[0], 70.0f);                // オートメーション・UI は、CC より新しければ優先 (これまでどおり)
            for (int i = 0; i < 200; ++i)
                rig.block();

            Rig reference (root.folder);
            reference.restore (after);
            reference.set (ids::macros[0], 70.0f);
            for (int i = 0; i < 200; ++i)
                reference.block();

            expectWithinAbsoluteError (rig.effective (ids::filterCutoff), reference.effective (ids::filterCutoff), 0.01f);
        }

        beginTest ("MIDI Learn started before the replacement still waits for the next CC afterwards (as before)");
        {
            Rig rig (root.folder);
            rig.restore (before);
            rig.block();
            rig.processor.beginMidiLearn (1);
            rig.restore (after);
            rig.block (35, 64);
            rig.processor.syncFromAudioThread();
            expectEquals (rig.processor.getMetaState().getMacro (1).cc, 35);
        }

        beginTest ("The first block after a replacement uses the new sound's assignments, whatever else is being edited");
        {
            Rig rig (root.folder);
            std::atomic<bool> stop { false };
            std::thread editor ([&]
            {
                for (int i = 0; ! stop.load(); ++i)
                    rig.processor.getMetaState().setGateStep (i % 16, (i % 100) * 0.01f, 0);
            });

            int lost = 0;

            for (int i = 0; i < 2000; ++i)
            {
                const bool first = (i % 2) == 0;
                rig.restore (first ? before : after);
                rig.block (first ? 20 : 21, 127);
                rig.processor.syncFromAudioThread();
                lost += rig.raw (ids::macros[0]) > 99.9f ? 0 : 1;
            }

            stop = true;
            editor.join();
            expectEquals (lost, 0);
        }
    }
};

SoundGenerationTests soundGenerationTests;
} // namespace
