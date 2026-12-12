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

/** ソースのチップの列 (Advanced の下端)。チップをノブへドラッグするとルートができる。
    クリックすると、そのソースを選ぶ (ソースのフォーカス。PS-002 R32): そのソースのルートのあるノブとリングが強く出て、
    リングのつまみはそのソースのルートだけを変える。左端の ALL、同じチップをもう一度、Escape で解除する。
    右クリックすると、行き先のメニューが出る (0.2.0 の最初の試用版まではクリック)。
    チップの右上の数は、そのソースの Matrix のルートの数 (Off のルートも数える。固定の変調は数えない。どのタブの行き先も)。
    数をクリックすると、そのソースの全部のルート (行き先) の一覧が出る (PS-002 R34)。数の上で押してから動かすと、ドラッグになる。
    ドラッグ中は、チップの上に 1 行の文を出す (落とすとどうなるか、落とせない理由、ルートの数と上限。PS-002 R18)。 */
class ModSourceBar final : public juce::Component
{
public:
    explicit ModSourceBar (PolyBriskAudioProcessor&);

    void paint (juce::Graphics&) override;
    void paintOverChildren (juce::Graphics&) override;
    void resized() override;
    void refresh();

    /** ドラッグ中の文 (空 = ドラッグしていない)。 */
    void setDragStatus (const juce::String& text);
    const juce::String& dragStatus() const noexcept { return status; }

    /** チップと ALL のクリック (テスト用。マウスの操作と同じ経路)。 */
    void clickSource (mod::Source source);
    void clickAll();
    /** 件数の印のクリック: そのソースのルートの一覧を出す (ルートがなければ何もしない)。 */
    void clickBadge (mod::Source source);
    /** そのソースの Matrix のルートの数 (Off も数える)。チップの印に出している数。 */
    int routeCount (mod::Source source) const;
    /** チップの中の、件数の印の押せる場所 (チップの座標。印がなければ空)。 */
    juce::Rectangle<int> badgeHitArea (mod::Source source);
    juce::Component* chipFor (mod::Source source);
    juce::Component& allChip() noexcept { return all; }

    static constexpr int height = 34;

    /** チップのメニュー (行き先の一覧) を組み立てる。 */
    juce::PopupMenu buildDestinationMenu (mod::Source source);

private:
    class Chip final : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        Chip (ModSourceBar& o, mod::Source s);   // s = none: 左端の ALL

        void paint (juce::Graphics&) override;
        void mouseEnter (const juce::MouseEvent& e) override { mouseMove (e); repaint(); }
        void mouseExit (const juce::MouseEvent&) override { overBadge = false; repaint(); }
        void mouseMove (const juce::MouseEvent&) override;
        void mouseDown (const juce::MouseEvent&) override;
        void mouseDrag (const juce::MouseEvent&) override;
        void mouseUp (const juce::MouseEvent&) override;

        ModSourceBar& owner;
        mod::Source source;
        float live = 0.0f;
        int count = 0;                 // このソースの Matrix のルートの数 (Off も)
        bool used = false, dragging = false, menuClick = false;
        bool overBadge = false, badgePress = false;
    };

    ModHost* findHost();
    void showDestinationMenu (Chip&);

    PolyBriskAudioProcessor& processor;
    Chip all;
    std::vector<std::unique_ptr<Chip>> chips;
    juce::String status;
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

    static constexpr int rowHeight = 27, headerHeight = 22, footerHeight = 40;
    /** 16 行と、その下の Add route の行が入る高さ。Modulation タブの Matrix の画面は、これより低くしない (スクロールしない)。 */
    static constexpr int fullHeight = headerHeight + mod::maxRoutes * rowHeight + footerHeight;

    /** 足したばかりの行 (短い間だけ明るくする。なければ -1)。 */
    int highlightedRow() const noexcept { return highlightRow; }
    /** その行を短い間だけ明るくする (ノブのポップアップの Matrix のボタンから)。 */
    void highlight (int row);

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
    int numShownRows() const noexcept { return juce::jmax (0, shownCount); }

private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override { sync(); }
    void sync();
    void commit (int index);

    PolyBriskAudioProcessor& processor;
    std::array<std::unique_ptr<Row>, mod::maxRoutes> rows;
    juce::TextButton add { "+ Add route" }, clear { "Clear all" };
    juce::Label count;
    std::vector<mod::Route> shown;
    int shownCount = -1;     // -1: まだ一度も同期していない (最初の同期では、行を明るくしない)
    bool syncing = false;
    int highlightRow = -1;
    juce::uint32 highlightStart = 0;
    static constexpr juce::uint32 highlightMs = 1500;
};

/** 固定の変調 (Matrix を通らない作り付けの配線) の一覧。読むだけ。
    1 行に、経路、その設定のある場所 (タブ › セクション › ノブ)、いまの値、効いているか (効かなければ理由)。 */
class FixedRoutesView final : public juce::Component
{
public:
    explicit FixedRoutesView (PolyBriskAudioProcessor&);

    void paint (juce::Graphics&) override;
    void refresh();

    struct Line
    {
        juce::String route, where, value, status;
        bool active = false;

        bool operator== (const Line& o) const noexcept
        {
            return route == o.route && where == o.where && value == o.value && status == o.status && active == o.active;
        }
        bool operator!= (const Line& o) const noexcept { return ! (*this == o); }
    };

    static constexpr int noteHeight = 26, headerHeight = 22, lineHeight = 24;
    static constexpr int numLines = 18;
    static constexpr int fullHeight = noteHeight + headerHeight + numLines * lineHeight;

    /** いま表示している行 (テスト用)。 */
    const std::vector<Line>& lines() const noexcept { return shownLines; }

private:
    std::vector<Line> build() const;

    PolyBriskAudioProcessor& processor;
    std::vector<Line> shownLines;
};

} // namespace polybrisk::ui
