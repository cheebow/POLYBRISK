#include "PluginProcessor.h"
#include "TestHelpers.h"
#include "state/Parameters.h"

#include <atomic>
#include <functional>
#include <map>
#include <thread>
#include <vector>

namespace
{
namespace ids = polybrisk::params::id;
using polybrisk::test::TempFolder;
using polybrisk::test::stateAsXml;

/** ホストの役: パラメーターの通知を記録し、通知の中で任意の処理を行う。 */
struct RecordingHost final : juce::AudioProcessorListener
{
    struct Event { int index; float value; juce::Thread::ThreadID thread; };

    void audioProcessorParameterChanged (juce::AudioProcessor*, int index, float value) override
    {
        {
            const juce::ScopedLock sl (lock);
            events.push_back ({ index, value, juce::Thread::getCurrentThreadId() });
            lastValue[index] = value;
        }

        if (onParameter != nullptr)
            onParameter (index);
    }

    void audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails&) override { ++displayChanges; }
    void audioProcessorParameterChangeGestureBegin (juce::AudioProcessor*, int index) override { gestures.push_back (index + 1); }
    void audioProcessorParameterChangeGestureEnd (juce::AudioProcessor*, int index) override { gestures.push_back (-(index + 1)); }

    std::vector<Event> taken()
    {
        const juce::ScopedLock sl (lock);
        return std::exchange (events, {});
    }

    std::map<int, float> lastValues()
    {
        const juce::ScopedLock sl (lock);
        return lastValue;
    }

    juce::CriticalSection lock;
    std::vector<Event> events;
    std::map<int, float> lastValue;
    std::vector<int> gestures;
    std::atomic<int> displayChanges { 0 };
    std::function<void (int)> onParameter;
};

/** work を別のスレッドで行い、終わるのを最大 timeoutMs だけ待つ。終わったら true。
    終わらなくても、スレッドは joinLater に預けて戻る (待ち合いを、テストの失敗として報告するため)。 */
bool finishesOnAnotherThread (std::function<void()> work, std::vector<std::thread>& joinLater, int timeoutMs = 3000)
{
    auto done = std::make_shared<std::atomic<bool>> (false);
    joinLater.emplace_back ([task = std::move (work), done] { task(); done->store (true); });
    const auto start = juce::Time::getMillisecondCounter();

    while (! done->load() && juce::Time::getMillisecondCounter() - start < static_cast<juce::uint32> (timeoutMs))
        juce::Thread::sleep (1);

    return done->load();
}

void joinAll (std::vector<std::thread>& threads)
{
    for (auto& t : threads)
        t.join();

    threads.clear();
}

juce::MemoryBlock stateOfPreset (const juce::File& root, int presetIndex)
{
    PolyBriskAudioProcessor source (root);
    source.getPresetManager().load (presetIndex);
    juce::MemoryBlock blob;
    source.getStateInformation (blob);

    // 往復で変わらない形にする (復元 → 取得を 2 回)
    for (int i = 0; i < 2; ++i)
    {
        source.setStateInformation (blob.getData(), static_cast<int> (blob.getSize()));
        blob.reset();
        source.getStateInformation (blob);
    }

    return blob;
}

juce::String xmlOf (const juce::MemoryBlock& blob)
{
    const auto xml = juce::AudioProcessor::getXmlFromBinary (blob.getData(), static_cast<int> (blob.getSize()));
    return xml != nullptr ? xml->toString (juce::XmlElement::TextFormat().singleLine()) : juce::String();
}

/** 最後にホストへ渡った値が、パラメーターのいまの値と合っているか (古い通知が、新しい状態のあとに渡っていないか)。 */
int staleNotifications (PolyBriskAudioProcessor& processor, RecordingHost& host)
{
    int stale = 0;
    const auto& parameters = processor.getParameters();

    for (const auto& [index, value] : host.lastValues())
        if (std::abs (parameters[index]->getValue() - value) > 1.0e-5f)
            ++stale;

    return stale;
}

/** 状態のロックを持ったままホストを呼ばないこと、通知が省かれず・順序も変わらないこと (R-1)。 */
class HostNotificationTests final : public juce::UnitTest
{
public:
    HostNotificationTests() : juce::UnitTest ("Host notification", "hostnotify") {}

    void runTest() override
    {
        beginTest ("Loading a preset notifies the host of every parameter, in order, with the same values as before, on the same thread");
        {
            const TempFolder root;
            PolyBriskAudioProcessor processor (root.folder);
            RecordingHost host;
            processor.addListener (&host);
            processor.getPresetManager().load (9);
            host.taken();

            processor.getPresetManager().load (40);
            const auto events = host.taken();
            const auto& parameters = processor.getParameters();
            const auto definitions = polybrisk::params::all();

            expectEquals (static_cast<int> (events.size()), static_cast<int> (definitions.size()));

            for (size_t i = 0; i < events.size() && i < definitions.size(); ++i)
            {
                auto* parameter = processor.getValueTreeState().getParameter (definitions[i].id);
                expectEquals (events[i].index, parameter->getParameterIndex());
                expectWithinAbsoluteError (events[i].value, parameters[events[i].index]->getValue(), 1.0e-6f);
                expect (events[i].thread == juce::Thread::getCurrentThreadId());
            }

            // 通常の編集とジェスチャーは、その場でそのまま渡る
            auto* cutoff = processor.getValueTreeState().getParameter (ids::filterCutoff);
            cutoff->beginChangeGesture();
            cutoff->setValueNotifyingHost (0.25f);
            cutoff->endChangeGesture();
            const auto edit = host.taken();
            expect (edit.size() == 1 && edit[0].index == cutoff->getParameterIndex() && juce::exactlyEqual (edit[0].value, 0.25f));
            expect (host.gestures == std::vector<int> { cutoff->getParameterIndex() + 1, -(cutoff->getParameterIndex() + 1) });

            processor.updateHostDisplay();
            expectEquals (host.displayChanges.load(), 1);

            // 外したリスナーには渡らない
            processor.removeListener (&host);
            processor.getPresetManager().load (3);
            expect (host.taken().empty());
        }

        beginTest ("A host that waits, inside a parameter notification, for getStateInformation on another thread: nothing waits for anything");
        {
            const TempFolder root;
            const auto stateOf40 = stateOfPreset (root.folder, 40);

            // きっかけ: プリセットの読み込みと、状態の復元 (どちらも、このスレッドで)
            for (const bool byPresetLoad : { true, false })
            {
                PolyBriskAudioProcessor processor (root.folder);
                processor.getPresetManager().load (9);
                RecordingHost host;
                processor.addListener (&host);
                std::vector<std::thread> threads;
                std::atomic<int> waits { 0 }, finished { 0 };
                juce::StringArray seen;
                juce::CriticalSection seenLock;

                // 通知のたびに (最初の 5 回)、別のスレッドの状態の取得が終わるのを待つ
                host.onParameter = [&] (int)
                {
                    if (waits.fetch_add (1) >= 5)
                        return;

                    finished += finishesOnAnotherThread ([&]
                    {
                        const auto xml = stateAsXml (processor);
                        const juce::ScopedLock sl (seenLock);
                        seen.add (xml);
                    }, threads) ? 1 : 0;
                };

                if (byPresetLoad)
                    expect (processor.getPresetManager().load (40).wasOk());
                else
                    processor.setStateInformation (stateOf40.getData(), static_cast<int> (stateOf40.getSize()));

                host.onParameter = nullptr;
                joinAll (threads);
                expectEquals (finished.load(), 5, "getStateInformation on another thread did not finish while the host was being notified");

                // 通知の最中に読んだ状態は、入れ替えたあとの音色そのもの (混ざっていない)
                const auto whole = stateAsXml (processor);
                for (const auto& xml : seen)
                    expectEquals (xml, whole);

                processor.removeListener (&host);
            }
        }

        beginTest ("...and for setStateInformation on another thread: it finishes, its state wins, and no older notification follows it");
        {
            const TempFolder root;
            const auto stateB = stateOfPreset (root.folder, 117);
            PolyBriskAudioProcessor processor (root.folder);
            processor.getPresetManager().load (9);
            RecordingHost host;
            processor.addListener (&host);
            std::vector<std::thread> threads;
            std::atomic<bool> used { false }, finished { false };
            const auto mainThread = juce::Thread::getCurrentThreadId();

            host.onParameter = [&] (int)
            {
                if (juce::Thread::getCurrentThreadId() != mainThread || used.exchange (true))
                    return;

                finished = finishesOnAnotherThread ([&] { processor.setStateInformation (stateB.getData(), static_cast<int> (stateB.getSize())); }, threads);
            };

            expect (processor.getPresetManager().load (40).wasOk());
            host.onParameter = nullptr;
            joinAll (threads);
            expect (finished.load(), "setStateInformation on another thread did not finish while the host was being notified");

            // あとから確定した状態 (B) が残る。読み込みの残りの通知は、B のあとには渡らない
            juce::MemoryBlock now;
            processor.getStateInformation (now);
            expectEquals (xmlOf (now), xmlOf (stateB));
            expectEquals (staleNotifications (processor, host), 0);

            int fromMainThread = 0;
            for (const auto& e : host.taken())
                fromMainThread += e.thread == mainThread ? 1 : 0;

            expectEquals (fromMainThread, 1, "the preset load kept notifying after a newer state had replaced it");
            processor.removeListener (&host);
        }

        beginTest ("A host that calls back into the state on the same thread, inside a notification");
        {
            const TempFolder root;
            const auto stateB = stateOfPreset (root.folder, 117);

            // 取得: 読めるのは、読み込んだ音色そのもの (適用の途中の、混ざった状態ではない)
            {
                PolyBriskAudioProcessor processor (root.folder);
                processor.getPresetManager().load (9);
                RecordingHost host;
                processor.addListener (&host);
                juce::StringArray seen;
                host.onParameter = [&] (int) { if (seen.size() < 8) seen.add (stateAsXml (processor)); };
                expect (processor.getPresetManager().load (40).wasOk());
                host.onParameter = nullptr;
                expectEquals (seen.size(), 8);

                const auto whole = stateAsXml (processor);
                for (const auto& xml : seen)
                    expectEquals (xml, whole);

                processor.removeListener (&host);
            }

            // 復元: 入れ子の復元が終わると、その状態が残る。外側の読み込みは、残りを通知しない
            {
                PolyBriskAudioProcessor processor (root.folder);
                processor.getPresetManager().load (9);
                RecordingHost host;
                processor.addListener (&host);
                int calls = 0;
                host.onParameter = [&] (int)
                {
                    if (++calls == 3)
                        processor.setStateInformation (stateB.getData(), static_cast<int> (stateB.getSize()));
                };
                expect (processor.getPresetManager().load (40).wasOk());
                host.onParameter = nullptr;

                juce::MemoryBlock now;
                processor.getStateInformation (now);
                expectEquals (xmlOf (now), xmlOf (stateB));
                expectEquals (staleNotifications (processor, host), 0);

                // 3 回 (外側) + 全パラメーター (入れ子の復元)。外側の残りは渡らない
                expectEquals (static_cast<int> (host.taken().size()), 3 + static_cast<int> (polybrisk::params::all().size()));
                processor.removeListener (&host);
            }

            // 状態の復元の通知の中からの、入れ子の取得と復元
            {
                PolyBriskAudioProcessor processor (root.folder);
                const auto stateA = stateOfPreset (root.folder, 40);
                RecordingHost host;
                processor.addListener (&host);
                int calls = 0;
                juce::String seen;
                host.onParameter = [&] (int)
                {
                    if (++calls == 1)
                        seen = stateAsXml (processor);
                    else if (calls == 2)
                        processor.setStateInformation (stateB.getData(), static_cast<int> (stateB.getSize()));
                };
                processor.setStateInformation (stateA.getData(), static_cast<int> (stateA.getSize()));
                host.onParameter = nullptr;
                expectEquals (seen, xmlOf (stateA));

                juce::MemoryBlock now;
                processor.getStateInformation (now);
                expectEquals (xmlOf (now), xmlOf (stateB));
                expectEquals (staleNotifications (processor, host), 0);
                processor.removeListener (&host);
            }
        }

        beginTest ("A macro moved by MIDI CC: the host is notified outside the lock, and a state restored meanwhile is not overwritten");
        {
            const TempFolder root;
            const auto stateB = stateOfPreset (root.folder, 117);
            PolyBriskAudioProcessor processor (root.folder);
            processor.getPresetManager().load (9);
            processor.getMetaState().setMacroCc (0, 21);
            processor.setRateAndBufferSizeDetails (48000.0, 128);
            processor.prepareToPlay (48000.0, 128);
            juce::AudioBuffer<float> buffer (2, 128);
            juce::MidiBuffer midi;
            processor.processBlock (buffer, midi);      // 割当を取り込む

            RecordingHost host;
            processor.addListener (&host);
            std::vector<std::thread> threads;
            auto* macro = processor.getValueTreeState().getParameter (ids::macros[0]);

            // 1. 通知の中で、別スレッドの取得を待つ
            std::atomic<bool> readFinished { false };
            host.onParameter = [&] (int) { readFinished = finishesOnAnotherThread ([&] { stateAsXml (processor); }, threads); };
            expect (host.taken().empty());
            midi.addEvent (juce::MidiMessage::controllerEvent (1, 21, 100), 0);
            processor.processBlock (buffer, midi);
            midi.clear();
            processor.syncFromAudioThread();
            joinAll (threads);
            expect (readFinished.load(), "getStateInformation on another thread did not finish while the macro was being notified");
            expectWithinAbsoluteError (macro->getValue(), 100.0f / 127.0f, 1.0e-4f);
            const auto first = host.taken();
            expect (first.size() == 1 && first[0].index == macro->getParameterIndex());

            // 2. 通知の中で、別スレッドの復元を待つ: 復元した状態が残り、マクロは復元した値のまま
            std::atomic<bool> restoreFinished { false }, restoreStarted { false };
            host.onParameter = [&] (int index)
            {
                // 1 回だけ (復元した側のスレッドからの通知では、何もしない)
                if (index == macro->getParameterIndex() && ! restoreStarted.exchange (true))
                    restoreFinished = finishesOnAnotherThread ([&] { processor.setStateInformation (stateB.getData(), static_cast<int> (stateB.getSize())); }, threads);
            };
            midi.addEvent (juce::MidiMessage::controllerEvent (1, 21, 10), 0);
            processor.processBlock (buffer, midi);
            midi.clear();
            processor.syncFromAudioThread();
            host.onParameter = nullptr;
            joinAll (threads);
            expect (restoreFinished.load(), "setStateInformation on another thread did not finish while the macro was being notified");

            processor.processBlock (buffer, midi);
            processor.syncFromAudioThread();        // 復元の前の CC の結果は、もう残っていない
            juce::MemoryBlock now;
            processor.getStateInformation (now);
            expectEquals (xmlOf (now), xmlOf (stateB));
            expectEquals (staleNotifications (processor, host), 0);
            processor.removeListener (&host);
        }

        beginTest ("Preset switching, state saving and restoring, and CC macros, all at once: whole sounds only, and the host ends up with the current values");
        {
            const TempFolder root;
            PolyBriskAudioProcessor processor (root.folder);
            std::vector<juce::MemoryBlock> blobs { stateOfPreset (root.folder, 0), stateOfPreset (root.folder, 40), stateOfPreset (root.folder, 117) };
            RecordingHost host;
            processor.addListener (&host);

            // 読み込む音色 (プリセットの切り替え側) の、往復で変わらない形も、許される状態に入れる
            juce::StringArray whole;
            for (const auto& blob : blobs)
                whole.add (xmlOf (blob));

            for (const int index : { 5, 60 })
            {
                processor.getPresetManager().load (index);
                whole.add (stateAsXml (processor));
            }

            processor.setRateAndBufferSizeDetails (48000.0, 64);
            processor.prepareToPlay (48000.0, 64);
            std::atomic<bool> stop { false };
            std::atomic<int> mixtures { 0 }, reads { 0 };
            juce::String firstMixture;
            juce::CriticalSection mixtureLock;

            std::thread restorer ([&]
            {
                juce::Random random (11);
                while (! stop.load())
                {
                    const auto& blob = blobs[static_cast<size_t> (random.nextInt (3))];
                    processor.setStateInformation (blob.getData(), static_cast<int> (blob.getSize()));
                }
            });

            const auto reader = [&]
            {
                while (! stop.load())
                {
                    const auto xml = stateAsXml (processor);
                    ++reads;

                    if (! whole.contains (xml))
                    {
                        ++mixtures;
                        const juce::ScopedLock sl (mixtureLock);
                        if (firstMixture.isEmpty())
                            firstMixture = xml;
                    }
                }
            };

            std::thread readerA (reader), readerB (reader);

            std::thread audio ([&]
            {
                juce::AudioBuffer<float> buffer (2, 64);
                juce::MidiBuffer midi;
                while (! stop.load())
                {
                    midi.clear();
                    processor.processBlock (buffer, midi);
                }
            });

            // メッセージスレッドの役: プリセットの切り替えと、タイマーの処理
            const auto start = juce::Time::getMillisecondCounter();
            int switches = 0;

            while (juce::Time::getMillisecondCounter() - start < 1500)
            {
                processor.getPresetManager().load (switches++ % 2 == 0 ? 5 : 60);
                processor.syncFromAudioThread();
            }

            stop = true;
            restorer.join(); readerA.join(); readerB.join(); audio.join();

            expect (reads.load() > 20 && switches > 20, "too little happened to mean anything");
            expectEquals (mixtures.load(), 0, "a state that is none of the whole sounds: " + firstMixture.substring (0, 300));

            // 落ち着いたあと: 最後に確定した状態を、ホストが知っている
            processor.setStateInformation (blobs[1].getData(), static_cast<int> (blobs[1].getSize()));
            processor.syncFromAudioThread();
            juce::MemoryBlock now;
            processor.getStateInformation (now);
            expectEquals (xmlOf (now), xmlOf (blobs[1]));
            expectEquals (staleNotifications (processor, host), 0);
            processor.removeListener (&host);
        }

        beginTest ("CC macros while states are restored from another thread: the last restored state is what remains");
        {
            const TempFolder root;
            PolyBriskAudioProcessor processor (root.folder);
            std::vector<juce::MemoryBlock> blobs { stateOfPreset (root.folder, 40), stateOfPreset (root.folder, 117) };
            processor.getPresetManager().load (9);
            processor.getMetaState().setMacroCc (0, 21);
            processor.setRateAndBufferSizeDetails (48000.0, 64);
            processor.prepareToPlay (48000.0, 64);
            RecordingHost host;
            processor.addListener (&host);
            std::atomic<bool> stop { false };

            std::thread restorer ([&]
            {
                int n = 0;
                while (! stop.load())
                {
                    const auto& blob = blobs[static_cast<size_t> (n++ % 2)];
                    processor.setStateInformation (blob.getData(), static_cast<int> (blob.getSize()));
                    juce::MemoryBlock read;
                    processor.getStateInformation (read);
                }
            });

            juce::AudioBuffer<float> buffer (2, 64);
            juce::MidiBuffer midi;

            for (int i = 0; i < 4000; ++i)
            {
                midi.clear();
                midi.addEvent (juce::MidiMessage::controllerEvent (1, 21, i % 128), 0);
                processor.processBlock (buffer, midi);
                processor.syncFromAudioThread();
            }

            stop = true;
            restorer.join();

            // 最後の復元のあとは、CC を送らない: 復元の前に受けた値が、あとから適用されないこと
            processor.setStateInformation (blobs[0].getData(), static_cast<int> (blobs[0].getSize()));
            midi.clear();
            processor.processBlock (buffer, midi);
            processor.syncFromAudioThread();
            juce::MemoryBlock now;
            processor.getStateInformation (now);
            expectEquals (xmlOf (now), xmlOf (blobs[0]));
            expectEquals (staleNotifications (processor, host), 0);
            processor.removeListener (&host);
        }
    }
};

HostNotificationTests hostNotificationTests;
} // namespace
