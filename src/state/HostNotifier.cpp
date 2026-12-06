#include "state/HostNotifier.h"

namespace polybrisk
{

void HostNotifier::Deferral::soundReplaced() noexcept
{
    if (owner != nullptr)
        setMark (owner->soundGeneration.fetch_add (1) + 1);
}

void HostNotifier::Deferral::valuesEdited() noexcept
{
    if (owner != nullptr)
        setMark (owner->soundGeneration.load());
}

void HostNotifier::flush (const std::vector<Call>& calls, bool hasMark, std::uint64_t mark)
{
    for (const auto& call : calls)
    {
        // 貯めたあとで、別の入れ替えが確定した: 残りは、その入れ替えが通知する (古い通知を、新しい状態のあとに渡さない)
        if (hasMark && soundGeneration.load() != mark)
            break;

        deliver (call);
    }
}

} // namespace polybrisk
