#pragma once

#include "PluginProcessor.h"
#include "ui/Controls.h"

/** Modulation タブの部品 (D-096、SPEC §7.8 / §9.2): ソースのチップ、LFO の波形の表示、Matrix の一覧、固定の変調の一覧。
    どれも MetaState のルートとパラメーターを読み書きするだけで、自分の状態を持たない。 */
namespace polybrisk::ui
{

/** そのルートが今の設定で音に効かない理由 (効くなら空)。Matrix の一覧に出す。 */
juce::String modRouteProblem (const mod::Route& route, juce::AudioProcessorValueTreeState& apvts);

/** LFO の波形を 2 周期ぶん描く表示。今の値 (オーディオスレッドが書いた値) を右端の棒で示す。 */
class LfoDisplay final : public juce::Component
{
public:
    LfoDisplay (juce::AudioProcessorValueTreeState& apvts, const char* waveParameterId);

    void paint (juce::Graphics&) override;

    /** タイマーから呼ぶ。live は -1..+1 (ルートで使われていないときは 0)。変化がなければ再描画しない。 */
    void refresh (float live);

private:
    std::atomic<float>* wave = nullptr;
    int shownWave = -1;
    float shownLive = 0.0f;
};

/** ソースのチップの列 (Advanced の下端)。チップをノブへドラッグするとルートができる。クリックすると、行き先のメニューが出る。 */
class ModSourceBar final : public juce::Component
{
public:
    explicit ModSourceBar (PolyBriskAudioProcessor&);

    void paint (juce::Graphics&) override;
    void resized() override;
    void refresh();

    static constexpr int height = 34;

    /** チップのメニュー (行き先の一覧) を組み立てる。 */
    juce::PopupMenu buildDestinationMenu (mod::Source source);

private:
    class Chip final : public juce::Component
    {
    public:
        Chip (ModSourceBar& o, mod::Source s) : owner (o), source (s) {}

        void paint (juce::Graphics&) override;
        void mouseDrag (const juce::MouseEvent&) override;
        void mouseUp (const juce::MouseEvent&) override;

        ModSourceBar& owner;
        mod::Source source;
        float live = 0.0f;
        bool used = false, dragging = false;
    };

    PolyBriskAudioProcessor& processor;
    std::vector<std::unique_ptr<Chip>> chips;
};

/** Matrix の一覧: 16 行。Source・Destination・Amount・Polarity・On・削除と、効き方 (または効かない理由)。 */
class ModMatrixEditor final : public juce::Component, private juce::ChangeListener
{
public:
    explicit ModMatrixEditor (PolyBriskAudioProcessor&);
    ~ModMatrixEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    /** タイマーから呼ぶ: 効かない理由 (パラメーターで変わる) を更新する。 */
    void refresh();

    static constexpr int rowHeight = 27, headerHeight = 22;
    /** いまの行数で必要な高さ (行がなければ、案内の 1 行ぶん)。 */
    int heightNeeded() const noexcept { return headerHeight + juce::jmax (1, shownCount) * rowHeight + 40; }

    /** 行の部品 (テスト用)。 */
    struct Row
    {
        juce::TextButton on { "On" }, polarity, remove { "x" };
        juce::ComboBox source, dest;
        ValueSlider amount;
        juce::Label note;
    };

    Row& row (int index) { return *rows[static_cast<size_t> (index)]; }
    juce::TextButton& addButton() noexcept { return add; }
    int numShownRows() const noexcept { return shownCount; }

private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override { sync(); }
    void sync();
    void commit (int index);

    PolyBriskAudioProcessor& processor;
    std::array<std::unique_ptr<Row>, mod::maxRoutes> rows;
    juce::TextButton add { "+ Add route" }, clear { "Clear all" };
    juce::Label count;
    std::vector<mod::Route> shown;
    int shownCount = 0;
    bool syncing = false;
};

/** 固定の変調 (Matrix を通らない作り付けの配線) の一覧。読むだけ。量は、いまのパラメーターの値。 */
class FixedRoutesView final : public juce::Component
{
public:
    explicit FixedRoutesView (PolyBriskAudioProcessor&);

    void paint (juce::Graphics&) override;
    void refresh();

    static constexpr int preferredHeight = 132;

    /** いま表示している行 (テスト用)。 */
    const juce::StringArray& lines() const noexcept { return shownLines; }

private:
    juce::StringArray build() const;

    PolyBriskAudioProcessor& processor;
    juce::StringArray shownLines;
};

} // namespace polybrisk::ui
