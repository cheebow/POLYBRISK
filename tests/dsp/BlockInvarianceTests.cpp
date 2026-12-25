// ホストのブロックの切り方で、出力が変わらないこと (M11.1-4g)。
//
// 声の終わり (アンプのエンベロープが止まった) と Noise Burst の終わりを、ホストのブロックの境界で判定すると、
// 境界の位置によって、声が止まるまでに進む位相と乱数の数が変わり、同じ声の次の発音の音が変わる。
// 判定は、コントロール周期の格子の点と、イベントの位置でだけ行う (Voice::render)。
//
// どのテストも、プロセッサーを通して、固定 128 の出力と比べる。許す差は、PluginLab の音の比較と同じ
// (最大 1e-5、RMS 1e-6): ブロックの切り方で、フィルターの係数の補間などの丸めは変わる (実測で 3e-6 以下)。
#include "PluginProcessor.h"
#include "TestHelpers.h"
#include "state/Parameters.h"

#include <cmath>
#include <cstring>
#include <vector>

namespace
{
namespace ids = polybrisk::params::id;
using polybrisk::test::TimedMidi;

constexpr double maxAllowed = 1.0e-5;
constexpr double rmsAllowed = 1.0e-6;

void setParam (PolyBriskAudioProcessor& processor, const char* parameterId, float realValue)
{
    auto* param = processor.getValueTreeState().getParameter (parameterId);
    param->setValueNotifyingHost (param->convertTo0to1 (realValue));
}

/** Noise Burst のある音。OSC は Retrigger (位相を引き継がない) なので、ブロックの切り方で変わり得るのは Noise Burst の乱数だけ。 */
void makeBurstSound (PolyBriskAudioProcessor& processor)
{
    setParam (processor, ids::oscA.wave, 5.0f);             // Sine
    setParam (processor, ids::oscA.phaseMode, 1.0f);        // Retrigger
    setParam (processor, ids::ampSustain, 100.0f);
    setParam (processor, ids::ampRelease, 30.0f);
    setParam (processor, ids::transientEnabled, 1.0f);
    setParam (processor, ids::transientMode, 0.0f);         // Noise Burst
    setParam (processor, ids::transientAmount, 60.0f);
    setParam (processor, ids::transientDuration, 30.0f);
    setParam (processor, ids::transientNoiseColor, 80.0f);
}

/** Phase = Free の音。Transient はないので、ブロックの切り方で変わり得るのは、声が止まるときのオシレーターの位相だけ。 */
void makeFreePhaseSound (PolyBriskAudioProcessor& processor)
{
    setParam (processor, ids::oscA.wave, 0.0f);             // Saw
    setParam (processor, ids::oscA.phaseMode, 0.0f);        // Free
    setParam (processor, ids::oscA.unisonVoices, 3.0f);
    setParam (processor, ids::ampSustain, 100.0f);
    setParam (processor, ids::ampRelease, 20.0f);
}

/** 同じ高さの音を 2 回。1 回目が終わって空いた声を、2 回目が使う。位置は秒で決める (サンプルレートによらない)。 */
std::vector<TimedMidi> twoNotes (double rate)
{
    const auto at = [rate] (double seconds) { return static_cast<int> (seconds * rate); };
    return { { 7, juce::MidiMessage::noteOn (1, 57, 0.8f) },
             { at (0.10), juce::MidiMessage::noteOff (1, 57) },
             { at (0.25), juce::MidiMessage::noteOn (1, 57, 0.8f) },
             { at (0.35), juce::MidiMessage::noteOff (1, 57) } };
}

/** 短い音の繰り返し。位置は格子 (16・32 サンプル) から外す。同じ声が何度も終わり、使い回される。 */
std::vector<TimedMidi> staccato (double rate)
{
    const auto at = [rate] (double seconds) { return static_cast<int> (seconds * rate); };
    std::vector<TimedMidi> events;
    const int notes[] = { 50, 62, 57, 62, 45, 69, 62, 50, 64, 57 };
    int k = 0;

    for (const int note : notes)
    {
        const int on = at (0.02 + 0.171 * k) + (k * 5) % 13;
        const int off = on + at (k % 3 == 0 ? 0.035 : 0.08) + (k * 7) % 11;
        events.push_back ({ on, juce::MidiMessage::noteOn (1, note, k % 2 == 0 ? 0.9f : 0.6f) });
        events.push_back ({ off, juce::MidiMessage::noteOff (1, note) });
        ++k;
    }

    std::stable_sort (events.begin(), events.end(), [] (const TimedMidi& a, const TimedMidi& b) { return a.samplePosition < b.samplePosition; });
    return events;
}

/** 固定 size の並びに、位置 extra の境界を 1 つだけ足す。 */
std::vector<int> withOneBoundary (int size, int extra, int total)
{
    std::vector<int> blocks;

    for (int position = 0; position < total;)
    {
        const int next = (position / size + 1) * size;
        const int n = position < extra && extra < next ? extra - position : next - position;
        blocks.push_back (n);
        position += n;
    }

    return blocks;
}

/** 再現できる乱数で、lo〜hi の長さを並べる。 */
std::vector<int> seededBlocks (std::uint32_t seed, int lo, int hi, int total)
{
    std::vector<int> blocks;
    std::uint32_t state = seed * 2654435761u + 12345u;

    for (int position = 0; position < total;)
    {
        state = state * 1664525u + 1013904223u;
        blocks.push_back (lo + static_cast<int> ((state >> 8) % static_cast<std::uint32_t> (hi - lo + 1)));
        position += blocks.back();
    }

    return blocks;
}

struct Difference
{
    double maxAbs = 0.0, rms = 0.0;
    int maxAt = -1;
};

Difference differenceOf (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
{
    Difference d;
    double sum = 0.0;

    for (int i = 0; i < a.getNumSamples(); ++i)
        for (int ch = 0; ch < 2; ++ch)
        {
            const double x = std::abs (static_cast<double> (a.getSample (ch, i)) - static_cast<double> (b.getSample (ch, i)));
            sum += x * x;

            if (x > d.maxAbs)
            {
                d.maxAbs = x;
                d.maxAt = i;
            }
        }

    d.rms = std::sqrt (sum / (2.0 * std::max (1, a.getNumSamples())));
    return d;
}

bool identical (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
{
    // ビット単位で同じか (浮動小数点の == を使わない)
    for (int ch = 0; ch < 2; ++ch)
        if (std::memcmp (a.getReadPointer (ch), b.getReadPointer (ch), sizeof (float) * static_cast<size_t> (a.getNumSamples())) != 0)
            return false;

    return true;
}

class BlockInvarianceTests final : public juce::UnitTest
{
public:
    BlockInvarianceTests() : juce::UnitTest ("Block invariance", "dsp") {}

    void runTest() override
    {
        using Setup = void (*) (PolyBriskAudioProcessor&);

        const auto render = [] (Setup setup, double rate, const std::vector<int>& blocks, int total, const std::vector<TimedMidi>& events)
        {
            PolyBriskAudioProcessor processor;
            setup (processor);
            return polybrisk::test::renderProcessor (processor, rate, blocks, total, events);
        };

        const auto expectSame = [this] (const juce::AudioBuffer<float>& reference, const juce::AudioBuffer<float>& other, const juce::String& what)
        {
            const auto d = differenceOf (reference, other);
            expect (d.maxAbs <= maxAllowed && d.rms <= rmsAllowed,
                    what + ": max " + juce::String (d.maxAbs, 9) + " at " + juce::String (d.maxAt) + ", rms " + juce::String (d.rms, 10));
            expect (polybrisk::test::peakLevel (reference) > 0.01f, what + ": the reference is silent");
        };

        // 1 つの境界を足す位置を 1 サンプルずつ動かす。判定を境界ごとにしていると、Noise Burst (または声) が終わる直前の
        // 境界でだけ、2 回目の音が変わる
        const auto scanOneBoundary = [&] (Setup setup, double rate, int from, int to, const juce::String& what)
        {
            const int total = static_cast<int> (0.45 * rate);
            const auto events = twoNotes (rate);
            const auto reference = render (setup, rate, { 128 }, total, events);
            double worst = 0.0;
            int worstAt = -1, failing = 0;

            for (int s = from; s <= to; ++s)
            {
                const auto d = differenceOf (reference, render (setup, rate, withOneBoundary (128, s, total), total, events));

                if (d.maxAbs > maxAllowed || d.rms > rmsAllowed)
                    ++failing;

                if (d.maxAbs > worst)
                {
                    worst = d.maxAbs;
                    worstAt = s;
                }
            }

            expect (failing == 0, what + ": " + juce::String (failing) + " boundary position(s) between " + juce::String (from) + " and " + juce::String (to)
                                      + " change the output; worst " + juce::String (worst, 9) + " with the boundary at " + juce::String (worstAt));
            expect (polybrisk::test::peakLevel (reference, static_cast<int> (0.25 * rate)) > 0.01f, what + ": the second note is silent");
        };

        beginTest ("Noise Burst: a block boundary just before the burst ends does not change the next note");
        {
            // Duration 30 ms: エンベロープは約 50 ms (-100 dB) でしきい値を下回る。48 kHz で 2,400 サンプル付近
            scanOneBoundary (makeBurstSound, 48000.0, 2380, 2440, "48 kHz");
        }

        beginTest ("Voice end (Phase = Free): a block boundary just before the voice stops does not change the next note");
        {
            // Release 20 ms: エンベロープは約 33 ms (-100 dB) で止まる。Note Off (4,800) から 1,600 サンプル付近
            scanOneBoundary (makeFreePhaseSound, 48000.0, 6360, 6440, "48 kHz");
        }

        beginTest ("Fixed blocks of 127 and 100 give the same output as blocks of 128");
        {
            for (const Setup setup : { Setup (makeBurstSound), Setup (makeFreePhaseSound) })
            {
                const double rate = 48000.0;
                const int total = static_cast<int> (2.0 * rate);
                const auto events = staccato (rate);
                const auto reference = render (setup, rate, { 128 }, total, events);
                const juce::String name = setup == Setup (makeBurstSound) ? "Noise Burst" : "Phase Free";
                expectSame (reference, render (setup, rate, { 127 }, total, events), name + ", 127");
                expectSame (reference, render (setup, rate, { 100 }, total, events), name + ", 100");
            }
        }

        beginTest ("Variable blocks give the same output as blocks of 128, at 44.1, 48 and 96 kHz");
        {
            for (const double rate : { 44100.0, 48000.0, 96000.0 })
                for (const Setup setup : { Setup (makeBurstSound), Setup (makeFreePhaseSound) })
                {
                    const int total = static_cast<int> (2.0 * rate);
                    const auto events = staccato (rate);
                    const auto reference = render (setup, rate, { 128 }, total, events);
                    const juce::String name = juce::String (rate, 0) + (setup == Setup (makeBurstSound) ? ", Noise Burst" : ", Phase Free");

                    expectSame (reference, render (setup, rate, { 1, 37, 512, 3, 64, 2048, 129 }, total, events), name + ", 1 37 512 3 64 2048 129");
                    expectSame (reference, render (setup, rate, { 1, 2, 3, 5, 7, 11 }, total, events), name + ", 1 2 3 5 7 11");
                    expectSame (reference, render (setup, rate, { 100, 28 }, total, events), name + ", 128 split into 100 + 28");
                    expectSame (reference, render (setup, rate, seededBlocks (1, 1, 700, total), total, events), name + ", seeded 1..700");
                    expectSame (reference, render (setup, rate, seededBlocks (2, 1, 64, total), total, events), name + ", seeded 1..64");
                }
        }

        beginTest ("Factory Rave Hit: blocks of 127 give the same output as blocks of 128");
        {
            const double rate = 48000.0;
            const int total = static_cast<int> (1.5 * rate);
            std::vector<TimedMidi> events;

            for (const int note : { 45, 57, 60, 64 })
            {
                events.push_back ({ 7, juce::MidiMessage::noteOn (1, note, 0.8f) });
                events.push_back ({ 43200, juce::MidiMessage::noteOff (1, note) });
            }

            events.push_back ({ 48000, juce::MidiMessage::noteOn (1, 62, 1.0f) });
            events.push_back ({ 52800, juce::MidiMessage::noteOff (1, 62) });

            const auto renderRaveHit = [&] (const std::vector<int>& blocks)
            {
                PolyBriskAudioProcessor processor;
                auto& presets = processor.getPresetManager();
                int index = -1;

                for (int i = 0; i < presets.getNumFactoryPresets(); ++i)
                    if (presets.getEntry (i).info.name == "Rave Hit")
                        index = i;

                expect (index >= 0, "the factory preset Rave Hit exists");

                if (index >= 0)
                    presets.load (index);

                return polybrisk::test::renderProcessor (processor, rate, blocks, total, events, 128.0);
            };

            const auto reference = renderRaveHit ({ 128 });
            expectSame (reference, renderRaveHit ({ 127 }), "127");
            expectSame (reference, renderRaveHit (withOneBoundary (128, 2413, total)), "128 with one more boundary at 2413");
        }

        beginTest ("The same blocks give the same samples every time");
        {
            for (const Setup setup : { Setup (makeBurstSound), Setup (makeFreePhaseSound) })
            {
                const double rate = 48000.0;
                const int total = static_cast<int> (1.0 * rate);
                const auto events = staccato (rate);
                const std::vector<int> blocks { 1, 37, 512, 3, 64, 2048, 129 };
                expect (identical (render (setup, rate, blocks, total, events), render (setup, rate, blocks, total, events)));
                expect (identical (render (setup, rate, { 128 }, total, events), render (setup, rate, { 128 }, total, events)));
            }
        }

        beginTest ("Blocks that are multiples of the control period give the same output as blocks of 128");
        {
            // 64・256・512・1024 では、区間の切れ目は格子の点とイベントの位置だけ。ただし、イベントが格子から外れていると、
            // その後の 128 サンプルの処理単位の切れ目が格子から外れる (256 以上)
            for (const Setup setup : { Setup (makeBurstSound), Setup (makeFreePhaseSound) })
            {
                const double rate = 48000.0;
                const int total = static_cast<int> (2.0 * rate);
                const auto events = staccato (rate);
                const auto reference = render (setup, rate, { 128 }, total, events);

                for (const int size : { 64, 256, 512, 1024 })
                    expectSame (reference, render (setup, rate, { size }, total, events), juce::String (size));
            }
        }
    }
};

BlockInvarianceTests blockInvarianceTests;
} // namespace
