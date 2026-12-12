#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include "state/MetaState.h"
#include "state/Parameters.h"
#include "synth/ModMatrix.h"
#include "ui/Theme.h"

#include <cheebow/audio/ui/Controls.h>
#include <cheebow/audio/ui/Focus.h>
#include <cheebow/audio/ui/Widgets.h>

#include <array>
#include <functional>
#include <memory>
#include <vector>

/** パラメーターに結び付いた基本コントロール (ノブ・選択・トグル) と、それらを並べるセクション。
    UI は APVTS と state 層だけを使い、DSP には触れない (CLAUDE.md ルール 5)。 */
namespace polybrisk::ui
{

/** ドラッグ・Shift で微調整・ダブルクリックで既定値・数値入力ができるスライダー (SPEC §13)。
    CheebowAudioKit の ValueSlider: 操作 (ドラッグの量、Shift、ダブルクリック、右クリック) は LookAndFeel の
    interaction() から読む (ui/Theme.h。0.1.1 の FineSlider と同じ操作)。既定値へ戻す処理は onReset に設定する。
    Option クリックで既定値は、JUCE の setDoubleClickReturnValue による (Option だけを押したとき)。 */
using ValueSlider = kit::ValueSlider;

/** ダブルクリックで、スライダーを value へ戻す。0.1.1 (juce::Slider の setDoubleClickReturnValue) と同じ処理:
    ジェスチャー (スライダーのドラッグの開始と終了) の中で setValue する。値がいまと同じなら、ホストへは何も送らない
    (パラメーターの値の比較は、JUCE と同じくスライダーの値で行う)。 */
inline void resetLikeJuce (juce::Slider& slider, double value)
{
    if (slider.getMinimum() <= value && value <= slider.getMaximum())
    {
        const juce::Slider::ScopedDragNotification drag (slider);
        slider.setValue (value, juce::sendNotificationSync);
    }
}

/** style と数値の欄の位置を設定する (juce::Slider の、style を取るコンストラクターと同じ状態にする)。 */
inline void setStyle (ValueSlider& slider, juce::Slider::SliderStyle style, juce::Slider::TextEntryBoxPosition box)
{
    slider.setSliderStyle (style);
    slider.setTextBoxStyle (box, false, 80, 20);
}

// --- Mod Matrix の画面の入口 (D-096、SPEC §7.8 / §9.2) ---------------------------------------------------
// ドラッグ & ドロップ、ノブの右クリックのメニュー、Matrix の一覧は、どれも MetaState の同じルートを編集する
// (画面の部品は、ルートの状態を自分で持たない)。

/** ドラッグの中身: "mod-source:<ソースの ID>"。 */
inline const juce::String modSourceDragPrefix { "mod-source:" };

/** 新しいルートの Amount (ドロップ、メニューからの追加)。Polarity は、ソースの自然な範囲。 */
inline constexpr float defaultRouteAmount = 0.25f;

/** パラメーターの値を、ノブの下の表示と同じ書き方にする ("9.00 kHz"、"30.0 %")。 */
juce::String formatParameterValue (const params::Definition& definition, double value);

/** そのパラメーターのノブが受け持つ行き先 (なければ none)。 */
mod::Dest modDestForParameter (juce::StringRef parameterId) noexcept;

/** ソース → 行き先のルートを足す。同じ組のルートが既にあれば、その位置を返す (足さない)。
    作れない組 (Macro → Macro、none) と、一杯のときは -1。 */
int addModRoute (MetaState& meta, mod::Source source, mod::Dest dest);

/** ルートの効き方を短く書く ("±6.0 st"、"+3.0 oct"、"+25 % of range")。 */
juce::String describeModRoute (const mod::Route& route);

class ParamKnob;

/** ノブのリングとメニューが使う、画面の側の窓口。エディターが実装し、ノブは親をたどって見つける。
    エディターのタイマーが refreshModKnobs() を呼び、表示中のノブがリングを描き直す (変わったときだけ)。 */
class ModHost
{
public:
    virtual ~ModHost() = default;

    virtual MetaState& modMeta() = 0;

    /** 行き先への今の変調の合計 (Σ Amount × ソース)。オーディオスレッドが書いた値を読むだけ。 */
    virtual float modLiveSum (mod::Dest dest) const = 0;

    /** オーディオスレッドの処理の回数と、鳴っている音があるか (今の値の点を出すか決める。PS-002 R20)。 */
    virtual std::uint32_t modUiTicks() const { return 0; }
    virtual bool modNoteSounds() const { return false; }

    /** ルートを編集できる画面か (Advanced)。Simple では、リングと一覧の表示だけ。 */
    virtual bool modEditable() const = 0;

    /** メニューを出す。既定は、target のそばに非同期で出す。エディターは、テストのために差し替えられる。 */
    virtual void presentModMenu (juce::PopupMenu menu, juce::Component& target);

    void registerKnob (ParamKnob& knob);
    void unregisterKnob (ParamKnob& knob);
    void refreshModKnobs();
    /** nowMs: 今の時刻 (テストは時刻を渡す)。点は、オーディオが動いていて (0.5 秒以内に処理があった)、値が動いている
        (音が鳴っている、または値がノブの値からずれている) ときだけ出す。ゼロを横切るときに点滅しないよう 0.3 秒残す。 */
    void refreshModKnobs (juce::uint32 nowMs);

    const std::vector<mod::Route>& modRoutes() const noexcept { return routes; }
    bool modLiveRunning() const noexcept { return liveRunning; }
    bool modLiveNote() const noexcept { return liveNote; }
    juce::uint32 modLiveNow() const noexcept { return liveNow; }

private:
    std::vector<ParamKnob*> knobs;
    std::vector<mod::Route> routes;     // refreshModKnobs のときの写し
    std::uint32_t seenTicks = 0;
    juce::uint32 ticksChangedAt = 0, liveNow = 0;
    bool ticksSeen = false, liveRunning = false, liveNote = false;
};

/** ノブのスライダー: 右クリック (Control クリック) で onContextMenu を呼ぶ。true が返れば、その押下はメニューに使った
    (ドラッグにしない)。未設定か false なら、これまでどおりの操作 (右ボタンでもドラッグできる)。 */
class ModSlider final : public kit::ValueSlider
{
public:
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;

    std::function<bool()> onContextMenu;

private:
    bool usedForMenu = false;
};

/** 連続値・整数パラメーター用のノブ。名前を上、値を下に表示する。
    Mod Matrix の行き先になるノブは、ソースのチップのドロップを受け、変調の範囲と今の値をリングで示す。
    ルートを編集できる画面では、リングの上にルートごとのつまみ (量の端 = 基準値 + Amount) を出す。つまみを上下に
    ドラッグすると、そのルートの Amount が変わる (Shift で細かく。シリーズ共通の規則 PS-002 R31)。今の値の点は小さく
    塗りつぶした点、つまみは大きめの輪で、見分けられる。 */
class ParamKnob final : public juce::Component, public juce::DragAndDropTarget
{
public:
    ParamKnob (juce::AudioProcessorValueTreeState& apvts, const char* parameterId, const juce::String& labelText, int size = 60);
    ~ParamKnob() override;

    void paintOverChildren (juce::Graphics&) override;
    void parentHierarchyChanged() override;

    /** このノブが受け持つ Mod Matrix の行き先 (なければ none)。 */
    mod::Dest modDest() const noexcept { return dest; }

    /** リングの表示を更新する (ModHost から)。変わったときだけ描き直す。 */
    void refreshModulation (const ModHost& host);

    /** リングの今の状態 (テスト用): 表示中か、基準値からの下側・上側の幅 (正規化)、今の変調の合計。 */
    struct Handle
    {
        int route = -1;      // ルートの位置
        float amount = 0.0f; // 基準値からのつまみの位置 (正規化) = そのルートの Amount
    };

    struct Ring
    {
        bool shown = false;
        float low = 0.0f, high = 0.0f, live = 0.0f;
        bool liveShown = false;      // 今の値の点を出すか (オーディオが動いていて、値が動いているときだけ)
        std::vector<Handle> handles; // ルートを編集できる画面だけ
    };

    Ring ring() const noexcept { return shownRing; }

    /** pos (このノブの座標) にあるつまみのルート (重なれば上に描いたもの)。なければ -1。 */
    int handleAt (juce::Point<float> pos) const;
    juce::Point<float> handlePoint (int route) const;
    int activeHandle() const noexcept { return dragRoute >= 0 ? dragRoute : hoverRoute; }

    /** つまみのドラッグ (つまみの層とテストから)。dy: 押した位置から下へ動いた量 (px)。 */
    void beginHandleDrag (int route);
    void handleDragged (float dy, bool fine);
    void endHandleDrag();
    static constexpr float handlePixelsPerUnit = 200.0f; // 上へ 200 px で +100 % (Shift で 1/5)
    juce::String handleText (int route) const;

    /** 右クリックのメニューを組み立てる (表示は ModSlider の onContextMenu から)。ModHost がなければ空。 */
    juce::PopupMenu buildContextMenu();

    bool isInterestedInDragSource (const SourceDetails&) override;
    void itemDragEnter (const SourceDetails&) override;
    void itemDragExit (const SourceDetails&) override;
    void itemDropped (const SourceDetails&) override;

    void setLabelText (const juce::String& text) { label.setText (text, juce::dontSendNotification); }
    void resized() override;

    int preferredWidth() const noexcept { return juce::jmax (knobSize + 14, 70); }
    int preferredHeight() const noexcept { return knobSize + 38; }

    ModSlider slider;

private:
    void setDropHover (bool shouldShow);
    void setRouteAmount (int route, float amount);

    struct RingGeometry
    {
        juce::Point<float> centre;
        float radius = 0.0f, start = 0.0f, end = 0.0f;
        float angleAt (float proportion) const { return start + juce::jlimit (0.0f, 1.0f, proportion) * (end - start); }
        juce::Point<float> pointAt (float proportion) const { return centre.getPointOnCircumference (radius, angleAt (proportion)); }
    };
    RingGeometry ringGeometry() const;
    float storedProportion() const;
    struct HandleLayer;
    friend struct HandleLayer;
    std::unique_ptr<HandleLayer> handleLayer;
    int hoverRoute = -1, dragRoute = -1;
    juce::uint32 liveMovedAt = 0;  // 今の値が最後に動いた時刻 (0: まだ)
    float dragAmount = 0.0f, dragLastDy = 0.0f;
    mod::Route dragged; // ドラッグ中のルート (同じ位置が別のルートになっていたら書かない)

    juce::Label label;
    int knobSize;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attachment;
    juce::String parameterId;
    mod::Dest dest = mod::Dest::none;
    ModHost* host = nullptr;
    Ring shownRing;
    bool dropHover = false;
};

/** 1 行に並ぶコントロールの共通の寸法。ラベルは上端、操作部の中心はノブの中心、値の表示は下端にそろえる。 */
namespace row
{
inline constexpr int height = 98;        // ノブ 1 個分 (ラベル 16 + ノブ 64 + 値 18)
inline constexpr int labelHeight = 16;
inline constexpr int centreY = 48;       // ノブの中心
inline constexpr int valueTop = 80;      // 値の表示の上端
inline constexpr int valueHeight = 18;
} // namespace row

/** 選択肢パラメーター用のコンボボックス。 */
class ParamChoice final : public juce::Component
{
public:
    ParamChoice (juce::AudioProcessorValueTreeState& apvts, const char* parameterId, const juce::String& labelText, int width = 118);

    void resized() override;
    int preferredWidth() const noexcept { return boxWidth; }
    int preferredHeight() const noexcept { return row::height; }

    /** ユーザーが選び直したときだけ呼ばれる (ホストやプリセットによる変更では呼ばれない)。 */
    std::function<void (int)> onUserChange;

    juce::ComboBox box;

private:
    juce::Label label;
    int boxWidth;
    juce::RangedAudioParameter& parameter;
    juce::ParameterAttachment attachment;
};

/** 縦型のスイッチ (上が ON)。ON の色は TextButton::buttonOnColourId を使う。 */
class SwitchButton final : public juce::Button
{
public:
    SwitchButton() : juce::Button ({}) { setClickingTogglesState (true); }

    /** ON の色。muted のあいだは彩度と明るさを落とす (ON だが、いまは効いていないことを示す)。 */
    juce::Colour onColour() const
    {
        const auto colour = findColour (juce::TextButton::buttonOnColourId);
        return muted ? colour.withMultipliedSaturation (0.22f).withMultipliedBrightness (0.62f) : colour;
    }

    void setMuted (bool shouldBeMuted)
    {
        if (muted != shouldBeMuted)
        {
            muted = shouldBeMuted;
            repaint();
        }
    }

    bool isMuted() const noexcept { return muted; }
    void paintButton (juce::Graphics&, bool highlighted, bool down) override;

private:
    bool muted = false;
};

/** ON/OFF パラメーター用のスイッチ。名前を上、スイッチを中央、ON / OFF の表示を下に置く。 */
class ParamToggle final : public juce::Component
{
public:
    ParamToggle (juce::AudioProcessorValueTreeState& apvts, const char* parameterId, const juce::String& text, int width = 74);

    void paint (juce::Graphics&) override;
    void resized() override;
    int preferredWidth() const noexcept { return buttonWidth; }
    int preferredHeight() const noexcept { return row::height; }

    /** ON でも効いていない状態 (FX の一括バイパス中など) として、色を落として表示する。 */
    void setMuted (bool shouldBeMuted)
    {
        if (button.isMuted() != shouldBeMuted)
        {
            button.setMuted (shouldBeMuted);
            repaint();
        }
    }

    SwitchButton button;

private:
    juce::Label label;
    int buttonWidth;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> attachment;
};

/** パラメーターに結び付かない部品 (パターン選択など) に、ほかのコントロールと同じ位置のラベルを付ける。 */
class LabeledControl final : public juce::Component
{
public:
    LabeledControl (const juce::String& labelText, juce::Component& childToShow, int childHeight = 26);

    void resized() override;

private:
    juce::Label label;
    juce::Component& child;
    int childHeight;
};

/** ADSR の形を描く表示 (操作はノブで行う)。時間はノブの位置に比例した幅で描く。 */
class EnvelopeDisplay final : public juce::Component
{
public:
    EnvelopeDisplay (juce::AudioProcessorValueTreeState& apvts, const char* attackId, const char* decayId,
                     const char* sustainId, const char* releaseId);

    void paint (juce::Graphics&) override;

    /** 表示を更新する (タイマーから呼ぶ)。変化がなければ再描画しない。 */
    void refresh();

private:
    std::array<juce::RangedAudioParameter*, 4> parameters {};
    std::array<float, 4> shown { -1.0f, -1.0f, -1.0f, -1.0f };
};

/** タイトル付きのパネル。追加したコントロールを左から順に並べ、幅に収まらなければ折り返す。 */
class Section final : public juce::Component
{
public:
    explicit Section (const juce::String& titleText) : title (titleText) {}

    ParamKnob& knob (juce::AudioProcessorValueTreeState& apvts, const char* parameterId, const juce::String& labelText);
    ParamChoice& choice (juce::AudioProcessorValueTreeState& apvts, const char* parameterId, const juce::String& labelText, int width = 118);
    ParamToggle& toggle (juce::AudioProcessorValueTreeState& apvts, const char* parameterId, const juce::String& text, int width = 74);

    /** 任意のコンポーネントを並びに加える (所有はしない)。width が 0 以下なら行の幅いっぱいに広げる。 */
    void addCustom (juce::Component& component, int width, int height);

    /** 幅 width で並べたときに必要な高さ。 */
    int heightFor (int width) const;

    void paint (juce::Graphics&) override;
    void resized() override;

    /** タイトルと中身の間を 6 px 詰める (行の多いページを、スクロールなしで収めるため。FX タブ。D-096 (20))。 */
    void setCompactTitle (bool compact) { contentTop = compact ? titleHeight - 2 : titleHeight + 4; }

    static constexpr int titleHeight = 26;
    static constexpr int padding = 10;
    static constexpr int rowUnit = row::height;   // 1 行の高さ。背の低い部品はノブの中心にそろえる

private:
    struct Item
    {
        juce::Component* component;
        int width, height;
    };

    template <typename Layout>
    int flow (int width, Layout&& place) const;

    juce::String title;
    std::vector<Item> items;
    std::vector<std::unique_ptr<juce::Component>> owned;
    int contentTop = titleHeight + 4;
};

// --- ホスト (DAW) のキー操作を横取りしないための仕組み (D-076) ---------------------------------------------
// JUCE のボタンと選択欄は、クリックするとキーボードフォーカスを受け取り、そのあとの Return や矢印キーを自分で
// 処理する (ボタンが押し直される、選択が切り替わる)。プラグインでは、それがホストのキー操作の横取りになる。
// 方針: キーを受け取ってよいのは文字の入力欄だけ。ほかの部品がフォーカスを受け取ったら、エディターがすぐに
// 「受け皿」へ移す (PolyBriskAudioProcessorEditor::globalFocusChanged)。受け皿はキーを処理しないので、ホストへ渡る。
//
// 部品ごとに setWantsKeyboardFocus (false) を設定する方法は採らない: JUCE は、有効 / 無効の切り替えや見た目の
// 更新のたびにその設定を元に戻し (Label、ComboBox)、表示していないタブの部品は階層にいないので設定も届かない。

// 仕組みは CheebowAudioKit の共通 UI (cheebow/audio/ui/Focus.h。POLYBRISK から取り出したもの)。エディターは
// KeyboardFocusGuard を持つ。名前はこれまでどおり polybrisk::ui からも使える。
using kit::isFocusSink;
using kit::markAsFocusSink;
using kit::mayHoldKeyboardFocus;
using kit::releaseKeysAfterTextEntry;

/** ヘッダーの OUT の下に置く、細いステレオの出力メーター (D-071)。
    左右 1 本ずつの横棒で、目盛りは -48〜0 dB。ピークを表示し、時間とともに下がる。
    安全用リミッターが効く大きさ (約 -2 dBFS 以上) になると、OUT の下に LIMIT と出す。操作はできない (クリックは下の部品へ通す)。 */
class OutputMeter final : public juce::Component
{
public:
    OutputMeter() { setInterceptsMouseClicks (false, false); }

    /** 新しいピーク (0..1) を渡す。タイマーの周期ごとに呼ぶ。表示が変わったときだけ描き直す。 */
    void push (float left, float right);

    /** 棒を描く範囲の左端 (自分の座標)。これより左は LIMIT の表示に使う。 */
    void setBarLeft (int x) { barLeft = x; }

    float shownLevel (int channel) const noexcept { return level[channel == 0 ? 0 : 1]; }
    bool limitShown() const noexcept;

    void paint (juce::Graphics&) override;

private:
    float level[2] {};
    int barLeft = 0;
};

/** 画面内鍵盤の横に置くホイール (ピッチベンド / モジュレーション)。Standalone 用 (D-067)。
    ピッチベンドは中央が 0 で、マウスを離すと中央へ戻る。モジュレーションは下端が 0 で、離した位置に残る。
    値は onChange で通知する (ベンド: -1..1、モジュレーション: 0..1)。パラメーターではない。 */
using PerformanceWheel = kit::PerformanceWheel;   // CheebowAudioKit の共通 UI。モジュレーションの色はエディターが cyan にする

} // namespace polybrisk::ui
