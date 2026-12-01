#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <atomic>
#include <cstdint>
#include <vector>

namespace polybrisk
{

/** ホスト (プラグインのラッパー) への通知の中継。

    状態のロックを持ったままホストを同期的に呼ぶと、ホストがその通知の中で「状態を取得・復元している別のスレッド」を
    待つ作りの場合に、互いに待ち合って止まる (docs/MAINTENANCE_REVIEW.md R-1)。そこで、
      1. 音色全体の入れ替え (プリセットの適用、状態の復元) は、状態のロックの中で、パラメーターと APVTS まで確定する。
      2. そのあいだに出た「パラメーターが変わった」というホストへの通知だけは、ここで貯める。
      3. ロックを離してから、貯めた通知を、同じ順序・同じスレッドでホストへ渡す。
    という順にする。通知は省かず、値もこれまでと同じものを渡す。貯めているあいだに別の入れ替えが確定していたら、
    残りは渡さない (古い値を、新しい状態のあとからホストへ渡さないため。あとの入れ替えが、全パラメーターを通知し直す)。

    プロセッサーは addListener / removeListener をここへ回し、自分自身の一覧にはこの中継だけを登録する。
    パラメーター以外の通知 (ジェスチャー、表示の更新) と、貯める指定のないスレッドからの通知は、その場でそのまま渡す。 */
class HostNotifier final : public juce::AudioProcessorListener
{
public:
    HostNotifier() = default;

    void add (juce::AudioProcessorListener* listener);
    void remove (juce::AudioProcessorListener* listener);

    /** このオブジェクトが生きているあいだ、このスレッドから出たパラメーターの通知を貯め、消えるときに渡す。
        状態のロックより先に (外側のスコープで) 作ること: そうすれば、ロックを離したあとで渡される。
        入れ子にできる (同じスレッドからの再入)。 */
    class Deferral final
    {
    public:
        explicit Deferral (HostNotifier* owner);
        ~Deferral();

        /** 状態のロックの中で呼ぶ: 音色全体を入れ替えた。これより前の入れ替えが貯めた通知は、もう渡されない。 */
        void soundReplaced() noexcept;

        /** 状態のロックの中で呼ぶ: 個別の値を変えた (CC によるマクロ)。このあとに音色全体が入れ替わったら、渡さない。 */
        void valuesEdited() noexcept;

    private:
        friend class HostNotifier;
        struct Entry { juce::AudioProcessor* processor; int index; float value; };

        HostNotifier* owner = nullptr;
        Deferral* previous = nullptr;
        std::vector<Entry> pending;
        std::uint64_t generation = 0;
        bool hasGeneration = false;

        JUCE_DECLARE_NON_COPYABLE (Deferral)
    };

    void audioProcessorParameterChanged (juce::AudioProcessor* processor, int parameterIndex, float newValue) override;
    void audioProcessorChanged (juce::AudioProcessor* processor, const ChangeDetails& details) override;
    void audioProcessorParameterChangeGestureBegin (juce::AudioProcessor* processor, int parameterIndex) override;
    void audioProcessorParameterChangeGestureEnd (juce::AudioProcessor* processor, int parameterIndex) override;

private:
    juce::AudioProcessorListener* listenerAt (int index) const;
    int numListeners() const;
    void send (juce::AudioProcessor* processor, int parameterIndex, float value);

    mutable juce::CriticalSection listenerLock;     // 一覧を触るあいだだけ。通知の最中には持たない
    juce::Array<juce::AudioProcessorListener*> listeners;
    std::atomic<std::uint64_t> soundGeneration { 0 };

    JUCE_DECLARE_NON_COPYABLE (HostNotifier)
};

} // namespace polybrisk
