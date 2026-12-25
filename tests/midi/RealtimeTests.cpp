#include "PluginProcessor.h"
#include "TestHelpers.h"
#include "state/Parameters.h"

#include <atomic>
#include <cstdlib>
#include <new>
#include <thread>

// 見張るスレッドの識別と、境界をそろえた確保は、OS の呼び出し (POSIX: pthread と posix_memalign。Windows: スレッドの番号と
// _aligned_malloc。M11.1-4b)。数え方と期待値は同じ
#if JUCE_WINDOWS
 #include <malloc.h>
 extern "C" __declspec (dllimport) unsigned long __stdcall GetCurrentThreadId();
#else
 #include <pthread.h>
#endif

// ---------------------------------------------------------------------------
// このスレッドが `watching` のあいだにヒープへ対して行ったことを数える。
//
// 網は 2 つ。どちらか片方だけでは穴がある:
//  - operator new を、テストプログラム全体で置き換える。サニタイザーの下でも働くが、直接呼ばれた malloc は見えない
//    (juce::MidiMessage は長いメッセージでそうする。juce::HeapBlock や realloc はどこでもそうする)。
//  - macOS は、既定のアロケーターの malloc / calloc / realloc / free のたびに `malloc_logger` を呼ぶ。だれが呼んでも
//    見える (解放も含む)。ただし AddressSanitizer / ThreadSanitizer は自前のアロケーターを持ち、これを呼ばない。
//    最初のテストが、どちらの状況かを調べて報告する (見えないまま合格にしない)。
//
// どちらでも見えないもの: ロック、システムコール、直接のメモリーマップ。
// ---------------------------------------------------------------------------
#if JUCE_MAC
extern "C" void (*malloc_logger) (uint32_t type, uintptr_t arg1, uintptr_t arg2, uintptr_t arg3, uintptr_t result, uint32_t numHotFramesToSkip);
#endif

namespace
{
// 見張るスレッドは、atomic に入れた pthread_t と pthread_self() で比べる。thread_local は使わない: フックはプロセスの全スレッドで
// 呼ばれ、スレッドが thread_local に初めて触れると、それ自体が確保することがあり、フックの中で再帰する (SONOVEIL の同じ形の
// テストが CI で 1 回 bus error で止まった。Kit 段階 6H-1。CheebowAudioKit の AllocationWatch と同じ方式)。
#if JUCE_WINDOWS
using WatchedThreadId = unsigned long;
WatchedThreadId thisThreadId() noexcept                                 { return GetCurrentThreadId(); }
bool sameThread (WatchedThreadId a, WatchedThreadId b) noexcept         { return a == b; }
#else
using WatchedThreadId = pthread_t;
WatchedThreadId thisThreadId() noexcept                                 { return pthread_self(); }
bool sameThread (WatchedThreadId a, WatchedThreadId b) noexcept         { return pthread_equal (a, b) != 0; }
#endif

static_assert (std::atomic<WatchedThreadId>::is_always_lock_free, "the watched thread must be read without a lock");
std::atomic<bool> watchActive { false };
std::atomic<WatchedThreadId> watchedThread {};

bool watchingThisThread() noexcept
{
    return watchActive.load (std::memory_order_relaxed) && sameThread (watchedThread.load (std::memory_order_relaxed), thisThreadId());
}
std::atomic<int> watchedAllocations { 0 };

void* allocate (std::size_t size)
{
    if (watchingThisThread())
        ++watchedAllocations;

    if (void* memory = std::malloc (size > 0 ? size : 1))
        return memory;

    throw std::bad_alloc();
}

void* allocateAligned (std::size_t size, std::align_val_t alignment)
{
    if (watchingThisThread())
        ++watchedAllocations;

   #if JUCE_WINDOWS
    // _aligned_malloc で確保したものは、_aligned_free で返す (下の、境界つきの operator delete)
    if (void* memory = _aligned_malloc (size > 0 ? size : 1, std::max (sizeof (void*), static_cast<std::size_t> (alignment))))
        return memory;

    throw std::bad_alloc();
   #else
    void* memory = nullptr;

    if (posix_memalign (&memory, std::max (sizeof (void*), static_cast<std::size_t> (alignment)), size > 0 ? size : 1) != 0)
        throw std::bad_alloc();

    return memory;
   #endif
}

void freeAligned (void* memory) noexcept
{
   #if JUCE_WINDOWS
    _aligned_free (memory);
   #else
    std::free (memory);
   #endif
}

#if JUCE_MAC
void countHeapEvent (uint32_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uint32_t)
{
    if (watchingThisThread())
        ++watchedAllocations;
}
#endif

/** これが生きているあいだ、このスレッドがヒープに対して行うことをすべて数える。 */
struct AllocationWatch
{
    AllocationWatch()
    {
        watchedThread.store (thisThreadId(), std::memory_order_relaxed);
        watchedAllocations = 0;

       #if JUCE_MAC
        previous = malloc_logger;
        malloc_logger = countHeapEvent;
       #endif

        watchActive.store (true, std::memory_order_relaxed);
    }

    ~AllocationWatch()
    {
        watchActive.store (false, std::memory_order_relaxed);

       #if JUCE_MAC
        malloc_logger = previous;
       #endif
    }

    static int count() { return watchedAllocations.load(); }

   #if JUCE_MAC
    void (*previous) (uint32_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uint32_t) = nullptr;
   #endif
};

/** operator new を通らない、直接の malloc と free が見えるか。 */
bool seesDirectHeapCalls()
{
    const AllocationWatch watch;
    void* volatile direct = std::malloc (64);
    std::free (direct);
    return AllocationWatch::count() >= 2;
}
} // namespace

void* operator new (std::size_t size)                                   { return allocate (size); }
void* operator new[] (std::size_t size)                                 { return allocate (size); }
void* operator new (std::size_t size, std::align_val_t alignment)       { return allocateAligned (size, alignment); }
void* operator new[] (std::size_t size, std::align_val_t alignment)     { return allocateAligned (size, alignment); }
void operator delete (void* memory) noexcept                            { std::free (memory); }
void operator delete[] (void* memory) noexcept                          { std::free (memory); }
void operator delete (void* memory, std::size_t) noexcept               { std::free (memory); }
void operator delete[] (void* memory, std::size_t) noexcept             { std::free (memory); }
void operator delete (void* memory, std::align_val_t) noexcept          { freeAligned (memory); }
void operator delete[] (void* memory, std::align_val_t) noexcept        { freeAligned (memory); }
void operator delete (void* memory, std::size_t, std::align_val_t) noexcept    { freeAligned (memory); }
void operator delete[] (void* memory, std::size_t, std::align_val_t) noexcept  { freeAligned (memory); }

namespace
{
namespace ids = polybrisk::params::id;
using polybrisk::test::TempFolder;

std::unique_ptr<PolyBriskAudioProcessor> makeProcessor (const juce::File& root, bool standalone)
{
    // ラッパーの種類は生成時に決まる。Standalone だけが画面内鍵盤を持つ
    juce::AudioProcessor::setTypeOfNextNewPlugin (standalone ? juce::AudioProcessor::wrapperType_Standalone
                                                             : juce::AudioProcessor::wrapperType_VST3);
    auto processor = std::make_unique<PolyBriskAudioProcessor> (root);
    juce::AudioProcessor::setTypeOfNextNewPlugin (juce::AudioProcessor::wrapperType_Undefined);
    return processor;
}

void setValue (PolyBriskAudioProcessor& processor, const char* parameterId, float realValue)
{
    auto* param = processor.getValueTreeState().getParameter (parameterId);
    param->setValueNotifyingHost (param->convertTo0to1 (realValue));
}

juce::MidiMessage longSysEx (int size)
{
    std::vector<juce::uint8> data (static_cast<size_t> (size), 0x55);
    return juce::MidiMessage::createSysExMessage (data.data(), size);
}

bool identical (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
{
    if (a.getNumSamples() != b.getNumSamples())
        return false;

    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < a.getNumSamples(); ++i)
            if (! juce::exactlyEqual (a.getSample (ch, i), b.getSample (ch, i)))
                return false;

    return true;
}

/** オーディオスレッドの処理が、待たず・確保せずに行われること (LEGACY-001、オーディオ処理)。 */
class RealtimeTests final : public juce::UnitTest
{
public:
    RealtimeTests() : juce::UnitTest ("Realtime", "realtime") {}

    void runTest() override
    {
        const bool seesMalloc = seesDirectHeapCalls();

        beginTest ("The heap watch sees what it is meant to see");
        {
            {
                const AllocationWatch watch;
                int* volatile p = new int (1);      // volatile: 最適化で確保ごと消されないようにする
                delete p;
                expect (AllocationWatch::count() >= 1, "operator new is not being counted");
            }

            if (seesMalloc)
            {
                // 対照: 長い SysEx を juce::MidiMessage にすると、malloc が呼ばれる。それが見えること
                juce::MidiBuffer midi;
                midi.addEvent (longSysEx (4096), 0);
                const AllocationWatch watch;
                for (const auto metadata : midi)
                    juce::ignoreUnused (metadata.getMessage().getRawDataSize());
                expect (AllocationWatch::count() >= 2, "a long juce::MidiMessage should have used the heap");
            }
            else
            {
                logMessage ("NOTE: direct malloc/free is NOT visible here (sanitizer allocator?). Only operator new is counted in this run; "
                            "the zero-heap results below are weaker than in a normal Release build.");
            }
        }

        beginTest ("processBlock does not touch the heap: notes, controllers, long SysEx, every block size, both kinds of wrapper");
        {
            const TempFolder root;

            for (const bool standalone : { false, true })
            {
                auto owned = makeProcessor (root.folder, standalone);
                auto& processor = *owned;
                expect (processor.hasOnScreenKeyboard() == standalone);
                processor.getPresetManager().load (0);

                // 申告は 64 サンプル。実際には 1〜8192 サンプルのブロックを渡す (申告より大きいブロックを含む)
                processor.setRateAndBufferSizeDetails (48000.0, 64);
                processor.prepareToPlay (48000.0, 64);

                const std::vector<int> blockSizes { 64, 1, 8192, 3, 4096, 64, 0, 512, 1, 2048, 37, 8192 };
                juce::AudioBuffer<float> buffer (2, 8192);
                std::vector<juce::MidiBuffer> midi (blockSizes.size());

                for (size_t i = 0; i < blockSizes.size(); ++i)
                {
                    const int n = blockSizes[i];
                    const int last = std::max (0, n - 1);
                    midi[i].ensureSize (1 << 18);
                    midi[i].addEvent (longSysEx (i % 2 == 0 ? 2048 : 65536), 0);
                    midi[i].addEvent (juce::MidiMessage::noteOn (1, 48 + static_cast<int> (i), 0.8f), 0);
                    midi[i].addEvent (longSysEx (300), last / 2);
                    midi[i].addEvent (juce::MidiMessage::controllerEvent (1, 1, 64), last / 2);
                    midi[i].addEvent (juce::MidiMessage::pitchWheel (1, 9000), last / 2);
                    midi[i].addEvent (juce::MidiMessage::channelPressureChange (1, 50), last);
                    midi[i].addEvent (juce::MidiMessage::noteOff (1, 48 + static_cast<int> (i)), last);
                    midi[i].addEvent (longSysEx (2048), last);
                }

                // 画面内鍵盤のノート (Standalone でだけ意味を持つ)。メッセージスレッド側なので、数える区間の外で行う
                for (int note = 60; note < 72; ++note)
                    processor.getKeyboardState().noteOn (1, note, 0.9f);

                int heapEvents = 0;
                float peak = 0.0f;

                for (int pass = 0; pass < 3; ++pass)
                {
                    for (size_t i = 0; i < blockSizes.size(); ++i)
                    {
                        juce::AudioBuffer<float> view (buffer.getArrayOfWritePointers(), 2, blockSizes[i]);
                        const int eventsBefore = midi[i].getNumEvents();

                        {
                            const AllocationWatch watch;
                            processor.processBlock (view, midi[i]);
                            heapEvents += AllocationWatch::count();
                        }

                        expectEquals (midi[i].getNumEvents(), eventsBefore);    // ホストの MIDI バッファには何も足さない
                        peak = std::max (peak, view.getMagnitude (0, blockSizes[i]));
                        expect (polybrisk::test::allFinite (view));
                    }

                    // 次の周の前に、画面内鍵盤を離して押し直す
                    for (int note = 60; note < 72; ++note)
                    {
                        processor.getKeyboardState().noteOff (1, note, 0.0f);
                        processor.getKeyboardState().noteOn (1, note, 0.7f);
                    }

                    processor.syncFromAudioThread();
                }

                expectEquals (heapEvents, 0, standalone ? "Standalone" : "plugin wrapper");
                expect (peak > 0.01f);
            }
        }

        beginTest ("Mod Matrix: a full table of routes (voice, FX and macro destinations) does not touch the heap in processBlock");
        {
            namespace mod = polybrisk::mod;
            const TempFolder root;
            auto owned = makeProcessor (root.folder, false);
            auto& processor = *owned;
            processor.getPresetManager().load (0);
            auto& meta = processor.getMetaState();

            // ソースと行き先をひと通り: 16 ルート
            for (int i = 0; i < mod::maxRoutes; ++i)
                meta.addModRoute ({ static_cast<mod::Source> (1 + i % (mod::numSources - 1)), static_cast<mod::Dest> (1 + (i * 11) % (mod::numDests - 1)),
                                    i % 2 == 0 ? 0.4f : -0.3f, i % 3 == 0, true });

            processor.setRateAndBufferSizeDetails (48000.0, 256);
            processor.prepareToPlay (48000.0, 256);
            juce::AudioBuffer<float> buffer (2, 2048);
            juce::MidiBuffer notes, wheel, empty;
            notes.addEvent (juce::MidiMessage::noteOn (1, 50, 0.9f), 0);
            notes.addEvent (juce::MidiMessage::noteOn (1, 62, 0.4f), 5);
            wheel.addEvent (juce::MidiMessage::controllerEvent (1, 1, 100), 3);
            wheel.addEvent (juce::MidiMessage::channelPressureChange (1, 90), 9);
            int heapEvents = 0;
            float peak = 0.0f;

            for (int pass = 0; pass < 40; ++pass)
            {
                // ルートの編集 (メッセージスレッド側) は、数える区間の外
                if (pass == 20)
                    meta.setModRoute (3, { mod::Source::lfo2, mod::Dest::delayMix, 0.5f, true, true });

                for (const int n : { 256, 2048, 1, 37 })
                {
                    juce::AudioBuffer<float> view (buffer.getArrayOfWritePointers(), 2, n);
                    auto& midi = pass == 0 && n == 256 ? notes : (pass % 7 == 3 && n == 37 ? wheel : empty);
                    const AllocationWatch watch;
                    processor.processBlock (view, midi);
                    heapEvents += AllocationWatch::count();
                    peak = std::max (peak, view.getMagnitude (0, n));
                }
            }

            expectEquals (heapEvents, 0);
            expect (peak > 0.01f);
        }

        beginTest ("Every factory preset: no heap use in processBlock, also right after the preset is loaded");
        {
            const TempFolder root;
            auto owned = makeProcessor (root.folder, true);
            auto& processor = *owned;
            processor.setRateAndBufferSizeDetails (48000.0, 256);
            processor.prepareToPlay (48000.0, 256);

            juce::AudioBuffer<float> buffer (2, 1024);
            juce::MidiBuffer notes, empty, sysEx;
            notes.addEvent (juce::MidiMessage::noteOn (1, 57, 0.8f), 0);
            notes.addEvent (juce::MidiMessage::noteOn (1, 64, 0.8f), 3);
            sysEx.addEvent (longSysEx (8192), 10);
            sysEx.addEvent (juce::MidiMessage::allNotesOff (1), 20);
            int heapEvents = 0;

            for (int index = 0; index < processor.getPresetManager().getNumPresets(); ++index)
            {
                processor.getPresetManager().load (index);

                for (const int n : { 256, 1024, 17 })
                {
                    juce::AudioBuffer<float> view (buffer.getArrayOfWritePointers(), 2, n);
                    const AllocationWatch watch;
                    processor.processBlock (view, notes);
                    processor.processBlock (view, empty);
                    processor.processBlock (view, sysEx);
                    heapEvents += AllocationWatch::count();
                }
            }

            expectEquals (heapEvents, 0);
        }

        beginTest ("The block after a silent preset switch or state restore (the one that restarts the smoothing, D-082): no heap use");
        {
            const TempFolder root;
            auto owned = makeProcessor (root.folder, false);
            auto& processor = *owned;
            processor.setRateAndBufferSizeDetails (48000.0, 256);
            processor.prepareToPlay (48000.0, 256);

            juce::AudioBuffer<float> buffer (2, 256);
            juce::MidiBuffer notes, empty, silence;
            notes.addEvent (juce::MidiMessage::noteOn (1, 57, 0.8f), 0);
            silence.addEvent (juce::MidiMessage::allSoundOff (1), 0);
            int heapEvents = 0, restarts = 0;
            float loudest = 0.0f;

            // 何も鳴っておらず、FX の尾も消えた状態にする (Delay のある音色は、無音が 3 秒続くまで待つ)。確保の計測の外
            const auto becomeIdle = [&]
            {
                processor.processBlock (buffer, silence);

                // 完全な 0 が 1 秒続けば、FX も止まっている。長い残響のために、最大 60 秒ぶん待つ
                int silentBlocks = 0;

                for (int i = 0; i < 11250 && silentBlocks < 190; ++i)
                {
                    processor.processBlock (buffer, empty);
                    silentBlocks = buffer.getMagnitude (0, 256) <= 0.0f && buffer.getMagnitude (1, 0, 256) <= 0.0f ? silentBlocks + 1 : 0;
                }

                return silentBlocks >= 190;
            };

            for (int index = 0; index < processor.getPresetManager().getNumPresets(); index += 3)
            {
                for (const bool restore : { false, true })
                {
                    juce::MemoryBlock state;
                    processor.getStateInformation (state);
                    restarts += becomeIdle() ? 1 : 0;

                    // 無音のまま入れ替える → 次のブロックが始め直しを行う (同じブロックで発音もする)
                    if (restore)
                        processor.setStateInformation (state.getData(), static_cast<int> (state.getSize()));
                    else
                        processor.getPresetManager().load (index);

                    {
                        const AllocationWatch watch;
                        processor.processBlock (buffer, notes);
                        processor.processBlock (buffer, empty);
                        heapEvents += AllocationWatch::count();
                    }

                    loudest = std::max (loudest, buffer.getMagnitude (0, 256));
                }
            }

            logMessage ("switches made in complete silence (the restart ran): " + juce::String (restarts) + " of 86");
            expect (restarts >= 80, "the engine was rarely silent before the switches, so the restart was not exercised");
            expectEquals (heapEvents, 0);
            expect (loudest > 0.001f);
        }

        beginTest ("Long SysEx between the notes changes nothing: same samples, same positions, same order");
        {
            const TempFolder root;
            std::vector<polybrisk::test::TimedMidi> plain {
                { 100, juce::MidiMessage::noteOn (1, 57, 0.8f) }, { 100, juce::MidiMessage::noteOn (1, 64, 0.6f) },
                { 4000, juce::MidiMessage::pitchWheel (1, 12000) }, { 9000, juce::MidiMessage::noteOff (1, 57) },
                { 9000, juce::MidiMessage::noteOn (1, 57, 1.0f) },          // 同じ位置の Off → On は、この順で処理される
                { 14000, juce::MidiMessage::controllerEvent (1, 123, 0) } };

            auto withSysEx = plain;
            for (const int position : { 0, 100, 100, 4000, 8999, 9000, 9000, 14000, 20000 })
                withSysEx.push_back ({ position, longSysEx (position % 2 == 0 ? 4096 : 200) });

            std::stable_sort (withSysEx.begin(), withSysEx.end(), [] (const auto& a, const auto& b) { return a.samplePosition < b.samplePosition; });

            for (const bool standalone : { false, true })
            {
                auto a = makeProcessor (root.folder, standalone), b = makeProcessor (root.folder, standalone);
                a->getPresetManager().load (5);
                b->getPresetManager().load (5);
                const auto expected = polybrisk::test::renderProcessor (*a, 48000.0, { 1, 37, 512, 3, 64, 2048, 129 }, 24000, plain, 128.0);
                const auto actual = polybrisk::test::renderProcessor (*b, 48000.0, { 1, 37, 512, 3, 64, 2048, 129 }, 24000, withSysEx, 128.0);

                expect (polybrisk::test::peakLevel (expected) > 0.01f);
                expectEquals (polybrisk::test::peakLevel (expected, 0, 100), 0.0f);     // 最初のノートは 100 サンプル目から
                expect (identical (expected, actual), standalone ? "Standalone" : "plugin wrapper");
            }
        }

        beginTest ("Plugin wrappers and the Standalone give the same sound for the same MIDI (the keyboard display is not in the audio path)");
        {
            const TempFolder root;
            const std::vector<polybrisk::test::TimedMidi> events {
                { 0, juce::MidiMessage::noteOn (1, 57, 0.8f) }, { 0, juce::MidiMessage::noteOn (3, 64, 0.6f) }, { 6000, juce::MidiMessage::noteOff (1, 57) },
                { 6000, juce::MidiMessage::noteOn (1, 60, 0.9f) }, { 12000, juce::MidiMessage::allNotesOff (1) }, { 12000, juce::MidiMessage::allNotesOff (3) } };

            auto plugin = makeProcessor (root.folder, false), standalone = makeProcessor (root.folder, true);
            plugin->getPresetManager().load (2);
            standalone->getPresetManager().load (2);
            expect (identical (polybrisk::test::renderProcessor (*plugin, 48000.0, { 256 }, 24000, events, 128.0),
                               polybrisk::test::renderProcessor (*standalone, 48000.0, { 256 }, 24000, events, 128.0)));
        }

        beginTest ("On-screen keyboard (Standalone): notes played on screen sound; notes from MIDI light the keys and are not played twice");
        {
            const TempFolder root;
            auto owned = makeProcessor (root.folder, true);
            auto& processor = *owned;
            setValue (processor, ids::ampAttack, 1.0f);
            setValue (processor, ids::ampRelease, 10.0f);
            processor.setRateAndBufferSizeDetails (48000.0, 256);
            processor.prepareToPlay (48000.0, 256);
            juce::AudioBuffer<float> buffer (2, 256);
            juce::MidiBuffer midi;
            auto& keys = processor.getKeyboardState();

            const auto run = [&] (int blocks)
            {
                float peak = 0.0f;
                for (int i = 0; i < blocks; ++i)
                {
                    processor.processBlock (buffer, midi);
                    midi.clear();
                    peak = std::max (peak, buffer.getMagnitude (0, 256));
                    processor.syncFromAudioThread();
                }
                return peak;
            };

            expectEquals (run (4), 0.0f);

            // 画面で弾く
            keys.noteOn (1, 60, 1.0f);
            expect (run (8) > 0.01f);
            expect (keys.isNoteOn (1, 60));
            keys.noteOff (1, 60, 0.0f);
            run (20);
            expectEquals (run (4), 0.0f);
            expect (! keys.isNoteOn (1, 60));

            // 外部の MIDI: 音が出て、鍵盤の表示に反映される。表示への反映が、ノートとして戻ってくることはない
            midi.addEvent (juce::MidiMessage::noteOn (2, 64, 0.8f), 10);
            expect (run (8) > 0.01f);
            expect (keys.isNoteOn (2, 64));
            midi.addEvent (juce::MidiMessage::noteOff (2, 64), 0);
            run (20);
            expectEquals (run (4), 0.0f);       // 二重に鳴っていれば、Note Off のあとも 1 声が残る
            expect (! keys.isNoteOn (2, 64));

            // All Notes Off (CC 123) で表示も消える
            midi.addEvent (juce::MidiMessage::noteOn (1, 67, 0.8f), 0);
            run (2);
            expect (keys.isNoteOn (1, 67));
            midi.addEvent (juce::MidiMessage::allNotesOff (1), 0);
            run (20);
            expect (! keys.isNoteOn (1, 67));
            expectEquals (run (4), 0.0f);

            // 同じブロックで、ホストの MIDI と画面のノートが同じ位置に来たら、ホストの MIDI が先 (以前と同じ並び)。
            // 画面で 62 を押し (位置 0)、同じブロックの位置 0 に MIDI の All Sound Off がある → 62 は鳴り続ける
            // (逆の順なら、押した直後に止められて無音になる)
            keys.noteOn (1, 62, 1.0f);
            midi.addEvent (juce::MidiMessage::allSoundOff (1), 0);
            expect (run (8) > 0.01f);
            keys.noteOff (1, 62, 0.0f);
            run (20);
            expectEquals (run (4), 0.0f);

            // 外部 MIDI の All Notes Off が鍵盤の表示へ届く前後に、画面で鍵を押した場合: 離せば止まる
            // (All Notes Off が、画面で押している鍵の状態まで消すと、その鍵の Note Off が出なくなる)
            midi.addEvent (juce::MidiMessage::noteOn (1, 65, 0.8f), 0);
            run (2);
            midi.addEvent (juce::MidiMessage::allNotesOff (1), 0);
            processor.processBlock (buffer, midi);      // All Notes Off を処理した。表示への反映 (タイマー) は、まだ
            midi.clear();
            keys.noteOn (1, 62, 1.0f);                  // そのあいだに、画面で 62 を押す
            processor.syncFromAudioThread();            // ここで All Notes Off が表示へ届く
            expect (! keys.isNoteOn (1, 65));           // 外部 MIDI の鍵は消える
            expect (keys.isNoteOn (1, 62));             // 画面で押している鍵は、押したまま
            expect (run (8) > 0.01f);
            keys.noteOff (1, 62, 0.0f);
            run (20);
            expectEquals (run (4), 0.0f);

            // 画面で押している鍵と同じ音が外部 MIDI からも来て、先に外部の Note Off が届いた場合: 画面の鍵は押したままで、
            // 離せば Note Off が出る (エンジンは Note Off 1 つにつき 1 声を離すので、出なければ 1 声が鳴り続ける)
            keys.noteOn (1, 60, 1.0f);
            run (2);
            midi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.8f), 0);
            run (2);
            midi.addEvent (juce::MidiMessage::noteOff (1, 60), 0);
            run (2);
            expect (keys.isNoteOn (1, 60));             // 画面ではまだ押している
            expect (run (4) > 0.01f);                   // 1 声は鳴っている
            keys.noteOff (1, 60, 0.0f);
            run (20);
            expectEquals (run (4), 0.0f);
            expect (! keys.isNoteOn (1, 60));

            // 音声が止まっているあいだに弾いた古いノート (500 ms より前) は、あとから鳴らさない
            keys.noteOn (1, 70, 1.0f);
            keys.noteOff (1, 70, 0.0f);
            keys.noteOn (1, 72, 1.0f);
            juce::Thread::sleep (700);
            keys.noteOff (1, 72, 0.0f);         // 新しいイベントはこれだけ。押しっぱなしだった 72 の Note On は捨てられている
            expectEquals (run (6), 0.0f);
        }

        beginTest ("On-screen keyboard: more notes than the hand-over holds (audio stalled) never leave a note hanging");
        {
            const TempFolder root;
            auto owned = makeProcessor (root.folder, true);
            auto& processor = *owned;
            setValue (processor, ids::ampRelease, 10.0f);
            processor.setRateAndBufferSizeDetails (48000.0, 256);
            processor.prepareToPlay (48000.0, 256);
            juce::AudioBuffer<float> buffer (2, 256);
            juce::MidiBuffer midi;
            auto& keys = processor.getKeyboardState();

            keys.noteOn (1, 60, 1.0f);
            keys.noteOn (2, 60, 1.0f);                  // 同じ高さを別のチャンネルでも: エンジンでは 2 声になる
            processor.processBlock (buffer, midi);      // 60 が 2 声鳴っている

            // 音声が止まったまま、受け渡しの容量を超えて弾き続ける (同じ鍵の連打: ボイスの奪い合いで 60 が消えないように)。
            // 最後に 60 を離す (その Note Off は入りきらない)
            for (int i = 0; i < 400; ++i)
            {
                keys.noteOn (1, 72, 1.0f);
                keys.noteOff (1, 72, 0.0f);
            }

            expect (keys.isNoteOn (1, 60));
            keys.noteOff (1, 60, 0.0f);
            keys.noteOff (2, 60, 0.0f);

            float peak = 1.0f;
            for (int i = 0; i < 400; ++i)
            {
                processor.processBlock (buffer, midi);
                peak = buffer.getMagnitude (0, 256);
            }

            expectEquals (peak, 0.0f);      // 鳴り続けるノートがない
        }

        beginTest ("On-screen keyboard overflow: every voice it started is released, however many there are of the same pitch");
        {
            // あふれを起こす連打を「古いイベント」にする: 500 ms の規則で捨てられ、鳴らないので、ボイスの奪い合いが起きない。
            // 残るのは、あふれの前から鳴っていた 2 声 (同じ高さ、チャンネル 1 と 2) だけ。その両方が止まること
            const TempFolder root;
            auto owned = makeProcessor (root.folder, true);
            auto& processor = *owned;
            setValue (processor, ids::ampRelease, 10.0f);
            processor.setRateAndBufferSizeDetails (48000.0, 256);
            processor.prepareToPlay (48000.0, 256);
            juce::AudioBuffer<float> buffer (2, 256);
            juce::MidiBuffer midi;
            auto& keys = processor.getKeyboardState();

            keys.noteOn (1, 60, 1.0f);
            keys.noteOn (2, 60, 1.0f);
            processor.processBlock (buffer, midi);      // 2 声

            for (int i = 0; i < 252; ++i)               // 504 件 (音声は止まっている)
            {
                keys.noteOn (1, 72, 1.0f);
                keys.noteOff (1, 72, 0.0f);
            }

            juce::Thread::sleep (700);

            for (int i = 0; i < 6; ++i)                 // 7 件が入り、残りは落ちる
            {
                keys.noteOn (1, 74, 1.0f);
                keys.noteOff (1, 74, 0.0f);
            }

            keys.noteOff (1, 60, 0.0f);                 // 落ちる
            keys.noteOff (2, 60, 0.0f);                 // 落ちる

            float peak = 1.0f;
            for (int i = 0; i < 400; ++i)
            {
                processor.processBlock (buffer, midi);
                peak = buffer.getMagnitude (0, 256);
            }

            expectEquals (peak, 0.0f);
        }

        beginTest ("On-screen keyboard: one key is one press and one release, even if the press is reported twice (K-2)");
        {
            const TempFolder root;
            auto owned = makeProcessor (root.folder, true);
            auto& processor = *owned;
            setValue (processor, ids::ampRelease, 10.0f);
            processor.setRateAndBufferSizeDetails (48000.0, 256);
            processor.prepareToPlay (48000.0, 256);
            juce::AudioBuffer<float> buffer (2, 256);
            juce::MidiBuffer midi;
            auto& keys = processor.getKeyboardState();

            const auto settle = [&]
            {
                float peak = 1.0f;
                for (int i = 0; i < 400; ++i)
                {
                    processor.processBlock (buffer, midi);
                    midi.clear();
                    peak = buffer.getMagnitude (0, 256);
                }
                return peak;
            };

            // MidiKeyboardState は、押したままの鍵の Note On をもう一度通知するが、Note Off は 1 回しか通知しない
            keys.noteOn (1, 60, 1.0f);
            processor.processBlock (buffer, midi);
            keys.noteOn (1, 60, 1.0f);
            processor.processBlock (buffer, midi);
            expect (buffer.getMagnitude (0, 256) > 0.001f);
            keys.noteOff (1, 60, 0.0f);
            keys.noteOff (1, 60, 0.0f);     // 何も通知されない
            expectEquals (settle(), 0.0f);

            // 同じブロックの中で重なった場合も同じ
            keys.noteOn (1, 62, 1.0f);
            keys.noteOn (1, 62, 1.0f);
            keys.noteOn (1, 62, 1.0f);
            processor.processBlock (buffer, midi);
            keys.noteOff (1, 62, 0.0f);
            expectEquals (settle(), 0.0f);

            // 離したあとは、もう一度押せる
            keys.noteOn (1, 62, 1.0f);
            processor.processBlock (buffer, midi);
            processor.processBlock (buffer, midi);
            expect (buffer.getMagnitude (0, 256) > 0.001f);
            keys.noteOff (1, 62, 0.0f);
            expectEquals (settle(), 0.0f);

            // 外部 MIDI の同音連打は、これまでどおり 1 回ごとに 1 声 (Note Off も 1 回ごとに 1 声)
            midi.addEvent (juce::MidiMessage::noteOn (1, 64, 0.9f), 0);
            midi.addEvent (juce::MidiMessage::noteOn (1, 64, 0.9f), 10);
            processor.processBlock (buffer, midi);
            midi.clear();
            midi.addEvent (juce::MidiMessage::noteOff (1, 64), 0);
            for (int i = 0; i < 40; ++i)
            {
                processor.processBlock (buffer, midi);
                midi.clear();
            }
            expect (buffer.getMagnitude (0, 256) > 0.001f, "the second voice of a repeated external note should still sound");
            midi.addEvent (juce::MidiMessage::noteOff (1, 64), 0);
            expectEquals (settle(), 0.0f);
        }

        beginTest ("On-screen keyboard: a note off that is older than 500 ms still stops its note (K-1), and stops nothing else");
        {
            const TempFolder root;
            auto owned = makeProcessor (root.folder, true);
            auto& processor = *owned;
            setValue (processor, ids::ampRelease, 10.0f);
            processor.setRateAndBufferSizeDetails (48000.0, 256);
            processor.prepareToPlay (48000.0, 256);
            juce::AudioBuffer<float> buffer (2, 256);
            juce::MidiBuffer midi;
            auto& keys = processor.getKeyboardState();

            const auto run = [&] (int blocks)
            {
                float peak = 0.0f;
                for (int i = 0; i < blocks; ++i)
                {
                    processor.processBlock (buffer, midi);
                    midi.clear();
                    peak = buffer.getMagnitude (0, 256);
                }
                return peak;        // 最後のブロックのピーク
            };

            // 鳴らしている最中に音声が止まり (releaseResources なし)、そのあいだに鍵を離し、500 ms 以上あとで別の鍵を弾く
            keys.noteOn (1, 60, 1.0f);
            run (1);
            keys.noteOff (1, 60, 0.0f);
            juce::Thread::sleep (700);
            keys.noteOn (1, 72, 1.0f);
            keys.noteOff (1, 72, 0.0f);
            expectEquals (run (400), 0.0f);

            // 古い Note On (鳴らさずに捨てる) と、その Note Off: 外部 MIDI が鳴らしている同じ高さの音を止めない
            midi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.9f), 0);
            run (2);
            keys.noteOn (1, 60, 1.0f);
            keys.noteOff (1, 60, 0.0f);
            juce::Thread::sleep (700);
            keys.noteOn (1, 72, 1.0f);
            keys.noteOff (1, 72, 0.0f);
            expect (run (400) > 0.001f, "an old note off from the screen stopped a note that external MIDI is holding");
            midi.addEvent (juce::MidiMessage::noteOff (1, 60), 0);
            expectEquals (run (400), 0.0f);

            // All Notes Off のあと: 画面で押していた鍵の Note Off は、あとから外部 MIDI が鳴らした同じ高さの音を止めない
            keys.noteOn (1, 65, 1.0f);
            run (2);
            midi.addEvent (juce::MidiMessage::allNotesOff (1), 0);
            run (200);
            midi.addEvent (juce::MidiMessage::noteOn (1, 65, 0.9f), 0);
            run (2);
            keys.noteOff (1, 65, 0.0f);
            expect (run (400) > 0.001f, "a late note off from the screen stopped a note that external MIDI started after All Notes Off");
            midi.addEvent (juce::MidiMessage::noteOff (1, 65), 0);
            expectEquals (run (400), 0.0f);

            // All Notes Off と同じブロックで、そのあとに画面で押した鍵: 離せば止まる
            midi.addEvent (juce::MidiMessage::allNotesOff (1), 0);
            keys.noteOn (1, 67, 1.0f);
            run (4);
            expect (run (2) > 0.001f);
            keys.noteOff (1, 67, 0.0f);
            expectEquals (run (400), 0.0f);

            // デバイスの停止と再開: 止まる前に押していた鍵の Note Off は、再開後に外部 MIDI が鳴らした同じ高さの音を止めない
            keys.noteOn (1, 69, 1.0f);
            run (2);
            processor.releaseResources();
            processor.prepareToPlay (48000.0, 256);
            midi.addEvent (juce::MidiMessage::noteOn (1, 69, 0.9f), 0);
            run (2);
            keys.noteOff (1, 69, 0.0f);
            expect (run (400) > 0.001f, "a note off from before the device restart stopped a note that external MIDI is holding");
            midi.addEvent (juce::MidiMessage::noteOff (1, 69), 0);
            expectEquals (run (400), 0.0f);

            // サステインペダル: 画面の鍵を離しても、ペダルを上げるまで鳴る
            midi.addEvent (juce::MidiMessage::controllerEvent (1, 64, 127), 0);
            keys.noteOn (1, 60, 1.0f);
            run (2);
            keys.noteOff (1, 60, 0.0f);
            expect (run (200) > 0.001f);
            midi.addEvent (juce::MidiMessage::controllerEvent (1, 64, 0), 0);
            expectEquals (run (400), 0.0f);
        }

        beginTest ("Plugin wrappers have no on-screen keyboard: its state is not part of the audio path at all");
        {
            const TempFolder root;
            auto owned = makeProcessor (root.folder, false);
            auto& processor = *owned;
            processor.setRateAndBufferSizeDetails (48000.0, 256);
            processor.prepareToPlay (48000.0, 256);
            juce::AudioBuffer<float> buffer (2, 256);
            juce::MidiBuffer midi;

            processor.getKeyboardState().noteOn (1, 60, 1.0f);
            float peak = 0.0f;
            for (int i = 0; i < 8; ++i)
            {
                processor.processBlock (buffer, midi);
                peak = std::max (peak, buffer.getMagnitude (0, 256));
            }

            expectEquals (peak, 0.0f);

            midi.addEvent (juce::MidiMessage::noteOn (1, 64, 1.0f), 0);
            processor.processBlock (buffer, midi);
            processor.syncFromAudioThread();
            expect (buffer.getMagnitude (0, 256) > 0.001f);
            expect (! processor.getKeyboardState().isNoteOn (1, 64));
        }

        beginTest ("On-screen keyboard hammered from the message thread while audio runs: no stuck notes, no torn state");
        {
            const TempFolder root;
            auto owned = makeProcessor (root.folder, true);
            auto& processor = *owned;
            setValue (processor, ids::ampRelease, 5.0f);
            processor.setRateAndBufferSizeDetails (48000.0, 128);
            processor.prepareToPlay (48000.0, 128);

            std::atomic<bool> stop { false };

            // 「メッセージスレッド」役: 鍵盤を連打し、タイマーの処理 (外部 MIDI の表示への反映) も行う
            std::thread ui ([&]
            {
                juce::Random random (7);
                auto& keys = processor.getKeyboardState();

                while (! stop.load())
                {
                    const int note = 36 + random.nextInt (48);
                    keys.noteOn (1, note, 0.5f + 0.5f * random.nextFloat());
                    processor.syncFromAudioThread();
                    keys.noteOff (1, note, 0.0f);
                }

                keys.allNotesOff (0);
                processor.syncFromAudioThread();
            });

            juce::AudioBuffer<float> buffer (2, 128);
            juce::MidiBuffer midi;
            bool finite = true;

            for (int i = 0; i < 3000; ++i)
            {
                midi.clear();
                midi.addEvent (i % 2 == 0 ? juce::MidiMessage::noteOn (2, 90, 0.3f) : juce::MidiMessage::noteOff (2, 90), 5);
                processor.processBlock (buffer, midi);
                finite = finite && polybrisk::test::allFinite (buffer);
            }

            stop = true;
            ui.join();
            midi.clear();
            midi.addEvent (juce::MidiMessage::noteOff (2, 90), 0);

            float peak = 1.0f;
            for (int i = 0; i < 1500; ++i)
            {
                processor.processBlock (buffer, midi);
                midi.clear();
                peak = buffer.getMagnitude (0, 128);
            }

            expect (finite);
            expectEquals (peak, 0.0f);
        }
    }
};

RealtimeTests realtimeTests;
} // namespace
