// 出力メーターのピーク: オーディオスレッドが各ブロックで大きくし、画面が読むたびに 0 に戻す (takeOutputPeak の exchange)。
//
// オーディオスレッドは、今の値と比べて大きい方を書く。比べた値がまだそこにあることを、交換 (compare_exchange) で確かめる。
// 読んでから書くまでに画面が値を取り出して 0 に戻していたら、交換は失敗し、今の値 (0) と比べ直す。そうしないと、前の大きな
// ピークと比べて書かなかったこのブロックのピークが、画面が取り出した後の区間に残らない。
// ほかに書くのは画面だけで、書くのは 0 だけなので、2 回目の交換は失敗しない (待たない・確保しない。試すのは最大 2 回)。
#pragma once

#include <algorithm>
#include <atomic>

namespace polybrisk
{
template <typename Atomic>
void raisePeak (Atomic& peak, float blockPeak) noexcept
{
    float seen = peak.load (std::memory_order_relaxed);

    for (int attempt = 0; attempt < 2; ++attempt)
        if (peak.compare_exchange_strong (seen, std::max (seen, blockPeak), std::memory_order_relaxed))
            return;
}
} // namespace polybrisk
