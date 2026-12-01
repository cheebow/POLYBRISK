#include "state/HostNotifier.h"

namespace polybrisk
{

namespace
{
// このスレッドでいま通知を貯めているもの (入れ子は previous でたどる)
thread_local HostNotifier::Deferral* activeDeferral = nullptr;
} // namespace

void HostNotifier::add (juce::AudioProcessorListener* listener)
{
    const juce::ScopedLock sl (listenerLock);
    listeners.addIfNotAlreadyThere (listener);
}

void HostNotifier::remove (juce::AudioProcessorListener* listener)
{
    const juce::ScopedLock sl (listenerLock);
    listeners.removeFirstMatchingValue (listener);
}

juce::AudioProcessorListener* HostNotifier::listenerAt (int index) const
{
    const juce::ScopedLock sl (listenerLock);
    return listeners[index];
}

int HostNotifier::numListeners() const
{
    const juce::ScopedLock sl (listenerLock);
    return listeners.size();
}

void HostNotifier::send (juce::AudioProcessor* processor, int parameterIndex, float value)
{
    // JUCE と同じ順 (後ろから)。通知の中で一覧が変わってもよいように、1 つずつ取り出す
    for (int i = numListeners(); --i >= 0;)
        if (auto* l = listenerAt (i))
            l->audioProcessorParameterChanged (processor, parameterIndex, value);
}

void HostNotifier::audioProcessorParameterChanged (juce::AudioProcessor* processor, int parameterIndex, float newValue)
{
    for (auto* d = activeDeferral; d != nullptr; d = d->previous)
    {
        if (d->owner == this)
        {
            d->pending.push_back ({ processor, parameterIndex, newValue });
            return;
        }
    }

    send (processor, parameterIndex, newValue);
}

void HostNotifier::audioProcessorChanged (juce::AudioProcessor* processor, const ChangeDetails& details)
{
    for (int i = numListeners(); --i >= 0;)
        if (auto* l = listenerAt (i))
            l->audioProcessorChanged (processor, details);
}

void HostNotifier::audioProcessorParameterChangeGestureBegin (juce::AudioProcessor* processor, int parameterIndex)
{
    for (int i = numListeners(); --i >= 0;)
        if (auto* l = listenerAt (i))
            l->audioProcessorParameterChangeGestureBegin (processor, parameterIndex);
}

void HostNotifier::audioProcessorParameterChangeGestureEnd (juce::AudioProcessor* processor, int parameterIndex)
{
    for (int i = numListeners(); --i >= 0;)
        if (auto* l = listenerAt (i))
            l->audioProcessorParameterChangeGestureEnd (processor, parameterIndex);
}

HostNotifier::Deferral::Deferral (HostNotifier* ownerIn)
    : owner (ownerIn)
{
    if (owner == nullptr)
        return;

    previous = activeDeferral;
    activeDeferral = this;
}

void HostNotifier::Deferral::soundReplaced() noexcept
{
    if (owner == nullptr)
        return;

    generation = owner->soundGeneration.fetch_add (1) + 1;
    hasGeneration = true;
}

void HostNotifier::Deferral::valuesEdited() noexcept
{
    if (owner == nullptr)
        return;

    generation = owner->soundGeneration.load();
    hasGeneration = true;
}

HostNotifier::Deferral::~Deferral()
{
    if (owner == nullptr)
        return;

    // 先に「貯める」のをやめる: ここから先の通知 (ホストが通知の中で呼び返したものを含む) は、その場で渡る
    activeDeferral = previous;

    for (const auto& entry : pending)
    {
        // 貯めたあとで、別の入れ替えが確定した: 残りは、その入れ替えが通知する (古い通知を、新しい状態のあとに渡さない)
        if (hasGeneration && owner->soundGeneration.load() != generation)
            break;

        owner->send (entry.processor, entry.index, entry.value);
    }
}

} // namespace polybrisk
