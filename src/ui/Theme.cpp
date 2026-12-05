#include "ui/Theme.h"

namespace polybrisk::ui
{

void drawLogoMark (juce::Graphics& g, juce::Rectangle<float> area)
{
    const float size = juce::jmin (area.getWidth(), area.getHeight());
    const auto box = area.withSizeKeepingCentre (size, size);

    g.setGradientFill (juce::ColourGradient (juce::Colour (0xff2a2d4a), box.getX(), box.getY(),
                                             colours::background, box.getRight(), box.getBottom(), false));
    g.fillRoundedRectangle (box, size * 0.22f);

    // 3 本の鋸歯状波を少しずつずらして重ねる
    const juce::Colour waveColours[] = { colours::violet, colours::cyan, colours::accent };
    const float offsets[] = { -0.09f, 0.0f, 0.09f };

    for (int i = 0; i < 3; ++i)
    {
        juce::Path wave;
        const float left = box.getX() + size * 0.16f;
        const float width = size * 0.68f;
        const float middle = box.getCentreY() + size * offsets[i];
        const float height = size * 0.17f;
        const int teeth = 3;

        wave.startNewSubPath (left, middle + height);
        for (int t = 0; t < teeth; ++t)
        {
            const float x1 = left + width * static_cast<float> (t + 1) / teeth;
            wave.lineTo (x1, middle - height);
            if (t + 1 < teeth)
                wave.lineTo (x1, middle + height);
        }

        g.setColour (waveColours[i].withAlpha (i == 2 ? 1.0f : 0.75f));
        g.strokePath (wave, juce::PathStrokeType (size * 0.055f, juce::PathStrokeType::mitered, juce::PathStrokeType::rounded));
    }
}

kit::Theme theme()
{
    auto t = kit::Theme::series ("POLYBRISK", colours::accent, colours::accentHot);
    t.accentGradientStart = colours::accentWarm;
    t.onAccent = juce::Colours::white;          // 選択中のボタン・メニューの選択の字
    t.background = colours::background;
    t.panel = colours::panel;
    t.panelRaised = colours::panelLight;
    t.outline = colours::outline;
    t.text = colours::text;
    t.textSecondary = colours::textDim;
    t.meterLow = colours::cyan;
    t.meterMid = colours::accentWarm;
    t.meterHigh = colours::accentHot;
    return t;
}

kit::Interaction interaction()
{
    kit::Interaction i;
    i.dragPixels = 220;
    i.fineDragPixels = 1400;
    i.doubleClick = kit::Interaction::DoubleClick::resetToDefault;
    i.altClickResets = false;       // Option クリックは JUCE が扱う (Option だけのとき。Option + Shift はドラッグ)
    i.contextMenu = false;
    i.rightClickDrags = true;
    return i;
}

kit::MeterScale meterScale()
{
    kit::MeterScale m;
    m.minDb = -48.0f;
    m.midDb = -9.0f;
    m.highDb = -2.0f;
    m.limitLevel = 0.8f;
    m.decay = 0.83f;
    return m;
}

LookAndFeel::LookAndFeel() : kit::LookAndFeel (polybrisk::ui::theme())
{
    interaction = polybrisk::ui::interaction();
}

void LookAndFeel::drawRotarySlider (juce::Graphics& g, int x, int y, int width, int height, float sliderPos,
                                    float rotaryStartAngle, float rotaryEndAngle, juce::Slider& slider)
{
    const auto bounds = juce::Rectangle<int> (x, y, width, height).toFloat().reduced (4.0f);
    const float radius = juce::jmin (bounds.getWidth(), bounds.getHeight()) * 0.5f;
    const auto centre = bounds.getCentre();
    const float angle = rotaryStartAngle + sliderPos * (rotaryEndAngle - rotaryStartAngle);
    const float thickness = juce::jmax (2.5f, radius * 0.16f);
    const float alpha = slider.isEnabled() ? 1.0f : 0.35f;

    juce::Path track;
    track.addCentredArc (centre.x, centre.y, radius - thickness * 0.5f, radius - thickness * 0.5f, 0.0f, rotaryStartAngle, rotaryEndAngle, true);
    g.setColour (colours::outline.withAlpha (alpha));
    g.strokePath (track, juce::PathStrokeType (thickness, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    // 中央が基準のノブ (バイポーラ) は、中央から値までを塗る
    const bool bipolar = slider.getMinimum() < 0.0 && slider.getMaximum() > 0.0;
    const float from = bipolar ? rotaryStartAngle + static_cast<float> (slider.valueToProportionOfLength (0.0)) * (rotaryEndAngle - rotaryStartAngle)
                               : rotaryStartAngle;

    juce::Path value;
    value.addCentredArc (centre.x, centre.y, radius - thickness * 0.5f, radius - thickness * 0.5f, 0.0f,
                         juce::jmin (from, angle), juce::jmax (from, angle), true);
    g.setGradientFill (juce::ColourGradient (colours::accentWarm.withAlpha (alpha), bounds.getX(), bounds.getBottom(),
                                             colours::accentHot.withAlpha (alpha), bounds.getRight(), bounds.getY(), false));
    g.strokePath (value, juce::PathStrokeType (thickness, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    const float inner = radius - thickness * 1.6f;
    g.setColour (colours::panelLight.withAlpha (alpha));
    g.fillEllipse (centre.x - inner, centre.y - inner, inner * 2.0f, inner * 2.0f);

    juce::Path pointer;
    pointer.addRoundedRectangle (-thickness * 0.3f, -inner, thickness * 0.6f, inner * 0.55f, thickness * 0.3f);
    g.setColour (colours::text.withAlpha (alpha));
    g.fillPath (pointer, juce::AffineTransform::rotation (angle).translated (centre.x, centre.y));
}

void LookAndFeel::drawLinearSlider (juce::Graphics& g, int x, int y, int width, int height, float sliderPos, float,
                                    float, juce::Slider::SliderStyle style, juce::Slider& slider)
{
    if (style != juce::Slider::LinearHorizontal && style != juce::Slider::LinearBar)
    {
        juce::LookAndFeel_V4::drawLinearSlider (g, x, y, width, height, sliderPos, 0.0f, 0.0f, style, slider);
        return;
    }

    const auto track = juce::Rectangle<float> (static_cast<float> (x), static_cast<float> (y) + static_cast<float> (height) * 0.5f - 2.5f,
                                               static_cast<float> (width), 5.0f);
    g.setColour (colours::outline);
    g.fillRoundedRectangle (track, 2.5f);

    const bool bipolar = slider.getMinimum() < 0.0 && slider.getMaximum() > 0.0;
    const float zero = bipolar ? static_cast<float> (x) + static_cast<float> (width) * static_cast<float> (slider.valueToProportionOfLength (0.0))
                               : static_cast<float> (x);
    g.setColour (colours::accent);
    g.fillRoundedRectangle (juce::Rectangle<float> (juce::jmin (zero, sliderPos), track.getY(), std::abs (sliderPos - zero), 5.0f), 2.5f);
    g.setColour (colours::text);
    g.fillEllipse (sliderPos - 6.0f, track.getCentreY() - 6.0f, 12.0f, 12.0f);
}

void LookAndFeel::drawTabButton (juce::TabBarButton& button, juce::Graphics& g, bool isMouseOver, bool)
{
    auto area = button.getActiveArea().toFloat().reduced (2.0f, 3.0f);
    const bool front = button.isFrontTab();

    g.setColour (front ? colours::panelLight : (isMouseOver ? colours::panel.brighter (0.08f) : colours::panel));
    g.fillRoundedRectangle (area, 6.0f);

    if (front)
    {
        g.setColour (colours::accent);
        g.fillRoundedRectangle (area.removeFromBottom (3.0f).reduced (10.0f, 0.0f), 1.5f);
    }

    g.setColour (front ? colours::text : colours::textDim);
    g.setFont (font (14.0f, true));
    g.drawText (button.getButtonText(), button.getActiveArea(), juce::Justification::centred);
}

} // namespace polybrisk::ui
