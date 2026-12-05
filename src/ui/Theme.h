#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <cheebow/audio/ui/Meter.h>
#include <cheebow/audio/ui/Theme.h>

/** POLYBRISK の配色と LookAndFeel (SPEC §13: ダーク基調。配色は assets/branding と共通、D-013)。
    土台は CheebowAudioKit の共通 UI (cheebow::audio::ui。D-087): 色はテーマ (theme())、ノブとスライダーの操作は
    Interaction、メーターの目盛りは MeterScale。POLYBRISK の形のままにするものだけを、ここで描く
    (ノブ、横のスライダー、タブ)。 */
namespace polybrisk::ui
{
namespace kit = cheebow::audio::ui;

namespace colours
{
inline const juce::Colour background { 0xff12131c };
inline const juce::Colour panel { 0xff1b1d2b };
inline const juce::Colour panelLight { 0xff262940 };
inline const juce::Colour outline { 0xff34385a };
inline const juce::Colour text { 0xffe8e9f3 };
inline const juce::Colour textDim { 0xff9a9db8 };
inline const juce::Colour accent { 0xffff6a3c };      // オレンジ
inline const juce::Colour accentWarm { 0xffffd23c };  // イエロー
inline const juce::Colour accentHot { 0xffff3c8e };   // ピンク
inline const juce::Colour cyan { 0xff3cd6ff };
inline const juce::Colour violet { 0xff8a6bff };
} // namespace colours

inline juce::Font font (float height, bool bold = false)
{
    return juce::Font (juce::FontOptions (height, bold ? juce::Font::bold : juce::Font::plain));
}

/** ロゴマーク (デチューンした鋸歯状波が重なるモチーフ) を area いっぱいに描く。 */
void drawLogoMark (juce::Graphics& g, juce::Rectangle<float> area);

/** POLYBRISK のテーマ: 塗りは橙、ノブの弧と製品名は黄 → ピンク、選択中のボタンの字は白。
    メーターは cyan → 黄 (-9 dB) → ピンク (-2 dB)。 */
kit::Theme theme();

/** ノブとスライダーの操作 (0.1.1 と同じ): ドラッグ 220 px、Shift で 1400 px、ダブルクリックで既定値、
    Option (Alt) クリックで既定値 (JUCE の規則: Option だけを押したとき。setDoubleClickReturnValue で設定する)、
    右クリックのメニューなし (右ボタンでもふつうにドラッグできる)。 */
kit::Interaction interaction();

/** 出力メーターの目盛り: -48..0 dB、-9 / -2 dB で色が変わる、LIMIT は 0.8 (安全用リミッターのしきい値)、落ち方 0.83。 */
kit::MeterScale meterScale();

class LookAndFeel final : public kit::LookAndFeel
{
public:
    LookAndFeel();

    // ノブ: 弧は bounds の左下 (黄) から右上 (ピンク) へのグラデーション。範囲が 0 をまたぐノブは 0 の位置から塗る。
    // ポインターを乗せても明るくしない、フォーカスの輪なし (Kit の形と違うので、POLYBRISK の形で描く)
    void drawRotarySlider (juce::Graphics&, int x, int y, int width, int height, float sliderPos,
                           float rotaryStartAngle, float rotaryEndAngle, juce::Slider&) override;
    // 横のスライダー: 塗りは常に橙、つまみは常に本文の色。範囲が 0 をまたぐものは 0 の位置から塗る
    void drawLinearSlider (juce::Graphics&, int x, int y, int width, int height, float sliderPos, float minSliderPos,
                           float maxSliderPos, juce::Slider::SliderStyle, juce::Slider&) override;
    // タブ: 選択中の下線は橙の単色
    void drawTabButton (juce::TabBarButton&, juce::Graphics&, bool isMouseOver, bool isMouseDown) override;
};

} // namespace polybrisk::ui
