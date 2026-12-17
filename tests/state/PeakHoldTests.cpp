// 出力メーターのピーク (state/PeakHold.h)。画面が値を取り出して 0 に戻す (takeOutputPeak) のと、オーディオスレッドが大きくするのが
// 重なる順序を、テストで決めて作る: 値の代わりの型が、オーディオスレッドの読み出しの直後に、画面の取り出しを差し込む。
#include "state/PeakHold.h"

#include <juce_core/juce_core.h>

#include <functional>
#include <utility>

namespace
{
// std::atomic<float> と同じ使い方の型。load() の直後に、一度だけ afterLoad を実行する (画面の取り出し)
struct Interleaved
{
    float load (std::memory_order order) noexcept
    {
        const float v = value.load (order);

        if (auto run = std::exchange (afterLoad, nullptr))
            run();

        return v;
    }

    bool compare_exchange_strong (float& expected, float desired, std::memory_order order) noexcept
    {
        ++exchanges;
        return value.compare_exchange_strong (expected, desired, order);
    }

    float take() noexcept { return value.exchange (0.0f, std::memory_order_relaxed); }     // takeOutputPeak と同じ

    std::atomic<float> value { 0.0f };
    std::function<void()> afterLoad;
    int exchanges = 0;
};

class PeakHoldTests final : public juce::UnitTest
{
public:
    PeakHoldTests() : juce::UnitTest ("Output meter peak", "state") {}

    void runTest() override
    {
        beginTest ("The screen takes the peak between the audio thread's read and its write: this block's smaller peak stays for the next read");
        {
            Interleaved peak;
            peak.value = 0.9f;                  // 前のブロックの大きなピーク (まだ画面が読んでいない)
            float taken = -1.0f;
            peak.afterLoad = [&] { taken = peak.take(); };
            polybrisk::raisePeak (peak, 0.3f);
            expectEquals (taken, 0.9f, "the screen got the earlier peak");
            expectEquals (peak.take(), 0.3f, "and the next read gets this block's peak, not 0");
            expectEquals (peak.exchanges, 2);
        }

        beginTest ("The same when this block's peak is the larger one");
        {
            Interleaved peak;
            peak.value = 0.2f;
            float taken = -1.0f;
            peak.afterLoad = [&] { taken = peak.take(); };
            polybrisk::raisePeak (peak, 0.7f);
            expectEquals (taken, 0.2f);
            expectEquals (peak.take(), 0.7f);
        }

        beginTest ("Without the screen in between: the larger of the two stays, with one exchange");
        {
            for (const auto [before, block, after] : { std::tuple { 0.9f, 0.3f, 0.9f }, std::tuple { 0.2f, 0.7f, 0.7f },
                                                       std::tuple { 0.0f, 0.0f, 0.0f }, std::tuple { 0.5f, 0.5f, 0.5f } })
            {
                Interleaved peak;
                peak.value = before;
                polybrisk::raisePeak (peak, block);
                expectEquals (peak.take(), after);
                expectEquals (peak.exchanges, 1);
            }
        }

        beginTest ("The product's atomic: blocks between reads keep their maximum; a read starts a new period");
        {
            std::atomic<float> peak { 0.0f };
            for (const float block : { 0.1f, 0.6f, 0.2f })
                polybrisk::raisePeak (peak, block);
            expectEquals (peak.exchange (0.0f), 0.6f);
            polybrisk::raisePeak (peak, 0.05f);
            expectEquals (peak.exchange (0.0f), 0.05f);
        }
    }
};
const PeakHoldTests peakHoldTests;
} // namespace
