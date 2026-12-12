#pragma once

#include <juce_audio_utils/juce_audio_utils.h>

#include "PluginProcessor.h"
#include "ui/Theme.h"

#include <cheebow/audio/ui/About.h>
#include "ui/Views.h"

/** POLYBRISK のエディター (SPEC §9 / §13)。
    Simple と Advanced は同じ APVTS / MetaState を見ているだけなので、切り替えても音は変わらない。
    ウインドウは縦横比を保って拡大縮小でき、中身は基準サイズからのスケールで描く。 */
class PolyBriskAudioProcessorEditor final : public juce::AudioProcessorEditor,
                                            public juce::DragAndDropContainer,   // Mod Matrix のソースのチップ → ノブ
                                            public polybrisk::ui::ModHost,
                                            private juce::Timer
{
public:
    static constexpr int numAdvancedTabs = polybrisk::ui::AdvancedView::numTabs;

    explicit PolyBriskAudioProcessorEditor (PolyBriskAudioProcessor&);
    ~PolyBriskAudioProcessorEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    // スクリーンショット・テスト用
    void showAdvancedTab (int index);
    void showSimpleForTests();
    void showBrowser (bool show);
    polybrisk::ui::AdvancedView& getAdvancedView() noexcept { return advancedView; }
    polybrisk::ui::SimpleView& getSimpleView() noexcept { return simpleView; }

    // ModHost: ノブのリングとメニューは、ここからルートと今の変調の値を読む (D-096)
    polybrisk::MetaState& modMeta() override { return polyBrisk.getMetaState(); }
    float modLiveSum (polybrisk::mod::Dest dest) const override { return polyBrisk.getModSum (dest); }
    std::uint32_t modUiTicks() const override { return polyBrisk.getModUiTicks(); }
    bool modNoteSounds() const override { return polyBrisk.getModNoteSounds(); }
    bool modEditable() const override { return shownAdvanced; }
    void presentModMenu (juce::PopupMenu menu, juce::Component& target) override
    {
        if (onModMenuForTests != nullptr)
            onModMenuForTests (menu);
        else
            ModHost::presentModMenu (std::move (menu), target);
    }

    /** テスト用: ノブとチップのメニューを、画面に出さずに受け取る。 */
    std::function<void (juce::PopupMenu&)> onModMenuForTests;

    // ノブごとのルートの編集のポップアップ (件数の印から。PS-002 R33) と、Matrix の行への移動
    void showModRoutes (polybrisk::ui::ParamKnob&) override;
    void showModRouteInMatrix (int route) override;
    polybrisk::ui::kit::ModRoutePopupLauncher& modRoutePopup() noexcept { return routePopup; }

    // ソースの側の一覧 (チップの件数の印から。PS-002 R34) と、行き先のノブへの移動 (R35)
    void showModSourceRoutes (polybrisk::mod::Source, juce::Component& chip) override;
    bool closeModRoutes() override;
    polybrisk::ui::kit::ModRoutePopup::Callbacks sourceRoutePopupCallbacks (polybrisk::mod::Source);
    /** 行き先のノブのある場所。tab は Advanced のタブ (ノブがなければ -1)。knob は、今その場所に出ているときだけ。 */
    struct ModDestPlace
    {
        int tab = -1;
        polybrisk::ui::ParamKnob* knob = nullptr;
        bool shownNow = false;      // そのタブを開けば見える (波形などの条件で隠れていない)
        juce::String text;          // 一覧に出す場所 ("Filter & Mod - Filter"、"Matrix only" など)
    };
    ModDestPlace modDestPlace (polybrisk::mod::Dest);
    /** そのルートの行き先のタブを開き、ノブを短い間だけ強調する。値は変えない。移動できたら true。 */
    bool goToModRoute (int route);
    polybrisk::ui::kit::ModJumpHighlight& modJumpHighlight() noexcept { return jumpHighlight; }

    /** About (ロゴと製品名をクリック。Kit D-119): 版、ビルドの種別、形式、ライセンス、アップデートの確認 (押したときだけ)。 */
    static polybrisk::ui::kit::ProductInfo productInfo (juce::AudioProcessor::WrapperType);
    void showAbout (polybrisk::ui::kit::FetchFunction fetch = polybrisk::ui::kit::fetchHttps);
    polybrisk::ui::kit::AboutLauncher& aboutLauncher() noexcept { return about; }
    juce::Button& aboutButton() noexcept { return logoButton; }
    /** Escape: ソースのフォーカスを解除する (選んでいるときだけ受ける。ほかのキーはホストのもの)。 */
    bool releaseModFocus();

    /** focused がキーボードフォーカスを受け取ったとき、フォーカスの移し先を返す (移さなくてよければ nullptr)。
        この画面の中の、文字の入力欄でも受け皿でもない部品なら、受け皿を返す (D-076)。 */
    juce::Component* focusTargetFor (juce::Component* focused);

private:
    /** 基準サイズで配置する中身。エディターはこれを拡大縮小して表示する。 */
    class Content final : public juce::Component
    {
    public:
        explicit Content (PolyBriskAudioProcessorEditor& e) : owner (e) {}
        void paint (juce::Graphics&) override;
        void resized() override;
        // Escape: ルートの一覧が出ていれば閉じる。なければ、ソースのフォーカスを解除する (どちらもなければ受けない)
        bool keyPressed (const juce::KeyPress& key) override { return key == juce::KeyPress::escapeKey && (owner.closeModRoutes() || owner.releaseModFocus()); }

    private:
        PolyBriskAudioProcessorEditor& owner;
    };

    void timerCallback() override;
    void setAdvanced (bool advanced);
    void layoutContent();
    int baseHeight() const noexcept { return 700 + (showKeyboard ? keyboardHeight : 0); }

    static constexpr int baseWidth = 1040;
    static constexpr int headerHeight = 54;
    static constexpr int keyboardHeight = 84;
    static constexpr int wheelWidth = 34;           // ホイール 1 本の幅
    static constexpr int wheelAreaWidth = 2 * wheelWidth + 16;
    static constexpr int lowestKey = 21, highestKey = 108;   // A0..C8 の 88 鍵
    static constexpr int whiteKeys = 52;

    PolyBriskAudioProcessor& polyBrisk;
    polybrisk::ui::LookAndFeel lookAndFeel;
    bool showKeyboard = false;

    Content content { *this };
    juce::TextButton previous { "<" }, next { ">" }, presetName, save { "Save" }, simpleTab { "SIMPLE" }, advancedTab { "ADVANCED" };
    polybrisk::ui::ValueSlider outputGain;
    juce::Label outputLabel;
    polybrisk::ui::OutputMeter outputMeter;     // OUT のスライダーの下の細いメーター
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> outputAttachment;
    polybrisk::ui::SimpleView simpleView;
    polybrisk::ui::AdvancedView advancedView;
    polybrisk::ui::PresetBrowser browser;
    juce::MidiKeyboardComponent keyboard;
    polybrisk::ui::PerformanceWheel bendWheel { polybrisk::ui::PerformanceWheel::Kind::pitchBend, "BEND" };
    polybrisk::ui::PerformanceWheel modWheel { polybrisk::ui::PerformanceWheel::Kind::modulation, "MOD" };
    polybrisk::ui::kit::AboutButton logoButton { "POLYBRISK" };
    polybrisk::ui::kit::AboutLauncher about;
    polybrisk::ui::kit::ModRoutePopupLauncher routePopup;
    polybrisk::ui::kit::ModJumpHighlight jumpHighlight;
    juce::String shownPresetName;
    juce::String saveArmedId, saveArmedRevision;    // Save の確認待ち: 対象の音色と、置き換えることになる版
    bool shownAdvanced = false;

    // ツールチップを表示する (0.1.1 には無く、ボタンに付けたツールチップが出なかった。D-087)
    juce::TooltipWindow tooltips { this, 600 };
    // ホストのキー操作を横取りしない (D-076): キーを受け取るのは文字の入力欄だけ。ほかの部品がフォーカスを受け取ったら、
    // キーを処理しない content へすぐに移す。最後に作り、最初に壊す (見張る部品より短く生きる)
    std::unique_ptr<polybrisk::ui::kit::KeyboardFocusGuard> focusGuard;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PolyBriskAudioProcessorEditor)
};
