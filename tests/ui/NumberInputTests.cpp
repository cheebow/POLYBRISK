#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "TestHelpers.h"
#include "state/Parameters.h"

namespace
{
namespace ids = polybrisk::params::id;
using polybrisk::test::TempFolder;

/** ホストへ届く通知を数える。 */
struct HostListener final : juce::AudioProcessorListener
{
    void audioProcessorParameterChanged (juce::AudioProcessor*, int, float) override                 { ++changes; }
    void audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails&) override                 {}
    void audioProcessorParameterChangeGestureBegin (juce::AudioProcessor*, int) override              { ++gestureBegins; }
    void audioProcessorParameterChangeGestureEnd (juce::AudioProcessor*, int) override                { ++gestureEnds; }

    void reset() { changes = gestureBegins = gestureEnds = 0; }
    int changes = 0, gestureBegins = 0, gestureEnds = 0;
};

void collectSliders (juce::Component& root, std::vector<juce::Slider*>& sliders)
{
    for (auto* child : root.getChildren())
    {
        if (auto* slider = dynamic_cast<juce::Slider*> (child))
            if (std::find (sliders.begin(), sliders.end(), slider) == sliders.end())
                sliders.push_back (slider);

        collectSliders (*child, sliders);
    }
}

/** 画面にあるすべてのスライダー。Advanced のタブは、表示しているものだけが階層にいるので、1 つずつ表示して集める。 */
std::vector<juce::Slider*> allSliders (PolyBriskAudioProcessorEditor& editor)
{
    std::vector<juce::Slider*> sliders;

    for (int tab = 0; tab < PolyBriskAudioProcessorEditor::numAdvancedTabs; ++tab)
    {
        editor.showAdvancedTab (tab);
        collectSliders (editor, sliders);
    }

    return sliders;
}

juce::String shownText (juce::Slider& slider)
{
    for (auto* child : slider.getChildren())
        if (auto* label = dynamic_cast<juce::Label*> (child))
            return label->getText();

    return {};
}

/** スライダーの数値の欄に文字を打って確定する (Return を押したのと同じ経路)。 */
bool typeInto (juce::Slider& slider, const juce::String& text)
{
    for (auto* child : slider.getChildren())
        if (auto* label = dynamic_cast<juce::Label*> (child))
        {
            label->setText (text, juce::sendNotificationSync);
            return true;
        }

    return false;
}

const char* const notValues[] = { "", "   ", "abc", "12abc34", "12abc", "abc12", "1,5", "1.5.2", "--3", "nan", "NaN", "inf", "-inf",
                                  "1e999", "1e99999999999", "0x10", "12 parsecs", "dB", "%" };

/** 数値の入力: 全体が値である文字列だけを受け取り、それ以外では何も動かさない (LEGACY-004)。 */
class NumberInputTests final : public juce::UnitTest
{
public:
    NumberInputTests() : juce::UnitTest ("Number input", "numberinput") {}

    void runTest() override
    {
        beginTest ("Host text -> value: text that is not a value gives back the current value, for every float and int parameter");
        {
            const TempFolder root;
            PolyBriskAudioProcessor processor (root.folder);
            processor.getPresetManager().load (3);      // 既定値ではない値にしておく
            int checked = 0;

            for (const auto& d : polybrisk::params::all())
            {
                if (d.kind != polybrisk::params::Kind::continuous && d.kind != polybrisk::params::Kind::integer)
                    continue;

                auto* parameter = processor.getValueTreeState().getParameter (d.id);
                const float current = parameter->getValue();
                ++checked;

                for (const char* text : notValues)
                    expect (juce::exactlyEqual (parameter->getValueForText (text), current), juce::String (d.id) + " <- \"" + text + "\"");

                // 値として読める文字列: 数値だけ、単位つき、範囲の外 (端になる)
                const float middle = d.kind == polybrisk::params::Kind::integer ? std::round ((d.min + d.max) * 0.5f) : (d.min + d.max) * 0.5f;
                const float expected = parameter->convertTo0to1 (middle);
                const juce::String number (static_cast<double> (middle), 6);
                expectWithinAbsoluteError (parameter->getValueForText (number), expected, 1.0e-5f, d.id);

                if (juce::String (d.unit).isNotEmpty())
                {
                    expectWithinAbsoluteError (parameter->getValueForText (number + " " + d.unit), expected, 1.0e-5f, d.id);
                    expectWithinAbsoluteError (parameter->getValueForText ("  " + number + juce::String (d.unit).toUpperCase() + " "), expected, 1.0e-5f, d.id);
                    expect (juce::exactlyEqual (parameter->getValueForText (number + " xyz"), current), d.id);
                }
                else
                {
                    expect (juce::exactlyEqual (parameter->getValueForText (number + " %"), current), d.id);
                }

                expectEquals (parameter->getValueForText ("1e30"), 1.0f, d.id);
                expectEquals (parameter->getValueForText ("-1e30"), 0.0f, d.id);

                // ホストが表示する文字列は、打ち直すと (表示の桁の範囲で) 同じ値になる
                for (const float normalised : { 0.0f, 0.25f, 0.5f, 1.0f })
                {
                    const auto shown = parameter->getText (normalised, 64);
                    const float back = parameter->getValueForText (shown);
                    const float exact = parameter->convertTo0to1 (shown.getFloatValue());
                    expectWithinAbsoluteError (back, exact, 1.0e-6f, juce::String (d.id) + " shown as \"" + shown + "\"");
                }
            }

            expect (checked > 80);
        }

        beginTest ("Knobs: typing something that is not a value changes nothing and tells the host nothing");
        {
            const TempFolder root;
            PolyBriskAudioProcessor processor (root.folder);
            processor.getPresetManager().load (3);
            processor.getMetaState().setAdvancedView (true);
            HostListener host;
            processor.addListener (&host);

            {
                PolyBriskAudioProcessorEditor editor (processor);
                const auto sliders = allSliders (editor);
                expect (sliders.size() > 60, "sliders found: " + juce::String (static_cast<int> (sliders.size())));

                const auto stateBefore = polybrisk::test::stateAsXml (processor);
                host.reset();
                int typed = 0;

                for (auto* slider : sliders)
                {
                    const double value = slider->getValue();

                    for (const char* text : notValues)
                    {
                        typed += typeInto (*slider, text) ? 1 : 0;
                        expect (juce::exactlyEqual (slider->getValue(), value), slider->getName() + " <- \"" + text + "\"");
                    }

                    // 欄の表示は、いまの値に戻っている
                    expectEquals (shownText (*slider), slider->getTextFromValue (value));
                }

                expect (typed > 60 * 10);
                expectEquals (host.changes, 0);
                expectEquals (host.gestureBegins, 0);
                expectEquals (host.gestureEnds, 0);
                expectEquals (polybrisk::test::stateAsXml (processor), stateBefore);

                // 表示されている文字列を打ち直しても、(表示の桁の範囲で) 同じ値になる。どのノブでも
                for (auto* slider : sliders)
                    for (const double proportion : { 0.0, 0.3, 0.7, 1.0 })
                    {
                        double value = slider->proportionOfLengthToValue (proportion);

                        if (const double interval = slider->getInterval(); interval > 0.0)      // 整数のノブは、刻みに合わせた値で比べる
                            value = slider->getMinimum() + interval * std::round ((value - slider->getMinimum()) / interval);

                        const auto shown = slider->getTextFromValue (value);
                        const double back = slider->getValueFromText (shown);
                        const double tolerance = 0.006 * std::abs (value) + 0.0501;     // 表示の桁 (小数 0〜2 桁、kHz は 3 桁め) の分
                        expectWithinAbsoluteError (back, value, tolerance, "\"" + shown + "\"");
                    }
            }

            processor.removeListener (&host);
        }

        beginTest ("Knobs: values typed with and without the unit arrive as before, as one gesture");
        {
            const TempFolder root;
            PolyBriskAudioProcessor processor (root.folder);
            processor.getMetaState().setAdvancedView (true);
            HostListener host;
            processor.addListener (&host);

            {
                PolyBriskAudioProcessorEditor editor (processor);
                const auto sliders = allSliders (editor);

                // カットオフのノブと OUT のスライダーを、打った値がどのパラメーターに届くかで探す
                auto& apvts = processor.getValueTreeState();
                const auto cutoff = [&apvts] { return apvts.getRawParameterValue (ids::filterCutoff)->load(); };
                const auto gain = [&apvts] { return apvts.getRawParameterValue (ids::outputGain)->load(); };

                juce::Slider* cutoffKnob = nullptr;
                juce::Slider* gainSlider = nullptr;

                for (auto* slider : sliders)
                {
                    const float cutoffBefore = cutoff(), gainBefore = gain();
                    typeInto (*slider, "1234.5");

                    if (cutoffKnob == nullptr && ! juce::exactlyEqual (cutoff(), cutoffBefore))
                        cutoffKnob = slider;

                    typeInto (*slider, "-6");

                    if (gainSlider == nullptr && cutoffKnob != slider && ! juce::exactlyEqual (gain(), gainBefore) && std::abs (gain() + 6.0f) < 0.001f)
                        gainSlider = slider;
                }

                expect (cutoffKnob != nullptr && gainSlider != nullptr);

                if (cutoffKnob != nullptr && gainSlider != nullptr)
                {
                    const auto type = [&] (juce::Slider& slider, const char* text)
                    {
                        host.reset();
                        typeInto (slider, text);
                    };

                    type (*cutoffKnob, "440");
                    expectWithinAbsoluteError (cutoff(), 440.0f, 0.01f);
                    expectEquals (host.gestureBegins, 1);
                    expectEquals (host.gestureEnds, 1);
                    expect (host.changes >= 1);

                    type (*cutoffKnob, "880 Hz");
                    expectWithinAbsoluteError (cutoff(), 880.0f, 0.01f);
                    type (*cutoffKnob, " 1.2 kHz ");
                    expectWithinAbsoluteError (cutoff(), 1200.0f, 0.01f);
                    type (*cutoffKnob, "2.5khz");
                    expectWithinAbsoluteError (cutoff(), 2500.0f, 0.01f);
                    type (*cutoffKnob, "+1e3");
                    expectWithinAbsoluteError (cutoff(), 1000.0f, 0.01f);
                    type (*cutoffKnob, "999999");
                    expectEquals (cutoff(), polybrisk::params::find (ids::filterCutoff)->max);     // 範囲の外は端

                    // 以前は "12abc34" が 1234 Hz になった
                    type (*cutoffKnob, "500");
                    type (*cutoffKnob, "12abc34");
                    expectWithinAbsoluteError (cutoff(), 500.0f, 0.01f);
                    expectEquals (host.changes + host.gestureBegins + host.gestureEnds, 0);
                    type (*cutoffKnob, "2 kHz kHz");
                    expectWithinAbsoluteError (cutoff(), 500.0f, 0.01f);
                    type (*cutoffKnob, "500 ms");           // ほかの単位
                    expectWithinAbsoluteError (cutoff(), 500.0f, 0.01f);
                    expectEquals (host.changes + host.gestureBegins + host.gestureEnds, 0);

                    // ヘッダーの OUT (以前は "abc" が 0 dB になった)
                    type (*gainSlider, "-12 dB");
                    expectWithinAbsoluteError (gain(), -12.0f, 0.001f);
                    type (*gainSlider, "abc");
                    expectWithinAbsoluteError (gain(), -12.0f, 0.001f);
                    expectEquals (host.changes + host.gestureBegins + host.gestureEnds, 0);
                    type (*gainSlider, "3");
                    expectWithinAbsoluteError (gain(), 3.0f, 0.001f);

                    // ダブルクリックで既定値に戻る設定は、そのまま
                    expect (cutoffKnob->isDoubleClickReturnEnabled());
                    expectWithinAbsoluteError (static_cast<float> (cutoffKnob->getDoubleClickReturnValue()), polybrisk::params::find (ids::filterCutoff)->defaultValue, 0.01f);
                    expect (gainSlider->isDoubleClickReturnEnabled());
                }
            }

            processor.removeListener (&host);
        }
    }
};

NumberInputTests numberInputTests;
} // namespace
