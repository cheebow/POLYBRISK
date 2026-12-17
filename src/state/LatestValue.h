// 値を丸ごと 1 つ、任意の数のスレッドからオーディオスレッドへ渡す。読み手が受け取るのは、いちばん新しい値だけ (D-101)。
//
// 作業は、スロットのポインターの交換 1 回。publish() は値を確保して入れ、入れ替わりに出てきたもの (まだ読まれていない値か、
// 読み手が前の値をコピーし終えて返したもの) を解放する。take() は新しい値を受け取り、コピーして、前に受け取ったものを返す。
// どちらのスレッドも、相手のポインターの中身を読まない。確保と解放は publish() の側だけ。オーディオスレッドは待たず、
// 取れずに終わることもない: take() より前に終わった publish() の値か、それより新しい値が必ず見える。
//
// 複数のスレッドが publish() するとき、どれが最新かは呼ぶ側が決める (値を作ってから渡すまでを直列にする)。
// SONOVEIL の Core/LatestValue.h と同じ方式。
#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <type_traits>

namespace polybrisk
{
template <typename T>
class LatestValue
{
    static_assert (std::is_trivially_copyable_v<T> && std::is_trivially_destructible_v<T>, "読み手のコピーは、メモリーのコピーだけで済むこと");
    static_assert (alignof (T) >= 2, "ポインターの最下位のビットを、新しい値の印に使う");
    static_assert (std::atomic<std::uintptr_t>::is_always_lock_free);

public:
    LatestValue() = default;

    /** どのスレッドも使い終えてから。 */
    ~LatestValue()
    {
        delete pointerOf (slot.load (std::memory_order_acquire));
        delete kept;
    }

    LatestValue (const LatestValue&) = delete;
    LatestValue& operator= (const LatestValue&) = delete;

    /** オーディオスレッド以外から。 */
    void publish (const T& value)
    {
        auto fresh = std::make_unique<T> (value);
        const auto previous = slot.exchange (reinterpret_cast<std::uintptr_t> (fresh.release()) | freshBit, std::memory_order_acq_rel);
        delete pointerOf (previous);
    }

    /** 読み手は 1 つ (オーディオスレッド)。新しい値があれば out へコピーして true。確保も解放もしない。 */
    bool take (T& out) noexcept
    {
        if ((slot.load (std::memory_order_acquire) & freshBit) == 0)
            return false;

        T* const fetched = pointerOf (slot.exchange (reinterpret_cast<std::uintptr_t> (kept), std::memory_order_acq_rel));
        out = *fetched;
        kept = fetched;
        return true;
    }

private:
    static constexpr std::uintptr_t freshBit = 1;
    static T* pointerOf (std::uintptr_t v) noexcept { return reinterpret_cast<T*> (v & ~freshBit); }

    std::atomic<std::uintptr_t> slot { 0 };
    T* kept = nullptr;      // 読み手専用: 前に受け取ったもの。次の take() で返す
};
} // namespace polybrisk
