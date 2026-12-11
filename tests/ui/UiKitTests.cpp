#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "TestHelpers.h"
#include "state/Parameters.h"
#include "ui/Controls.h"

#include <CoreFoundation/CoreFoundation.h>

namespace
{
namespace ids = polybrisk::params::id;
namespace ui = polybrisk::ui;
namespace kit = cheebow::audio::ui;
using polybrisk::test::TempFolder;

struct HostListener final : juce::AudioProcessorListener
{
    void audioProcessorParameterChanged (juce::AudioProcessor*, int, float) override    { ++changes; }
    void audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails&) override    {}
    void audioProcessorParameterChangeGestureBegin (juce::AudioProcessor*, int) override { ++begins; }
    void audioProcessorParameterChangeGestureEnd (juce::AudioProcessor*, int) override   { ++ends; }
    void reset() { changes = begins = ends = 0; }
    int changes = 0, begins = 0, ends = 0;
};

template <typename T>
void collect (juce::Component& c, std::vector<T*>& out)
{
    if (auto* t = dynamic_cast<T*> (&c)) out.push_back (t);
    for (auto* child : c.getChildren()) collect (*child, out);
}

juce::MouseEvent mouse (juce::Component& c, juce::Point<float> pos, juce::Point<float> downPos, juce::ModifierKeys mods, int clicks = 1)
{
    const auto now = juce::Time::getCurrentTime();
    return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), pos, mods, juce::MouseInputSource::defaultPressure,
                             juce::MouseInputSource::defaultOrientation, juce::MouseInputSource::defaultRotation, juce::MouseInputSource::defaultTiltX,
                             juce::MouseInputSource::defaultTiltY, &c, &c, now, downPos, now, clicks, pos != downPos);
}

/** 押して、上へ dy 動かして、離す。 */
void dragUp (juce::Slider& s, float dy, juce::ModifierKeys mods)
{
    const auto at = s.getLocalBounds().toFloat().getCentre();
    s.mouseDown (mouse (s, at, at, mods));
    s.mouseDrag (mouse (s, at.translated (0.0f, -dy), at, mods));
    s.mouseUp (mouse (s, at.translated (0.0f, -dy), at, juce::ModifierKeys (mods.getRawFlags() & ~juce::ModifierKeys::allMouseButtonModifiers)));
}

void doubleClick (juce::Slider& s)
{
    const auto at = s.getLocalBounds().toFloat().getCentre();
    const juce::ModifierKeys left (juce::ModifierKeys::leftButtonModifier);
    s.mouseDown (mouse (s, at, at, left));
    s.mouseUp (mouse (s, at, at, {}));
    s.mouseDown (mouse (s, at, at, left, 2));
    s.mouseDoubleClick (mouse (s, at, at, left, 2));
    s.mouseUp (mouse (s, at, at, {}, 2));
}

void typeInto (juce::Slider& slider, const juce::String& text)
{
    for (auto* child : slider.getChildren())
        if (auto* label = dynamic_cast<juce::Label*> (child))
            label->setText (text, juce::sendNotificationSync);
}

int countColour (const juce::Image& image, juce::Colour colour)
{
    int n = 0;
    for (int y = 0; y < image.getHeight(); ++y)
        for (int x = 0; x < image.getWidth(); ++x)
            if (image.getPixelAt (x, y).withAlpha (1.0f) == colour) ++n;
    return n;
}

/** 共通 UI (CheebowAudioKit::juce_ui) に移した部分 (D-087): テーマと LookAndFeel、ノブとスライダーの操作、ツールチップ、
    メーター、ホイール、インスタンスごとの画面の状態。キーボードフォーカスは KeyboardFocusTests、数値の入力は
    NumberInputTests が確かめる。 */
class UiKitTests final : public juce::UnitTest
{
public:
    UiKitTests() : juce::UnitTest ("Common UI (CheebowAudioKit)", "ui") {}

    void runTest() override
    {
        beginTest ("The editor uses the Kit's LookAndFeel with POLYBRISK's theme and interaction");
        {
            TempFolder root;
            PolyBriskAudioProcessor processor (root.folder);
            PolyBriskAudioProcessorEditor editor (processor);
            auto* lf = dynamic_cast<kit::LookAndFeel*> (&editor.getLookAndFeel());
            expect (lf != nullptr);

            if (lf != nullptr)
            {
                const auto& t = lf->theme();
                expect (t.productName == "POLYBRISK");
                expect (t.accent == ui::colours::accent && t.accentGradientStart == ui::colours::accentWarm && t.accentPartner == ui::colours::accentHot);
                expect (t.onAccent == juce::Colours::white);
                expect (t.panelRaised == ui::colours::panelLight && t.textSecondary == ui::colours::textDim);
                expect (t.meterLow == ui::colours::cyan && t.meterMid == ui::colours::accentWarm && t.meterHigh == ui::colours::accentHot);

                const auto& i = lf->interaction;
                expectEquals (i.dragPixels, 220);
                expectEquals (i.fineDragPixels, 1400);
                expect (i.doubleClick == kit::Interaction::DoubleClick::resetToDefault);
                expect (! i.altClickResets, "Option-click is JUCE's (Option alone), as in 0.1.1");
                expect (! i.contextMenu && i.rightClickDrags, "no menu; the right button drags, as in 0.1.1");
                expect (lf->findColour (juce::TextButton::textColourOnId) == juce::Colours::white);
                expect (lf->findColour (juce::PopupMenu::highlightedTextColourId) == juce::Colours::white);
            }

            const auto m = ui::meterScale();
            expectEquals (m.minDb, -48.0f);
            expectEquals (m.midDb, -9.0f);
            expectEquals (m.highDb, -2.0f);
            expectEquals (m.limitLevel, 0.8f);
            expectEquals (m.decay, 0.83f);
        }

        beginTest ("Tooltips: the editor has a TooltipWindow, and it finds the tips of the controls that have one");
        {
            TempFolder root;
            PolyBriskAudioProcessor processor (root.folder);
            PolyBriskAudioProcessorEditor editor (processor);
            editor.showBrowser (true);
            std::vector<juce::TooltipWindow*> windows;
            collect (editor, windows);
            expectEquals (static_cast<int> (windows.size()), 1);

            std::vector<juce::Component*> all;
            collect (editor, all);
            int tips = 0;

            for (auto* c : all)
                if (auto* client = dynamic_cast<juce::SettableTooltipClient*> (c); client != nullptr && client->getTooltip().isNotEmpty())
                    ++tips;

            // TooltipWindow::getTipFor は、前面のプロセスでしか文を返さない (JUCE)。テストのプロセスは前面にならないので、
            // 窓がエディターの中にあり、ツールチップを持つ部品がその中にあることまでを確かめる
            if (! windows.empty())
                expect (windows.front()->getParentComponent() == &editor);
            expect (tips >= 3, "the browser's Clear, Init and Lock buttons have tips");
        }

        beginTest ("Knobs: drag 220 px, Shift 1400 px, the right button opens the menu (D-096), Option-click and double-click = default (one gesture), unreadable text changes nothing");
        {
            TempFolder root;
            PolyBriskAudioProcessor processor (root.folder);
            PolyBriskAudioProcessorEditor editor (processor);    // LookAndFeel と操作の設定
            ui::ParamKnob knob (processor.getValueTreeState(), ids::ampSustain, "Sustain");
            editor.addAndMakeVisible (knob);
            knob.setBounds (0, 0, knob.preferredWidth(), knob.preferredHeight());
            auto& s = knob.slider;
            auto* parameter = processor.getValueTreeState().getParameter (ids::ampSustain);
            expect (parameter != nullptr);
            if (parameter == nullptr)
                return;

            HostListener host;
            processor.addListener (&host);
            const juce::ModifierKeys left (juce::ModifierKeys::leftButtonModifier);
            const auto proportion = [&] { return s.valueToProportionOfLength (s.getValue()); };
            const auto startAt = [&] (double p) { s.setValue (s.proportionOfLengthToValue (p), juce::sendNotificationSync); host.reset(); };

            startAt (0.5);
            dragUp (s, 22.0f, left);
            expectWithinAbsoluteError (proportion(), 0.6, 0.01);
            expectEquals (host.begins, 1);
            expectEquals (host.ends, 1);

            startAt (0.5);
            dragUp (s, 140.0f, left.withFlags (juce::ModifierKeys::shiftModifier));
            expectWithinAbsoluteError (proportion(), 0.6, 0.01);

            // 右ボタン: エディターの中のノブは、メニュー (既定値・値の入力・モジュレーション) を出し、値は動かない (D-096)。
            // 0.1.2 までは、右ボタンでもドラッグできた
            int menus = 0;
            editor.onModMenuForTests = [&menus] (juce::PopupMenu&) { ++menus; };
            startAt (0.5);
            dragUp (s, 22.0f, juce::ModifierKeys (juce::ModifierKeys::rightButtonModifier));
            expectWithinAbsoluteError (proportion(), 0.5, 1.0e-6, "the right button does not drag");
            expectEquals (menus, 1, "the right button opens the menu");
            expectEquals (host.begins + host.changes, 0);

            // そのあとの左ボタンのドラッグは、ふつうに効く
            startAt (0.5);
            dragUp (s, 22.0f, left);
            expectWithinAbsoluteError (proportion(), 0.6, 0.01);
            expectEquals (menus, 1);

            const auto defaultValue = static_cast<double> (parameter->convertFrom0to1 (parameter->getDefaultValue()));
            startAt (0.9);
            dragUp (s, 30.0f, left.withFlags (juce::ModifierKeys::altModifier));
            expectWithinAbsoluteError (s.getValue(), defaultValue, 1.0e-4);
            expectEquals (host.begins, 1, "Option-click: one gesture");
            expectEquals (host.ends, 1);

            startAt (0.9);
            dragUp (s, 30.0f, left.withFlags (juce::ModifierKeys::altModifier | juce::ModifierKeys::shiftModifier));
            expect (std::abs (s.getValue() - defaultValue) > 1.0e-3, "Option + Shift is not Option alone: no reset (as in 0.1.1)");

            startAt (0.9);
            doubleClick (s);
            expectWithinAbsoluteError (s.getValue(), defaultValue, 1.0e-4);
            expectEquals (parameter->getValue(), parameter->getDefaultValue());

            for (const char* text : { "abc", "12abc", "", " ", "nan" })
            {
                startAt (0.9);
                const auto before = parameter->getValue();
                typeInto (s, text);
                expectEquals (parameter->getValue(), before, juce::String ("typed '") + text + "'");
                expectEquals (host.changes + host.begins + host.ends, 0, juce::String ("typed '") + text + "': nothing sent to the host");
            }

            startAt (0.9);
            typeInto (s, "25");
            expectWithinAbsoluteError (s.getValue(), 25.0, 1.0e-4);
            expectEquals (host.begins, 1);
            expectEquals (host.ends, 1);
            expect (! s.getWantsKeyboardFocus());
            processor.removeListener (&host);
            editor.removeChildComponent (&knob);
        }

        beginTest ("Output meter: rises at once, falls by 0.83 per tick, caps at 2, shows LIMIT from 0.8");
        {
            ui::OutputMeter meter;
            meter.push (0.5f, 0.25f);
            expectEquals (meter.shownLevel (0), 0.5f);
            expectEquals (meter.shownLevel (1), 0.25f);
            meter.push (0.0f, 0.0f);
            expectWithinAbsoluteError (meter.shownLevel (0), 0.5f * 0.83f, 1.0e-6f);
            meter.push (10.0f, 0.0f);
            expectEquals (meter.shownLevel (0), 2.0f);
            expect (meter.limitShown());
            meter.push (0.0f, 0.0f);
            meter.push (0.0f, 0.0f);
            meter.push (0.0f, 0.0f);
            meter.push (0.0f, 0.0f);
            meter.push (0.0f, 0.0f);
            expect (meter.shownLevel (0) < 0.8f && ! meter.limitShown());
        }

        beginTest ("Standalone: the modulation wheel is cyan, the bend wheel orange");
        {
            TempFolder root;
            juce::AudioProcessor::setTypeOfNextNewPlugin (juce::AudioProcessor::wrapperType_Standalone);
            PolyBriskAudioProcessor processor (root.folder);
            juce::AudioProcessor::setTypeOfNextNewPlugin (juce::AudioProcessor::wrapperType_Undefined);
            PolyBriskAudioProcessorEditor editor (processor);
            std::vector<ui::PerformanceWheel*> wheels;
            collect (editor, wheels);
            expectEquals (static_cast<int> (wheels.size()), 2);
            if (wheels.size() == 2)
            {
                wheels[0]->setDisplayValue (0.8f);
                wheels[1]->setDisplayValue (0.8f);
                const auto bend = wheels[0]->createComponentSnapshot (wheels[0]->getLocalBounds(), true, 1.0f);
                const auto mod = wheels[1]->createComponentSnapshot (wheels[1]->getLocalBounds(), true, 1.0f);
                expectGreaterThan (countColour (bend, ui::colours::accent), 20);
                expectGreaterThan (countColour (mod, ui::colours::cyan), 20);
                expectEquals (countColour (mod, ui::colours::accentHot), 0);
            }
        }

        beginTest ("Two instances keep their own view and values; editors can be made and destroyed repeatedly");
        {
            TempFolder rootA ("a"), rootB ("b");
            PolyBriskAudioProcessor a (rootA.folder), b (rootB.folder);
            {
                PolyBriskAudioProcessorEditor ea (a), eb (b);
                ea.showAdvancedTab (2);
                expect (a.getMetaState().isAdvancedView());
                expect (! b.getMetaState().isAdvancedView());

                const auto valuesOf = [] (PolyBriskAudioProcessor& p)
                {
                    juce::Array<float> values;
                    for (auto* parameter : p.getParameters()) values.add (parameter->getValue());
                    return values;
                };
                const auto beforeA = valuesOf (a), beforeB = valuesOf (b);
                std::vector<ui::ParamKnob*> knobs;
                collect (ea, knobs);
                expect (! knobs.empty());
                for (auto* k : knobs)
                    k->slider.setValue (k->slider.getMinimum(), juce::sendNotificationSync);
                expect (valuesOf (a) != beforeA, "A's knobs moved A");
                expect (valuesOf (b) == beforeB, "B is untouched");

                eb.showBrowser (true);
                std::vector<ui::PresetBrowser*> browsersA;
                collect (ea, browsersA);
                for (auto* br : browsersA)
                    expect (! br->isVisible());
            }

            for (int i = 0; i < 24; ++i)
            {
                auto editor = std::make_unique<PolyBriskAudioProcessorEditor> (i % 2 == 0 ? a : b);
                if (i % 3 == 0) editor->showAdvancedTab (i % PolyBriskAudioProcessorEditor::numAdvancedTabs);
                if (i % 4 == 0) editor->showBrowser (true);
                editor->setSize (editor->getWidth() * 3 / 2, editor->getHeight() * 3 / 2);
            }

            CFRunLoopRunInMode (kCFRunLoopDefaultMode, 0.2, false);    // 破棄の後に届く非同期の呼び出し
            expect (true);
        }
    }
};

static UiKitTests uiKitTests;
} // namespace
