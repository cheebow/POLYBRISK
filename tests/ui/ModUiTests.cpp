#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "TestHelpers.h"
#include "state/Parameters.h"
#include "ui/Controls.h"
#include "ui/ModUi.h"

#include <cstring>
#include <set>

/** Mod Matrix の画面 (D-096、SPEC §9.2): リング、ドラッグ & ドロップ、ノブの右クリックのメニュー、Matrix の一覧、
    効かない理由、固定の変調の一覧。どの入口も MetaState の同じルートを編集する。 */
namespace
{
namespace ids = polybrisk::params::id;
namespace ui = polybrisk::ui;
namespace mod = polybrisk::mod;
using mod::Dest;
using mod::Source;
using polybrisk::test::TempFolder;
using polybrisk::test::TimedMidi;

template <typename T>
void collect (juce::Component& c, std::vector<T*>& out)
{
    if (auto* t = dynamic_cast<T*> (&c)) out.push_back (t);
    for (auto* child : c.getChildren()) collect (*child, out);
}

/** いま表示しているタブの中の、その行き先のノブ。 */
/** マウスの左ボタンで押して離す (ボタンの本物のクリックと同じ経路。triggerClick は非同期なので使わない)。 */
void clickButton (juce::Button& b)
{
    const auto at = b.getLocalBounds().toFloat().getCentre();
    const auto event = [&b, at] (juce::ModifierKeys mods)
    {
        const auto now = juce::Time::getCurrentTime();
        return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), at, mods, juce::MouseInputSource::defaultPressure,
                                 juce::MouseInputSource::defaultOrientation, juce::MouseInputSource::defaultRotation, juce::MouseInputSource::defaultTiltX,
                                 juce::MouseInputSource::defaultTiltY, &b, &b, now, at, now, 1, false);
    };
    auto& c = static_cast<juce::Component&> (b);    // Button のマウスの関数は protected。Component として呼ぶ
    c.mouseEnter (event ({}));
    c.mouseDown (event (juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier)));
    c.mouseUp (event ({}));
}

ui::ParamKnob* knobFor (juce::Component& root, Dest dest)
{
    std::vector<ui::ParamKnob*> knobs;
    collect (root, knobs);

    for (auto* knob : knobs)
        if (knob->modDest() == dest && knob->isShowing())
            return knob;

    // ウィンドウに載っていないエディター: 親をたどって、見えているタブの中のノブ
    const auto visible = [] (const juce::Component& component)
    {
        for (auto* c = &component; c != nullptr && c->getParentComponent() != nullptr; c = c->getParentComponent())
            if (! c->isVisible())
                return false;

        return true;
    };

    for (auto* knob : knobs)
        if (knob->modDest() == dest && visible (*knob))
            return knob;

    for (auto* knob : knobs)
        if (knob->modDest() == dest)
            return knob;

    return nullptr;
}

struct MenuEntry
{
    juce::String path;
    bool enabled = false, ticked = false;
    std::function<void()> action;
};

void flatten (const juce::PopupMenu& menu, const juce::String& prefix, std::vector<MenuEntry>& out)
{
    for (juce::PopupMenu::MenuItemIterator it (menu); it.next();)
    {
        const auto& item = it.getItem();

        if (item.isSeparator)
            continue;

        const auto path = prefix + item.text;
        out.push_back ({ path, item.isEnabled, item.isTicked, item.action });

        if (item.subMenu != nullptr)
            flatten (*item.subMenu, path + " / ", out);
    }
}

std::vector<MenuEntry> flatten (const juce::PopupMenu& menu)
{
    std::vector<MenuEntry> out;
    flatten (menu, {}, out);
    return out;
}

const MenuEntry* find (const std::vector<MenuEntry>& entries, const juce::String& endsWith)
{
    for (const auto& e : entries)
        if (e.path.endsWith (endsWith))
            return &e;

    return nullptr;
}

juce::DragAndDropTarget::SourceDetails dragOf (Source source, juce::Component& from)
{
    return { ui::modSourceDragPrefix + mod::info (source).id, &from, {} };
}

void setParam (PolyBriskAudioProcessor& processor, const char* parameterId, float realValue)
{
    auto* param = processor.getValueTreeState().getParameter (parameterId);
    param->setValueNotifyingHost (param->convertTo0to1 (realValue));
}

class ModUiTests final : public juce::UnitTest
{
public:
    ModUiTests() : juce::UnitTest ("Mod Matrix UI (rings, drag and drop, knob menu, matrix, reasons, fixed routes)", "ui") {}

    void runTest() override
    {
        beginTest ("Every destination that names a knob has that knob somewhere in the Advanced view; the new tab is there");
        {
            TempFolder root;
            PolyBriskAudioProcessor processor (root.folder);
            PolyBriskAudioProcessorEditor editor (processor);
            expectEquals (PolyBriskAudioProcessorEditor::numAdvancedTabs, 7);
            std::set<int> found;

            // 波形を Pulse にして、Pulse Width のノブも出す
            setParam (processor, ids::oscA.wave, 2.0f);
            setParam (processor, ids::oscB.wave, 2.0f);

            for (int tab = 0; tab < PolyBriskAudioProcessorEditor::numAdvancedTabs; ++tab)
            {
                editor.showAdvancedTab (tab);
                std::vector<ui::ParamKnob*> knobs;
                collect (editor, knobs);

                for (auto* knob : knobs)
                    found.insert (static_cast<int> (knob->modDest()));
            }

            for (const auto& info : mod::dests)
                if (info.parameterId != nullptr)
                    expect (found.count (static_cast<int> (info.dest)) == 1, info.id);

            expect (ui::modDestForParameter (ids::outputGain) == Dest::none && ui::modDestForParameter (ids::presetLevel) == Dest::none
                    && ui::modDestForParameter (ids::delayTime) == Dest::none && ui::modDestForParameter (ids::ampAttack) == Dest::none);
            expect (ui::modDestForParameter (ids::oscA.semitone) == Dest::oscAPitch && ui::modDestForParameter (ids::macros[2]) == Dest::macro3);
        }

        beginTest ("Ring: shows the range of the effective routes to the knob (bipolar both ways, unipolar one way), nothing otherwise");
        {
            TempFolder root;
            PolyBriskAudioProcessor processor (root.folder);
            PolyBriskAudioProcessorEditor editor (processor);
            editor.showAdvancedTab (1);
            auto* cutoff = knobFor (editor, Dest::cutoff);
            auto* resonance = knobFor (editor, Dest::resonance);
            expect (cutoff != nullptr && resonance != nullptr);

            if (cutoff == nullptr || resonance == nullptr)
                return;

            editor.refreshModKnobs();
            expect (! cutoff->ring().shown && ! resonance->ring().shown);

            auto& meta = processor.getMetaState();
            meta.addModRoute ({ Source::lfo2, Dest::cutoff, 0.3f, true, true });
            meta.addModRoute ({ Source::velocity, Dest::cutoff, -0.2f, false, true });
            meta.addModRoute ({ Source::modWheel, Dest::cutoff, 0.1f, false, true });
            meta.addModRoute ({ Source::aftertouch, Dest::cutoff, 0.9f, false, false });       // Off: 数えない
            meta.addModRoute ({ Source::macro1, Dest::resonance, 0.0f, false, true });         // Amount 0: 数えない
            editor.refreshModKnobs();

            expect (cutoff->ring().shown);
            expectWithinAbsoluteError (cutoff->ring().low, -0.5f, 1.0e-5f);
            expectWithinAbsoluteError (cutoff->ring().high, 0.4f, 1.0e-5f);
            expect (! resonance->ring().shown);

            // 描いても落ちない (リングあり・なし、ドロップの強調)
            const auto image = editor.createComponentSnapshot (editor.getLocalBounds(), true, 1.0f);
            expect (image.isValid());

            meta.clearModRoutes();
            editor.refreshModKnobs();
            expect (! cutoff->ring().shown);

            // Simple でも、リングは出る (編集はできない)
            meta.addModRoute ({ Source::lfo2, Dest::macro1, 0.4f, true, true });
            processor.getMetaState().setAdvancedView (false);
            PolyBriskAudioProcessorEditor simple (processor);
            simple.refreshModKnobs();
            auto* macro = knobFor (simple.getSimpleView(), Dest::macro1);
            expect (macro != nullptr && macro->ring().shown && ! simple.modEditable());
        }

        beginTest ("Ring handles: one per route at the end of its amount; dragging it up or down changes only that route (Shift = fine); none in Simple");
        {
            TempFolder root;
            PolyBriskAudioProcessor processor (root.folder);
            PolyBriskAudioProcessorEditor editor (processor);
            editor.showAdvancedTab (1);
            auto* cutoff = knobFor (editor, Dest::cutoff);
            expect (cutoff != nullptr);

            if (cutoff == nullptr)
                return;

            auto& meta = processor.getMetaState();
            meta.addModRoute ({ Source::lfo2, Dest::cutoff, 0.3f, true, true });
            meta.addModRoute ({ Source::velocity, Dest::cutoff, -0.2f, false, true });
            meta.addModRoute ({ Source::aftertouch, Dest::cutoff, 0.9f, false, false }); // Off: つまみなし
            editor.refreshModKnobs();

            // All (ソースを選んでいない): ルートが複数のノブは、つまみを重ねず、件数の印を出す (PS-002 R32)
            expect (cutoff->ring().handles.empty() && cutoff->ring().routeCount == 3 && cutoff->routeBadgeShown());

            // ソースを選ぶと、そのソースのルートのつまみだけが出る
            editor.modFocus().set (mod::info (Source::velocity).id);
            expect (cutoff->ring().handles.size() == 1 && cutoff->ring().handles[0].route == 1);
            expectWithinAbsoluteError (cutoff->ring().handles[0].amount, -0.2f, 1.0e-6f);
            editor.modFocus().set (mod::info (Source::lfo2).id);
            const auto ring = cutoff->ring();
            expect (ring.handles.size() == 1);

            if (ring.handles.size() != 1)
                return;

            expect (ring.handles[0].route == 0);

            // 描いた場所でつまみが見つかり、そこへのマウスはスライダーではなく、つまみの層が受ける
            const auto at = cutoff->handlePoint (0);
            expect (cutoff->handleAt (at) == 0);
            auto* hit = cutoff->getComponentAt (at.roundToInt());
            expect (hit != nullptr && hit != &cutoff->slider && hit->getParentComponent() == cutoff);
            const auto centre = cutoff->slider.getBounds().getCentre();
            expect (cutoff->handleAt (centre.toFloat()) == -1); // ノブの中央は、これまでどおりスライダー
            expect (cutoff->getComponentAt (centre) == &cutoff->slider);

            if (hit == nullptr)
                return;

            const auto event = [&] (juce::Point<float> pos, juce::ModifierKeys mods)
            {
                const auto now = juce::Time::getCurrentTime();
                return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), hit->getLocalPoint (cutoff, pos), mods,
                                         juce::MouseInputSource::defaultPressure, juce::MouseInputSource::defaultOrientation,
                                         juce::MouseInputSource::defaultRotation, juce::MouseInputSource::defaultTiltX,
                                         juce::MouseInputSource::defaultTiltY, hit, hit, now, hit->getLocalPoint (cutoff, at), now, 1, true);
            };
            const auto valueBefore = cutoff->slider.getValue();
            const auto left = juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier);
            hit->mouseDown (event (at, left));
            expect (cutoff->activeHandle() == 0);
            hit->mouseDrag (event (at.translated (0.0f, -40.0f), left)); // 上へ 40 px = +20 %
            expectWithinAbsoluteError (meta.getModRoutes()[0].amount, 0.5f, 1.0e-4f);
            hit->mouseDrag (event (at.translated (0.0f, -50.0f), juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::shiftModifier)));
            expectWithinAbsoluteError (meta.getModRoutes()[0].amount, 0.51f, 1.0e-4f); // Shift: 10 px = +1 %
            hit->mouseUp (event (at.translated (0.0f, -50.0f), left));
            expectWithinAbsoluteError (meta.getModRoutes()[1].amount, -0.2f, 1.0e-6f); // ほかのルートはそのまま
            expect (juce::exactlyEqual (cutoff->slider.getValue(), valueBefore));      // ノブの値もそのまま
            expectWithinAbsoluteError (cutoff->ring().handles[0].amount, 0.51f, 1.0e-4f); // リングもすぐ追う
            expect (cutoff->handleText (0).contains ("+51 %"));

            // -100 % .. +100 % で止まる
            editor.modFocus().set (mod::info (Source::velocity).id);
            cutoff->beginHandleDrag (1);
            cutoff->handleDragged (1000.0f, false);
            cutoff->endHandleDrag();
            expectWithinAbsoluteError (meta.getModRoutes()[1].amount, -1.0f, 1.0e-6f);

            // 同じ位置が別のルートになっていたら書かない
            editor.modFocus().set (mod::info (Source::lfo2).id);
            cutoff->beginHandleDrag (0);
            meta.removeModRoute (0);
            const auto before = meta.getModRoutes();
            cutoff->handleDragged (-40.0f, false);
            cutoff->endHandleDrag();
            expect (meta.getModRoutes() == before);

            // Simple: リングは出るが、つまみはない (編集できない)
            processor.getMetaState().setAdvancedView (false);
            PolyBriskAudioProcessorEditor simple (processor);
            meta.addModRoute ({ Source::lfo2, Dest::macro1, 0.4f, true, true });
            simple.refreshModKnobs();
            auto* macro = knobFor (simple.getSimpleView(), Dest::macro1);
            expect (macro != nullptr && macro->ring().shown && macro->ring().handles.empty());
        }

        beginTest ("Live dot: only while the audio runs and something moves the value (a note, or the value off the knob's); held 0.3 s");
        {
            TempFolder root;
            PolyBriskAudioProcessor processor (root.folder);
            processor.prepareToPlay (48000.0, 512);
            PolyBriskAudioProcessorEditor editor (processor);
            editor.showAdvancedTab (ui::AdvancedView::fxTab);
            auto* cutoff = knobFor (editor, Dest::delayMix); // a Global destination: moved also without a note
            expect (cutoff != nullptr);

            if (cutoff == nullptr)
                return;

            processor.getMetaState().addModRoute ({ Source::modWheel, Dest::delayMix, 0.5f, false, true });
            const auto block = [&] (juce::MidiBuffer midi = {})
            {
                juce::AudioBuffer<float> buffer (2, 512);
                buffer.clear();
                processor.processBlock (buffer, midi);
            };
            juce::uint32 now = 1000;
            editor.refreshModKnobs (now);
            expect (cutoff->ring().shown && ! cutoff->ring().liveShown, "no audio: a ring, no dot");
            block();
            now += 40;
            editor.refreshModKnobs (now);
            expect (! cutoff->ring().liveShown, "the audio runs, but nothing moves the value");
            {
                juce::MidiBuffer on;
                on.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), 0);
                block (on);
            }
            now += 40;
            editor.refreshModKnobs (now);
            expect (cutoff->ring().liveShown, "a note sounds");
            now += 600;
            editor.refreshModKnobs (now);
            expect (! cutoff->ring().liveShown, "the audio stopped");
            {
                juce::MidiBuffer off;
                off.addEvent (juce::MidiMessage::allSoundOff (1), 0);
                off.addEvent (juce::MidiMessage::controllerEvent (1, 1, 127), 1);
                block (off);
            }

            for (int i = 0; i < 400 && processor.getModNoteSounds(); ++i)
                block();

            for (int i = 0; i < 20; ++i)
                block();

            expect (! processor.getModNoteSounds());
            now += 40;
            editor.refreshModKnobs (now);
            expect (cutoff->ring().liveShown && cutoff->ring().live > 0.1f, "no note, the wheel up: the value is off the knob's");
            {
                juce::MidiBuffer wheel;
                wheel.addEvent (juce::MidiMessage::controllerEvent (1, 1, 0), 0);
                block (wheel);
            }

            for (int i = 0; i < 40; ++i)
                block();

            now += 40;
            editor.refreshModKnobs (now);
            expect (cutoff->ring().liveShown, "held 0.3 s");
            block();
            now += 400;
            editor.refreshModKnobs (now);
            expect (! cutoff->ring().liveShown, "then gone");
        }

        beginTest ("Drag and drop: a source chip dropped on a knob makes one route; knobs that cannot be a destination refuse it");
        {
            TempFolder root;
            PolyBriskAudioProcessor processor (root.folder);
            PolyBriskAudioProcessorEditor editor (processor);
            auto& meta = processor.getMetaState();
            auto& chips = editor.getAdvancedView().modSourceBar();
            editor.showAdvancedTab (1);
            auto* cutoff = knobFor (editor, Dest::cutoff);
            expect (cutoff != nullptr);

            if (cutoff == nullptr)
                return;

            expect (cutoff->isInterestedInDragSource (dragOf (Source::lfo2, chips)));
            cutoff->itemDragEnter (dragOf (Source::lfo2, chips));
            cutoff->itemDropped (dragOf (Source::lfo2, chips));
            auto routes = meta.getModRoutes();
            expectEquals (static_cast<int> (routes.size()), 1);
            expect (routes[0] == mod::Route { Source::lfo2, Dest::cutoff, ui::defaultRouteAmount, true, true }, "bipolar, as an LFO naturally is");
            expect (cutoff->ring().shown, "the ring appears at once");

            // 同じ組をもう一度落としても、増えない (受けない)。別のソースは増える (単極)
            expect (! cutoff->isInterestedInDragSource (dragOf (Source::lfo2, chips)));
            cutoff->itemDropped (dragOf (Source::lfo2, chips));
            cutoff->itemDropped (dragOf (Source::velocity, chips));
            routes = meta.getModRoutes();
            expectEquals (static_cast<int> (routes.size()), 2);
            expect (routes[1] == mod::Route { Source::velocity, Dest::cutoff, ui::defaultRouteAmount, false, true });

            // 行き先にならないノブ (エンベロープの時間)、ほかの種類のドラッグ、Macro → Macro は受けない
            std::vector<ui::ParamKnob*> knobs;
            collect (editor, knobs);
            ui::ParamKnob* attack = nullptr;

            for (auto* knob : knobs)
                if (knob->modDest() == Dest::none)
                    attack = knob;

            expect (attack != nullptr && ! attack->isInterestedInDragSource (dragOf (Source::lfo2, chips)));
            expect (! cutoff->isInterestedInDragSource ({ "something else", &chips, {} }));
            expect (! cutoff->isInterestedInDragSource ({ ui::modSourceDragPrefix + "unknown", &chips, {} }));

            editor.showAdvancedTab (ui::AdvancedView::macrosTab);
            auto* macro = knobFor (editor, Dest::macro2);
            expect (macro != nullptr && ! macro->isInterestedInDragSource (dragOf (Source::macro1, chips))
                    && macro->isInterestedInDragSource (dragOf (Source::lfo1, chips)));

            // 一杯のときは、落としても増えない
            while (meta.addModRoute ({ Source::modWheel, Dest::amp, 0.1f, false, true }) >= 0) {}
            expectEquals (static_cast<int> (meta.getModRoutes().size()), mod::maxRoutes);

            if (macro != nullptr)
                macro->itemDropped (dragOf (Source::lfo1, chips));

            expectEquals (static_cast<int> (meta.getModRoutes().size()), mod::maxRoutes);

            // Simple では、ドロップを受けない
            meta.clearModRoutes();
            processor.getMetaState().setAdvancedView (false);
            PolyBriskAudioProcessorEditor simple (processor);
            auto* simpleMacro = knobFor (simple.getSimpleView(), Dest::macro1);
            expect (simpleMacro != nullptr && ! simpleMacro->isInterestedInDragSource (dragOf (Source::lfo1, chips)));
        }

        beginTest ("Source focus (M4.5-B): a clicked chip shows and edits only its routes; ALL, the same chip again and Escape release it; nothing is saved");
        {
            TempFolder root;
            PolyBriskAudioProcessor processor (root.folder);
            PolyBriskAudioProcessorEditor editor (processor);
            editor.showAdvancedTab (1);
            auto& meta = processor.getMetaState();
            auto& bar = editor.getAdvancedView().modSourceBar();
            meta.addModRoute ({ Source::lfo2, Dest::cutoff, 0.3f, true, true });
            meta.addModRoute ({ Source::velocity, Dest::cutoff, -0.2f, false, true });
            meta.addModRoute ({ Source::velocity, Dest::resonance, 0.4f, false, true });
            editor.refreshModKnobs();
            auto* cutoff = knobFor (editor, Dest::cutoff);
            auto* resonance = knobFor (editor, Dest::resonance);
            expect (cutoff != nullptr && resonance != nullptr);

            if (cutoff == nullptr || resonance == nullptr)
                return;

            juce::MemoryBlock stateBefore;
            processor.getStateInformation (stateBefore);
            const bool dirtyBefore = meta.isDirty();

            // All: 範囲は出る。1 ルートのノブは直接のつまみ、複数のノブは件数の印
            expect (! editor.modFocus().active());
            expect (resonance->ring().handles.size() == 1 && ! resonance->routeBadgeShown() && ! resonance->ring().dimmed);
            expect (cutoff->ring().shown && cutoff->ring().handles.empty() && cutoff->routeBadgeShown());

            // LFO 2 を選ぶ: Cutoff は強く (そのルートの範囲とつまみ)、Resonance は薄く (つまみなし)
            bar.clickSource (Source::lfo2);
            expect (editor.modFocus().isSource ("lfo2") || editor.modFocusSource() == Source::lfo2);
            expect (cutoff->ring().focused && ! cutoff->ring().dimmed && cutoff->ring().handles.size() == 1 && cutoff->ring().handles[0].route == 0);
            expectWithinAbsoluteError (cutoff->ring().focusHigh, 0.3f, 1.0e-6f);
            expectWithinAbsoluteError (cutoff->ring().focusLow, -0.3f, 1.0e-6f);
            expectWithinAbsoluteError (cutoff->ring().low, -0.5f, 1.0e-6f, "the whole range is still known (drawn dim)");
            expect (resonance->ring().dimmed && ! resonance->ring().focused && resonance->ring().handles.empty());
            expect (cutoff->routeBadgeShown(), "the count stays: the popup shows every route whatever is selected");

            // つまみは、選んだソースのルートの Amount だけを変える
            cutoff->beginHandleDrag (0);
            cutoff->handleDragged (-20.0f, false);
            cutoff->endHandleDrag();
            expectWithinAbsoluteError (meta.getModRoutes()[0].amount, 0.4f, 1.0e-4f);
            expectWithinAbsoluteError (meta.getModRoutes()[1].amount, -0.2f, 1.0e-6f);
            meta.setModRoute (0, { Source::lfo2, Dest::cutoff, 0.3f, true, true });

            // 別のソース、同じソースをもう一度 (解除)、ALL、Escape
            bar.clickSource (Source::velocity);
            expect (editor.modFocusSource() == Source::velocity && resonance->ring().focused && cutoff->ring().handles.size() == 1
                    && cutoff->ring().handles[0].route == 1);
            bar.clickSource (Source::velocity);
            expect (! editor.modFocus().active() && ! resonance->ring().focused && cutoff->ring().handles.empty());
            bar.clickSource (Source::lfo2);
            bar.clickAll();
            expect (! editor.modFocus().active());
            expect (! editor.releaseModFocus(), "Escape is the host's while nothing is selected");
            bar.clickSource (Source::lfo2);
            expect (editor.releaseModFocus() && ! editor.modFocus().active());

            // チップの本物のクリック: 選ぶ。右クリック: 行き先のメニュー (選ばない)
            int menus = 0;
            editor.onModMenuForTests = [&menus] (juce::PopupMenu&) { ++menus; };
            auto* chip = bar.chipFor (Source::lfo2);
            expect (chip != nullptr);

            if (chip != nullptr)
            {
                const auto at = chip->getLocalBounds().toFloat().getCentre();
                const auto event = [chip, at] (juce::ModifierKeys mods)
                {
                    const auto now = juce::Time::getCurrentTime();
                    return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), at, mods, juce::MouseInputSource::defaultPressure,
                                             juce::MouseInputSource::defaultOrientation, juce::MouseInputSource::defaultRotation,
                                             juce::MouseInputSource::defaultTiltX, juce::MouseInputSource::defaultTiltY, chip, chip, now, at, now, 1, false);
                };
                const juce::ModifierKeys left (juce::ModifierKeys::leftButtonModifier), right (juce::ModifierKeys::rightButtonModifier);
                chip->mouseDown (event (left));
                chip->mouseUp (event (left));
                expect (editor.modFocusSource() == Source::lfo2 && menus == 0);
                chip->mouseDown (event (right));
                chip->mouseUp (event (right));
                expect (menus == 1 && editor.modFocusSource() == Source::lfo2, "the right-click menu does not change the selection");
            }

            // 画面だけの状態: 保存する状態も Dirty も変わらない。Simple へ切り替えると解除
            juce::MemoryBlock stateAfter;
            processor.getStateInformation (stateAfter);
            expect (stateBefore == stateAfter && meta.isDirty() == dirtyBefore, "the focus is not part of the state or the preset");
            juce::Image image (juce::Image::ARGB, editor.getWidth(), editor.getHeight(), true);
            {
                juce::Graphics g (image);
                editor.paintEntireComponent (g, true);
            }
            PolyBriskAudioProcessorEditor second (processor);
            expect (! second.modFocus().active(), "another editor of the same instance starts at ALL");
        }

        beginTest ("Route popup (M4.5-B): the count badge opens every route of the knob; each row edits its own route, also with the same pair twice");
        {
            TempFolder root;
            PolyBriskAudioProcessor processor (root.folder);
            PolyBriskAudioProcessorEditor editor (processor);
            editor.showAdvancedTab (1);
            auto& meta = processor.getMetaState();
            meta.addModRoute ({ Source::lfo2, Dest::cutoff, 0.3f, true, true });
            meta.addModRoute ({ Source::velocity, Dest::resonance, 0.4f, false, true });
            meta.addModRoute ({ Source::lfo2, Dest::cutoff, 0.1f, true, false });    // 同じ組がもう 1 つ (Off)。Matrix では作れる
            meta.addModRoute ({ Source::modWheel, Dest::cutoff, -0.5f, false, true });
            editor.refreshModKnobs();
            auto* cutoff = knobFor (editor, Dest::cutoff);
            expect (cutoff != nullptr && cutoff->routeBadgeShown() && cutoff->ring().routeCount == 3);

            if (cutoff == nullptr)
                return;

            // 印の場所は、つまみの層が受ける。押して離すと、ポップアップが出る
            const auto badge = cutoff->routeBadgeCentre();
            auto* hit = cutoff->getComponentAt (badge.roundToInt());
            expect (hit != nullptr && hit != &cutoff->slider);

            if (hit == nullptr)
                return;

            const auto event = [&] (juce::ModifierKeys mods)
            {
                const auto now = juce::Time::getCurrentTime();
                const auto pos = hit->getLocalPoint (cutoff, badge);
                return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), pos, mods, juce::MouseInputSource::defaultPressure,
                                         juce::MouseInputSource::defaultOrientation, juce::MouseInputSource::defaultRotation,
                                         juce::MouseInputSource::defaultTiltX, juce::MouseInputSource::defaultTiltY, hit, hit, now, pos, now, 1, false);
            };
            const auto before = meta.getModRoutes();
            hit->mouseDown (event (juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier)));
            hit->mouseUp (event (juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier)));
            expect (meta.getModRoutes() == before, "opening the popup changes nothing");
            auto* popup = editor.modRoutePopup().get();
            expect (popup != nullptr);

            if (popup == nullptr)
                return;

            // ソースを選んでいても、このノブの全部のルート (Off も) が並ぶ
            editor.modFocus().set (mod::info (Source::modWheel).id);
            popup->refresh();
            expectEquals (popup->numRows(), 3);
            expect (popup->routeOfRow (0) == 0 && popup->routeOfRow (1) == 2 && popup->routeOfRow (2) == 3);
            expect (popup->cardBounds().getWidth() > 0 && juce::Rectangle<int> (0, 0, 1040, 700).contains (popup->cardBounds()), "inside the editor: nothing scrolls");
            expect (popup->onButton (1)->getButtonText() == "Off" && popup->polarityButton (0)->getButtonText() == "Bi");

            // 2 行目 (2 つ目の LFO 2 > Cutoff) の Amount: そのルートだけ
            popup->amountSlider (1)->setValue (-35.0, juce::sendNotificationSync);
            expectWithinAbsoluteError (meta.getModRoutes()[2].amount, -0.35f, 1.0e-6f);
            expectWithinAbsoluteError (meta.getModRoutes()[0].amount, 0.3f, 1.0e-6f, "the first route of the same pair is untouched");
            expectWithinAbsoluteError (meta.getModRoutes()[1].amount, 0.4f, 1.0e-6f, "a route to another knob is untouched");

            // On と Polarity
            popup->onButton (1)->onClick();
            popup->polarityButton (2)->onClick();
            expect (meta.getModRoutes()[2].enabled && meta.getModRoutes()[3].bipolar && ! meta.getModRoutes()[0].bipolar == false);

            // 削除: 1 行目を消すと、残りは詰まる。次の操作は新しい位置で行う
            popup->removeButton (0)->onClick();
            popup->refresh();
            auto routes = meta.getModRoutes();
            expectEquals (static_cast<int> (routes.size()), 3);
            expect (routes[0].dest == Dest::resonance && routes[1].source == Source::lfo2 && routes[2].source == Source::modWheel);
            expectEquals (popup->numRows(), 2);
            expect (popup->routeOfRow (0) == 1 && popup->routeOfRow (1) == 2);
            popup->amountSlider (1)->setValue (20.0, juce::sendNotificationSync);
            expectWithinAbsoluteError (meta.getModRoutes()[2].amount, 0.2f, 1.0e-6f);
            expectWithinAbsoluteError (meta.getModRoutes()[0].amount, 0.4f, 1.0e-6f);

            // Matrix で表示: 閉じて、Modulation タブの Matrix のその行を明るくする
            popup->matrixButton (1)->onClick();
            expect (! editor.modRoutePopup().isOpen());
            expect (editor.getAdvancedView().modulationView().shown() == ui::ModulationTab::Sub::matrix
                    && editor.getAdvancedView().matrixEditor().highlightedRow() == 2);

            // Escape と Simple への切り替えで閉じる
            editor.showAdvancedTab (1);
            editor.refreshModKnobs();
            cutoff = knobFor (editor, Dest::cutoff);
            editor.showModRoutes (*cutoff);
            popup = editor.modRoutePopup().get();
            expect (popup != nullptr && popup->keyPressed (juce::KeyPress (juce::KeyPress::escapeKey)) && ! editor.modRoutePopup().isOpen());
            expect (popup == nullptr || true);
            editor.showModRoutes (*cutoff);
            expect (editor.modRoutePopup().isOpen());
            juce::Image image (juce::Image::ARGB, editor.getWidth(), editor.getHeight(), true);
            {
                juce::Graphics g (image);
                editor.paintEntireComponent (g, true);
            }
        }

        beginTest ("Source route list (M5.1): the chip's count of routes; a click on it lists every destination of the source, on any tab and without a knob");
        {
            TempFolder root;
            PolyBriskAudioProcessor processor (root.folder);
            PolyBriskAudioProcessorEditor editor (processor);
            editor.showAdvancedTab (ui::AdvancedView::oscTab);
            auto& meta = processor.getMetaState();
            auto& bar = editor.getAdvancedView().modSourceBar();
            const juce::Rectangle<int> base (0, 0, 1040, 700);

            // 0 件: 印なし。押せる場所もない
            bar.refresh();
            expectEquals (bar.routeCount (Source::lfo2), 0);
            expect (bar.badgeHitArea (Source::lfo2).isEmpty());
            bar.clickBadge (Source::lfo2);
            expect (! editor.modRoutePopup().isOpen(), "no routes: nothing to list");

            // LFO 2: 別のタブの行き先 (Cutoff)、同じ組がもう 1 つ (Off)、ノブのない行き先 (Pitch)、FX のタブの行き先。
            // ほかのソースから同じ行き先 (Velocity > Cutoff) と、1 件だけのソース (Mod Wheel)
            meta.addModRoute ({ Source::lfo2, Dest::cutoff, 0.3f, true, true });        // 0
            meta.addModRoute ({ Source::velocity, Dest::cutoff, 0.4f, false, true });   // 1
            meta.addModRoute ({ Source::lfo2, Dest::cutoff, 0.1f, true, false });       // 2 (Off)
            meta.addModRoute ({ Source::lfo2, Dest::pitch, -0.2f, true, true });        // 3 (ノブがない)
            meta.addModRoute ({ Source::modWheel, Dest::reverbMix, 0.5f, false, true }); // 4
            meta.addModRoute ({ Source::lfo2, Dest::reverbMix, 0.25f, true, true });    // 5
            editor.refreshModKnobs();
            bar.refresh();
            expectEquals (bar.routeCount (Source::lfo2), 4, "disabled routes are counted, on every tab");
            expectEquals (bar.routeCount (Source::velocity), 1);
            expectEquals (bar.routeCount (Source::modWheel), 1);
            expectEquals (bar.routeCount (Source::lfo1), 0, "the fixed modulation of LFO 1 is not a Matrix route");

            auto* chip = bar.chipFor (Source::lfo2);
            expect (chip != nullptr);

            if (chip == nullptr)
                return;

            const auto hit = bar.badgeHitArea (Source::lfo2);
            expect (! hit.isEmpty() && chip->getLocalBounds().contains (hit) && hit.getWidth() >= 24 && hit.getWidth() <= chip->getWidth() / 2);
            const juce::ModifierKeys left (juce::ModifierKeys::leftButtonModifier), right (juce::ModifierKeys::rightButtonModifier);
            const auto event = [chip] (juce::Point<float> at, juce::Point<float> down, juce::ModifierKeys mods, bool dragged)
            {
                const auto now = juce::Time::getCurrentTime();
                return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), at, mods, juce::MouseInputSource::defaultPressure,
                                         juce::MouseInputSource::defaultOrientation, juce::MouseInputSource::defaultRotation,
                                         juce::MouseInputSource::defaultTiltX, juce::MouseInputSource::defaultTiltY, chip, chip, now, down, now, 1, dragged);
            };
            const auto onBadge = hit.toFloat().getCentre();
            const juce::Point<float> onBody (8.0f, static_cast<float> (chip->getHeight()) * 0.5f);
            juce::MemoryBlock stateBefore;
            processor.getStateInformation (stateBefore);
            const bool dirtyBefore = meta.isDirty();
            const auto routesBefore = meta.getModRoutes();

            // 印の上で押してから動かして離す: 一覧は出ない。選びもしない (ドラッグ)
            chip->mouseDown (event (onBadge, onBadge, left, false));
            chip->mouseUp (event (onBadge.translated (-40.0f, -30.0f), onBadge, left, true));
            expect (! editor.modRoutePopup().isOpen() && ! editor.modFocus().active(), "a press on the badge that moves is not a click");

            // 本体のクリック: 選ぶ (一覧は出ない)。もう一度で解除
            chip->mouseDown (event (onBody, onBody, left, false));
            chip->mouseUp (event (onBody, onBody, left, false));
            expect (editor.modFocusSource() == Source::lfo2 && ! editor.modRoutePopup().isOpen());
            chip->mouseDown (event (onBody, onBody, left, false));
            chip->mouseUp (event (onBody, onBody, left, false));
            expect (! editor.modFocus().active());

            // 印の右クリック: 今までどおり、行き先のメニュー
            int menus = 0;
            editor.onModMenuForTests = [&menus] (juce::PopupMenu&) { ++menus; };
            chip->mouseDown (event (onBadge, onBadge, right, false));
            chip->mouseUp (event (onBadge, onBadge, right, false));
            expect (menus == 1 && ! editor.modRoutePopup().isOpen());

            // 印のクリック: このソースの全部のルート。選んでいるソースは変わらない
            editor.modFocus().set (mod::info (Source::velocity).id);
            chip->mouseDown (event (onBadge, onBadge, left, false));
            chip->mouseUp (event (onBadge, onBadge, left, false));
            auto* popup = editor.modRoutePopup().get();
            expect (popup != nullptr && editor.modFocusSource() == Source::velocity);

            if (popup == nullptr)
                return;

            expect (meta.getModRoutes() == routesBefore, "opening the list changes nothing");
            expectEquals (popup->numRows(), 4);
            expect (popup->routeOfRow (0) == 0 && popup->routeOfRow (1) == 2 && popup->routeOfRow (2) == 3 && popup->routeOfRow (3) == 5);
            expect (base.contains (popup->cardBounds()) && popup->cardBounds().getBottom() <= 700 - ui::ModSourceBar::height + 6, "above the chips, inside the editor");
            expect (popup->detailOfRow (0).startsWith ("Filter & Mod") && popup->detailOfRow (2) == "Matrix only" && popup->detailOfRow (3).startsWith ("FX"),
                    popup->detailOfRow (0) + " / " + popup->detailOfRow (2) + " / " + popup->detailOfRow (3));
            expect (popup->onButton (1)->getButtonText() == "Off", "a disabled route is listed and marked");
            expect (popup->goButton (0)->isVisible() && ! popup->goButton (2)->isVisible() && popup->matrixButton (2)->isVisible(),
                    "a destination without a knob has no Go; it goes to its row in the Matrix");

            // 同じ組が 2 つ: 2 行目 (位置 2) だけが変わる。ほかのソースの同じ行き先も変わらない
            popup->amountSlider (1)->setValue (-35.0, juce::sendNotificationSync);
            expectWithinAbsoluteError (meta.getModRoutes()[2].amount, -0.35f, 1.0e-6f);
            expectWithinAbsoluteError (meta.getModRoutes()[0].amount, 0.3f, 1.0e-6f);
            expectWithinAbsoluteError (meta.getModRoutes()[1].amount, 0.4f, 1.0e-6f);
            // ノブのない行き先も、ここで編集できる
            popup->amountSlider (2)->setValue (45.0, juce::sendNotificationSync);
            expectWithinAbsoluteError (meta.getModRoutes()[3].amount, 0.45f, 1.0e-6f);
            popup->polarityButton (2)->onClick();
            popup->onButton (1)->onClick();
            expect (! meta.getModRoutes()[3].bipolar && meta.getModRoutes()[2].enabled && meta.isDirty());
            popup->refresh();
            bar.refresh();
            expectEquals (bar.routeCount (Source::lfo2), 4);

            // Go: 行き先のタブを開き、ノブを短い間だけ強調する。値もルートも状態も変えない。選んだソースは残る
            const auto beforeJump = meta.getModRoutes();
            juce::MemoryBlock stateBeforeJump;
            processor.getStateInformation (stateBeforeJump);
            const float cutoffBefore = processor.getValueTreeState().getRawParameterValue (ids::filterCutoff)->load();
            popup->goButton (0)->onClick();
            expect (! editor.modRoutePopup().isOpen());
            auto* cutoff = knobFor (editor, Dest::cutoff);
            expect (cutoff != nullptr && editor.modJumpHighlight().isActive() && editor.modJumpHighlight().target() == cutoff, "the knob of the destination is marked");
            expect (editor.modFocusSource() == Source::velocity, "the selected source stays");
            juce::MemoryBlock stateAfterJump;
            processor.getStateInformation (stateAfterJump);
            expect (meta.getModRoutes() == beforeJump && stateBeforeJump == stateAfterJump, "going to a destination changes nothing");
            expectEquals (processor.getValueTreeState().getRawParameterValue (ids::filterCutoff)->load(), cutoffBefore);
            {
                juce::Image image (juce::Image::ARGB, editor.getWidth(), editor.getHeight(), true);
                juce::Graphics g (image);
                editor.paintEntireComponent (g, true);
            }
            editor.modJumpHighlight().advanceForTests (polybrisk::ui::kit::ModJumpHighlight::durationMs);
            expect (! editor.modJumpHighlight().isActive(), "the mark goes away by itself");

            // FX のタブの行き先へ。タブを替えても、チップの列はあり、一覧をまた開ける
            expect (editor.goToModRoute (5));
            auto* reverbMix = knobFor (editor, Dest::reverbMix);
            expect (reverbMix != nullptr && editor.modJumpHighlight().target() == reverbMix);
            expect (! editor.goToModRoute (3) && editor.modJumpHighlight().target() == reverbMix, "no knob: nowhere to go (the list offers the Matrix)");
            expect (! editor.goToModRoute (99));
            editor.modJumpHighlight().stop();

            // Matrix だけの行き先: Matrix のその行へ
            bar.clickBadge (Source::lfo2);
            popup = editor.modRoutePopup().get();
            expect (popup != nullptr);

            if (popup == nullptr)
                return;

            popup->matrixButton (2)->onClick();
            expect (! editor.modRoutePopup().isOpen() && editor.getAdvancedView().modulationView().shown() == ui::ModulationTab::Sub::matrix
                    && editor.getAdvancedView().matrixEditor().highlightedRow() == 3);

            // Escape: 一覧が出ていれば一覧を閉じる (選んだソースは残る)。次の Escape で解除
            editor.showAdvancedTab (ui::AdvancedView::oscTab);
            bar.clickBadge (Source::lfo2);
            expect (editor.modRoutePopup().isOpen() && editor.modFocus().active());
            expect (editor.closeModRoutes() && ! editor.modRoutePopup().isOpen() && editor.modFocus().active());
            expect (! editor.closeModRoutes() && editor.releaseModFocus() && ! editor.modFocus().active());

            // 削除: 番号が詰まっても、次の操作は新しい位置で行う。件数も減る
            bar.clickBadge (Source::lfo2);
            popup = editor.modRoutePopup().get();
            popup->removeButton (0)->onClick();
            popup->refresh();
            bar.refresh();
            auto routes = meta.getModRoutes();
            expectEquals (static_cast<int> (routes.size()), 5);
            expectEquals (bar.routeCount (Source::lfo2), 3);
            expect (popup->numRows() == 3 && popup->routeOfRow (0) == 1 && routes[0].source == Source::velocity);
            popup->amountSlider (0)->setValue (60.0, juce::sendNotificationSync);
            expectWithinAbsoluteError (meta.getModRoutes()[1].amount, 0.6f, 1.0e-6f);
            expectWithinAbsoluteError (meta.getModRoutes()[0].amount, 0.4f, 1.0e-6f, "the other source's route to the same knob is untouched");

            // 今の設定では出ていないノブ (波形が Pulse でないときの Pulse Width): Go は出さず、Matrix へ。波形は変えない
            const float waveBefore = processor.getValueTreeState().getRawParameterValue (ids::oscA.wave)->load();
            meta.addModRoute ({ Source::lfo2, Dest::oscAPulseWidth, 0.2f, true, true });
            editor.getAdvancedView().refresh();
            popup->refresh();
            const auto place = editor.modDestPlace (Dest::oscAPulseWidth);
            expect (place.tab == ui::AdvancedView::oscTab && place.knob != nullptr);
            const int last = popup->numRows() - 1;
            expect (popup->goButton (last)->isVisible() == place.shownNow && popup->detailOfRow (last).contains ("hidden now") == ! place.shownNow);
            expect (editor.goToModRoute (popup->routeOfRow (last)) == place.shownNow);
            expectEquals (processor.getValueTreeState().getRawParameterValue (ids::oscA.wave)->load(), waveBefore);
            editor.modJumpHighlight().stop();

            // 一覧を出したまま、音色を替える・状態を戻す: 読み直す。このソースのルートがなくなれば閉じる
            bar.clickBadge (Source::lfo2);
            expect (editor.modRoutePopup().isOpen());
            processor.getPresetManager().load (0);
            editor.modRoutePopup().refresh();
            expect (editor.modRoutePopup().isOpen() == (bar.routeCount (Source::lfo2) > 0));
            processor.setStateInformation (stateBefore.getData(), static_cast<int> (stateBefore.getSize()));
            editor.modRoutePopup().refresh();
            bar.refresh();
            expect (meta.getModRoutes() == routesBefore, "the state from before the list was opened is the six routes, unchanged by the list");
            expectEquals (bar.routeCount (Source::lfo2), 4);
            bar.clickBadge (Source::lfo2);
            popup = editor.modRoutePopup().get();
            expect (popup != nullptr && popup->numRows() == 4);
            juce::ignoreUnused (dirtyBefore);

            // 大きさ: 最小・標準・拡大。一覧は中身 (基準の大きさ) の上に出るので、どの倍率でもエディターの中に収まる。
            // 左端と右端のチップでも、はみ出さない
            meta.addModRoute ({ Source::macro4, Dest::cutoff, 0.2f, false, true });
            meta.addModRoute ({ Source::lfo1, Dest::resonance, 0.2f, true, true });
            bar.refresh();

            for (const float scale : { 0.7f, 1.0f, 2.0f })
            {
                editor.setSize (juce::roundToInt (1040.0f * scale), juce::roundToInt (700.0f * scale));

                for (const auto source : { Source::lfo1, Source::lfo2, Source::macro4 })
                {
                    bar.clickBadge (source);
                    popup = editor.modRoutePopup().get();
                    expect (popup != nullptr && base.contains (popup->cardBounds()), "the list of " + juce::String (mod::info (source).name) + " at " + juce::String (scale));

                    if (popup != nullptr)
                        for (int row = 0; row < popup->numRows(); ++row)
                            expect (popup->amountSlider (row)->getWidth() >= 150 && popup->cardBounds().contains (popup->getLocalArea (popup->removeButton (row), popup->removeButton (row)->getLocalBounds())));

                    juce::Image image (juce::Image::ARGB, editor.getWidth(), editor.getHeight(), true);
                    juce::Graphics g (image);
                    editor.paintEntireComponent (g, true);
                }
            }

            // Simple へ切り替えると、一覧も強調も片付く (Simple では編集しない)
            editor.setSize (1040, 700);
            editor.showSimpleForTests();
            expect (! editor.modRoutePopup().isOpen());
        }

        beginTest ("Drag hints (R18): while a chip is dragged, knobs that take it are marked, the others dimmed; the bar says why and how many routes are in use");
        {
            TempFolder root;
            PolyBriskAudioProcessor processor (root.folder);
            PolyBriskAudioProcessorEditor editor (processor);
            editor.showAdvancedTab (1);
            auto& meta = processor.getMetaState();
            meta.addModRoute ({ Source::lfo2, Dest::cutoff, 0.3f, true, true });
            editor.refreshModKnobs();
            auto* cutoff = knobFor (editor, Dest::cutoff);
            auto* resonance = knobFor (editor, Dest::resonance);
            std::vector<ui::ParamKnob*> knobs;
            collect (editor, knobs);
            ui::ParamKnob* attack = nullptr;

            const auto visible = [] (const juce::Component& component)
            {
                for (auto* c = &component; c != nullptr && c->getParentComponent() != nullptr; c = c->getParentComponent())
                    if (! c->isVisible())
                        return false;

                return true;
            };

            for (auto* knob : knobs)
                if (knob->modDest() == Dest::none && visible (*knob))
                    attack = knob;

            expect (cutoff != nullptr && resonance != nullptr && attack != nullptr);

            if (cutoff == nullptr || resonance == nullptr || attack == nullptr)
                return;

            using Hint = ui::kit::DropHint;
            expect (! editor.modDropHints().active() && editor.modDropHints().hintFor (*resonance) == Hint::none);
            editor.setModDragSource (Source::lfo2);
            expect (editor.modDragSource() == Source::lfo2);
            expect (editor.modDropHints().hintFor (*resonance) == Hint::accepts);
            expect (editor.modDropHints().hintFor (*cutoff) == Hint::refuses && editor.modDropHints().problemFor (*cutoff)->contains ("already exists"));
            expect (editor.modDropHints().hintFor (*attack) == Hint::refuses && editor.modDropHints().problemFor (*attack)->contains ("not a modulation destination"));

            // ポインターの下のノブで文が変わる。ルートの数と上限も出る
            const auto over = [&editor] (juce::Component& knob)
            {
                auto* content = editor.getChildComponent (0);
                return editor.modDragStatus (*content, content->getLocalArea (&knob, knob.getLocalBounds()).getCentre());
            };
            auto text = editor.modDragStatus (*editor.getChildComponent (0), { 2, 2 });
            expect (text.contains ("Drop LFO 2 on a highlighted knob") && text.contains ("1 / 16 routes"), text);
            text = over (*resonance);
            expect (text.startsWith ("Drop: LFO 2 > ") && text.contains ("+25 %") && text.contains ("1 / 16"), text);
            text = over (*cutoff);
            expect (text.startsWith ("Cannot drop LFO 2 on ") && text.contains ("already exists"), text);
            juce::Image image (juce::Image::ARGB, editor.getWidth(), editor.getHeight(), true);
            {
                juce::Graphics g (image);
                editor.paintEntireComponent (g, true);
            }

            // 一杯: どのノブも受けない。理由は上限
            editor.setModDragSource (Source::none);
            expect (! editor.modDropHints().active() && editor.modDragStatus (*editor.getChildComponent (0), { 2, 2 }).isEmpty());
            while (meta.addModRoute ({ Source::modWheel, Dest::amp, 0.1f, false, true }) >= 0) {}
            editor.setModDragSource (Source::velocity);
            expect (editor.modDropHints().hintFor (*resonance) == Hint::refuses && editor.modDropHints().problemFor (*resonance)->contains ("all 16 routes are in use"));
            expect (editor.modDragStatus (*editor.getChildComponent (0), { 2, 2 }).startsWith ("All 16 routes are in use"));
            expect (! resonance->isInterestedInDragSource (dragOf (Source::velocity, editor.getAdvancedView().modSourceBar())));
            editor.setModDragSource (Source::none);

            // Macro → Macro
            editor.showAdvancedTab (ui::AdvancedView::macrosTab);
            meta.clearModRoutes();
            editor.refreshModKnobs();
            auto* macro = knobFor (editor, Dest::macro2);
            editor.setModDragSource (Source::macro1);
            expect (macro != nullptr && editor.modDropHints().hintFor (*macro) == Hint::refuses && editor.modDropHints().problemFor (*macro)->contains ("macro"));
            editor.setModDragSource (Source::none);
        }

        beginTest ("About (M4.6): the logo opens it inside the editor; version and build kind come from the build; update checks only on the button");
        {
            TempFolder root;
            PolyBriskAudioProcessor processor (root.folder);
            PolyBriskAudioProcessorEditor editor (processor);
            const auto info = PolyBriskAudioProcessorEditor::productInfo (juce::AudioProcessor::wrapperType_VST3);
            expect (info.id == "polybrisk" && info.name == "POLYBRISK" && info.format == "VST3");
            expectEquals (info.version, juce::String (POLYBRISK_TEST_VERSION), "the version is the CMake project version");
            expect (info.kind != ui::kit::BuildKind::release, "a development build never calls itself a release");
            expect (info.commit.isNotEmpty() && ui::kit::isAllowedLink (info.productUrl) && ui::kit::isAllowedLink (info.guideUrl));
            expect (ui::kit::versionInfoText (info).contains ("POLYBRISK " + info.version));

            expect (editor.aboutButton().isVisible() && editor.aboutButton().getTooltip() == "About POLYBRISK");
            expect (editor.aboutButton().getBounds().getY() >= 0 && editor.aboutButton().getBottom() <= 54);
            expect (! editor.aboutLauncher().isOpen());

            // 通信は、ボタンを押したときだけ (開いただけでは取りに行かない)。非同期の受け渡しは Kit のテストが確かめる
            auto fetches = std::make_shared<std::atomic<int>> (0);
            editor.showAbout ([fetches] (const juce::String&, int, int, ui::kit::FetchCancel& cancel)
            {
                ++*fetches;

                for (int i = 0; i < 100 && ! cancel.cancelled(); ++i)
                    juce::Thread::sleep (10);

                return ui::kit::FetchResponse {};
            });
            auto* panel = editor.aboutLauncher().get();
            expect (panel != nullptr && fetches->load() == 0);

            if (panel == nullptr)
                return;

            expect (panel->updateResult().state == ui::kit::UpdateState::notChecked);
            juce::Image image (juce::Image::ARGB, editor.getWidth(), editor.getHeight(), true);
            {
                juce::Graphics g (image);
                editor.paintEntireComponent (g, true);
            }
            expect (fetches->load() == 0, "drawing does not fetch either");

            // この製品の情報で、versions.json の中身を読める (新しい版、同じ版、この製品のない JSON)
            const auto json = [] (const juce::String& version)
            {
                return juce::String (R"({"schemaVersion":1,"products":{"polybrisk":{"name":"POLYBRISK","version":")") + version
                     + R"(","releaseDate":"2027-01-01","minimumMacOS":"12.0","architectures":["arm64","x86_64"],)"
                       R"("productUrl":"https://cheebow.info/AudioPlugins/polybrisk/","downloadUrl":"https://cheebow.info/AudioPlugins/polybrisk/",)"
                       R"("releaseNotesUrl":"https://github.com/cheebow/POLYBRISK/releases/tag/v1"}}})";
            };
            const ui::kit::SystemInfo system { "14.0", "arm64" };
            expect (ui::kit::evaluateVersions (json ("9.0.0"), info, system).state == ui::kit::UpdateState::updateAvailable);
            expect (ui::kit::evaluateVersions (json (info.version), info, system).state == ui::kit::UpdateState::releaseOfThisVersion,
                    "a development or trial build of the released version says so (never 'up to date')");
            expect (ui::kit::evaluateVersions (R"({"schemaVersion":1,"products":{}})", info, system).state == ui::kit::UpdateState::productMissing);

           #if JUCE_WINDOWS
            // Windows (M11.1-8f、D-115): About と更新の確認は、この環境のものを言う。macOS の版の情報を Windows で案内しない
            {
                const auto here = ui::kit::SystemInfo::current();
                expectEquals (here.platform, juce::String ("Windows"));
                expectEquals (here.architecture, juce::String ("x86_64"), "the process architecture is known with MSVC too");
                expect (here.osVersion.startsWith ("10.0."), "the Windows version is read: " + here.osVersion);
                const auto text = ui::kit::versionInfoText (info);
                expect (text.contains ("Windows 1") && text.contains ("x86_64") && ! text.contains ("macOS") && ! text.contains ("unknown"), text);

                for (const auto& notice : info.thirdParty)
                    expect (! notice.name.contains ("Audio Unit"), "the Audio Unit SDK is not in a Windows build");

                // 今の本番と同じ形 (macOS の情報だけ): 新しい macOS の版があっても、Windows では「この環境の情報がない」
                const auto macOnly = ui::kit::evaluateVersions (json ("9.0.0"), info, here);
                expect (macOnly.state == ui::kit::UpdateState::productMissing, "a macOS release is never offered on Windows");
                expect (macOnly.latestVersion.isEmpty() && macOnly.downloadUrl.isEmpty() && macOnly.releaseNotesUrl.isEmpty());
                expect (macOnly.message().contains ("on Windows") && ! macOnly.message().containsIgnoreCase ("mac"), macOnly.message());

                // Windows の項目がある形: その項目だけで判定する (直下の macOS の値は使わない)
                const auto withWindows = [] (const juce::String& macVersion, const juce::String& windowsVersion)
                {
                    return juce::String (R"({"schemaVersion":1,"products":{"polybrisk":{"name":"POLYBRISK","version":")") + macVersion
                         + R"(","releaseDate":"2027-01-01","minimumMacOS":"12.0","architectures":["arm64","x86_64"],)"
                           R"("productUrl":"https://cheebow.info/AudioPlugins/polybrisk/","downloadUrl":"https://cheebow.info/AudioPlugins/polybrisk/",)"
                           R"("platforms":{"windows":{"version":")" + windowsVersion
                         + R"(","releaseDate":"2027-01-01","minimumOS":"10.0.19045","architectures":["x86_64"],)"
                           R"("downloadUrl":"https://github.com/cheebow/POLYBRISK/releases/tag/v9-windows"}}}}})";
                };
                const auto newer = ui::kit::evaluateVersions (withWindows ("0.0.1", "9.0.0"), info, here);
                expect (newer.state == ui::kit::UpdateState::updateAvailable && newer.latestVersion == "9.0.0" && newer.platform == "Windows", newer.message());
                expect (newer.downloadUrl.contains ("v9-windows") && ! newer.message().containsIgnoreCase ("mac"));
                const auto same = ui::kit::evaluateVersions (withWindows ("9.0.0", info.version), info, here);
                expect (same.state == ui::kit::UpdateState::releaseOfThisVersion, "a newer macOS release does not count on Windows: " + same.message());
            }
           #endif

            // 確認中に閉じても (Escape、エディターを閉じる) 安全。状態には触れない
            const auto stateBefore = [&processor] { juce::MemoryBlock b; processor.getStateInformation (b); return b; }();
            panel->checkNow();
            expect (panel->updateResult().state == ui::kit::UpdateState::checking);
            expect (panel->keyPressed (juce::KeyPress (juce::KeyPress::escapeKey)) && ! editor.aboutLauncher().isOpen());
            expect (fetches->load() <= 1);
            {
                PolyBriskAudioProcessorEditor other (processor);
                other.showAbout ([] (const juce::String&, int, int, ui::kit::FetchCancel& cancel)
                {
                    for (int i = 0; i < 100 && ! cancel.cancelled(); ++i)
                        juce::Thread::sleep (10);

                    return ui::kit::FetchResponse {};
                });
                other.aboutLauncher().get()->checkNow();
            }
            const auto stateAfter = [&processor] { juce::MemoryBlock b; processor.getStateInformation (b); return b; }();
            expect (stateBefore == stateAfter, "About and the update check do not touch the state");
        }

        beginTest ("Knob menu: default and value entry stay; routes to the knob can be added, edited and removed; macro assignments are listed");
        {
            TempFolder root;
            PolyBriskAudioProcessor processor (root.folder);
            PolyBriskAudioProcessorEditor editor (processor);
            auto& meta = processor.getMetaState();
            editor.showAdvancedTab (1);
            auto* cutoff = knobFor (editor, Dest::cutoff);
            expect (cutoff != nullptr);

            if (cutoff == nullptr)
                return;

            auto entries = flatten (cutoff->buildContextMenu());
            expect (find (entries, "Reset to Default") != nullptr && find (entries, "Enter Value...") != nullptr);
            expect (find (entries, "No modulation yet") != nullptr);
            const auto* add = find (entries, "Add Modulation / LFO 2");
            expect (add != nullptr && add->enabled);

            if (add != nullptr)
                add->action();

            expect (meta.getModRoutes().size() == 1 && meta.getModRoutes()[0].source == Source::lfo2 && meta.getModRoutes()[0].dest == Dest::cutoff);

            // 既定値へ戻す
            setParam (processor, ids::filterCutoff, 333.0f);
            if (const auto* reset = find (entries, "Reset to Default"))
                reset->action();
            const auto* definition = polybrisk::params::find (ids::filterCutoff);
            expectWithinAbsoluteError (processor.getValueTreeState().getRawParameterValue (ids::filterCutoff)->load(), definition->defaultValue, 0.5f);

            // マクロの割当も見える (別のデータ)
            meta.setMapping (1, { ids::filterCutoff, -0.2f, 0.35f, polybrisk::macro::Curve::linear });
            meta.setMacroName (1, "Open");
            entries = flatten (cutoff->buildContextMenu());
            expect (find (entries, "Open: -20 % ... +35 %") != nullptr);

            // ルートの編集: Polarity、On、Remove
            juce::String routePath;
            for (const auto& e : entries)
                if (e.path.startsWith ("LFO 2") && ! e.path.contains (" / "))
                    routePath = e.path;

            expect (routePath.isNotEmpty() && routePath.contains (juce::String (mod::pitchDepthSemitones * 0.0 + 2.5, 1) + " oct"), routePath);

            if (const auto* uni = find (entries, routePath + " / Unipolar (0..1)"))
                uni->action();
            expect (! meta.getModRoutes()[0].bipolar);

            if (const auto* on = find (entries, routePath + " / On"))
            {
                expect (on->ticked);
                on->action();
            }
            expect (! meta.getModRoutes()[0].enabled);

            entries = flatten (cutoff->buildContextMenu());
            const MenuEntry* remove = nullptr;
            for (const auto& e : entries)
                if (e.path.startsWith ("LFO 2") && e.path.endsWith (" / Remove"))
                    remove = &e;

            expect (remove != nullptr);
            if (remove != nullptr)
                remove->action();
            expect (meta.getModRoutes().empty());

            // 行き先にならないノブ: 既定値と値の入力だけ。Macro のノブ: Macro のソースは選べない
            std::vector<ui::ParamKnob*> knobs;
            collect (editor, knobs);
            for (auto* knob : knobs)
            {
                if (knob->modDest() == Dest::none)
                {
                    const auto plain = flatten (knob->buildContextMenu());
                    expect (find (plain, "Reset to Default") != nullptr && find (plain, "Add Modulation") == nullptr);
                    break;
                }
            }

            editor.showAdvancedTab (ui::AdvancedView::macrosTab);
            if (auto* macro = knobFor (editor, Dest::macro1))
            {
                const auto macroEntries = flatten (macro->buildContextMenu());
                const auto* fromMacro = find (macroEntries, "Add Modulation / Macro 2");
                const auto* fromLfo = find (macroEntries, "Add Modulation / LFO 1");
                expect (fromMacro != nullptr && ! fromMacro->enabled && fromLfo != nullptr && fromLfo->enabled);
            }

            // Simple: 一覧は見えるが、足す・変える項目はない
            meta.addModRoute ({ Source::lfo2, Dest::macro1, 0.4f, true, true });
            processor.getMetaState().setAdvancedView (false);
            PolyBriskAudioProcessorEditor simple (processor);
            if (auto* macro = knobFor (simple.getSimpleView(), Dest::macro1))
            {
                const auto simpleEntries = flatten (macro->buildContextMenu());
                bool listed = false, editable = false;

                for (const auto& e : simpleEntries)
                {
                    listed = listed || (e.path.startsWith ("LFO 2") && ! e.enabled);
                    editable = editable || e.path.contains ("Add Modulation") || e.path.endsWith ("Remove");
                }

                expect (listed && ! editable);
                expect (find (simpleEntries, "Reset to Default") != nullptr);
            }
        }

        beginTest ("Matrix: the rows show the routes, every control edits the same route, add and remove work, 16 is the limit");
        {
            TempFolder root;
            PolyBriskAudioProcessor processor (root.folder);
            PolyBriskAudioProcessorEditor editor (processor);
            auto& meta = processor.getMetaState();
            editor.showAdvancedTab (ui::AdvancedView::modulationTab);
            auto& matrix = editor.getAdvancedView().matrixEditor();
            expectEquals (matrix.numShownRows(), 0);

            // ほかの入口で足したルートが、一覧に出る
            meta.addModRoute ({ Source::lfo2, Dest::cutoff, 0.3f, true, true });
            meta.dispatchPendingMessages();
            expectEquals (matrix.numShownRows(), 1);
            auto& row = matrix.row (0);
            expect (row.source.isVisible() && row.source.getText() == "LFO 2" && row.dest.getText() == "Filter Cutoff");
            expectWithinAbsoluteError (row.amount.getValue(), 30.0, 0.05);
            expect (row.polarity.getButtonText() == "Bi" && row.on.getToggleState());
            expectEquals (row.note.getText(), juce::String::fromUTF8 ("\xc2\xb1") + "3.0 oct");

            // 一覧の部品での編集
            row.amount.setValue (-45.0, juce::sendNotificationSync);
            expectWithinAbsoluteError (meta.getModRoutes()[0].amount, -0.45f, 1.0e-4f);
            row.polarity.onClick();
            expect (! meta.getModRoutes()[0].bipolar && row.polarity.getButtonText() == "Uni");
            row.dest.setSelectedId (static_cast<int> (Dest::reverbMix) + 1, juce::sendNotificationSync);
            expect (meta.getModRoutes()[0].dest == Dest::reverbMix);
            row.source.setSelectedId (static_cast<int> (Source::velocity) + 1, juce::sendNotificationSync);
            expect (meta.getModRoutes()[0].source == Source::velocity);
            row.on.setToggleState (false, juce::sendNotificationSync);
            expect (! meta.getModRoutes()[0].enabled);
            expectEquals (row.note.getText(), juce::String ("Off"));

            // + Add route: 空の行。ソースを選ぶと、Polarity はそのソースの自然な範囲
            matrix.addButton().onClick();
            meta.dispatchPendingMessages();
            expectEquals (matrix.numShownRows(), 2);
            expectEquals (matrix.row (1).note.getText(), juce::String ("Choose a source"));
            matrix.row (1).source.setSelectedId (static_cast<int> (Source::keyTrack) + 1, juce::sendNotificationSync);
            expect (meta.getModRoutes()[1].bipolar);
            expectEquals (matrix.row (1).note.getText(), juce::String ("Choose a destination"));

            // 削除
            row.remove.onClick();
            meta.dispatchPendingMessages();
            expectEquals (matrix.numShownRows(), 1);
            expect (meta.getModRoutes()[0].source == Source::keyTrack);

            while (meta.addModRoute ({ Source::modWheel, Dest::amp, 0.1f, false, true }) >= 0) {}
            meta.dispatchPendingMessages();
            expectEquals (matrix.numShownRows(), mod::maxRoutes);
            expect (! matrix.addButton().isEnabled());

            // 音色を読むと、一覧も入れ替わる
            processor.getPresetManager().load (0);
            meta.dispatchPendingMessages();
            expectEquals (matrix.numShownRows(), 0);
            expect (matrix.addButton().isEnabled());
        }

        beginTest ("Reasons: a route that cannot be heard says why (off, loop, FX off, wrong wave, bypass)");
        {
            TempFolder root;
            PolyBriskAudioProcessor processor (root.folder);
            auto& apvts = processor.getValueTreeState();
            const auto problem = [&apvts] (Source s, Dest d, float amount = 0.5f, bool enabled = true)
            {
                return ui::modRouteProblem ({ s, d, amount, false, enabled }, apvts);
            };

            setParam (processor, ids::oscA.wave, 0.0f);
            setParam (processor, ids::oscB.enabled, 0.0f);
            setParam (processor, ids::reverbEnabled, 0.0f);
            setParam (processor, ids::delayEnabled, 1.0f);
            setParam (processor, ids::oscA.unisonVoices, 1.0f);

            expectEquals (problem (Source::lfo1, Dest::cutoff), juce::String());
            expectEquals (problem (Source::none, Dest::cutoff), juce::String ("Choose a source"));
            expectEquals (problem (Source::lfo1, Dest::none), juce::String ("Choose a destination"));
            expectEquals (problem (Source::lfo1, Dest::cutoff, 0.5f, false), juce::String ("Off"));
            expectEquals (problem (Source::lfo1, Dest::cutoff, 0.0f), juce::String ("Amount is 0"));
            expectEquals (problem (Source::macro1, Dest::macro4), juce::String ("Macro to Macro would loop: not applied"));
            expectEquals (problem (Source::lfo1, Dest::oscAPulseWidth), juce::String ("OSC A is not a Pulse wave"));
            expectEquals (problem (Source::lfo1, Dest::oscBLevel), juce::String ("OSC B is off"));
            expectEquals (problem (Source::lfo1, Dest::oscADetune), juce::String ("OSC A has 1 unison voice: no detune"));
            expectEquals (problem (Source::lfo1, Dest::reverbMix), juce::String ("Reverb is off"));
            expectEquals (problem (Source::lfo1, Dest::delayMix), juce::String());

            setParam (processor, ids::fxBypass, 1.0f);
            expectEquals (problem (Source::lfo1, Dest::delayMix), juce::String ("FX Bypass is on"));
            setParam (processor, ids::oscA.wave, 6.0f);
            expectEquals (problem (Source::lfo1, Dest::oscAPitch), juce::String ("OSC A is Noise: it has no pitch"));
            setParam (processor, ids::oscA.wave, 2.0f);
            expectEquals (problem (Source::lfo1, Dest::oscAPulseWidth), juce::String());
        }

        beginTest ("Source chips: the destination menu makes a route; fixed modulation is listed with its present amounts");
        {
            TempFolder root;
            PolyBriskAudioProcessor processor (root.folder);
            PolyBriskAudioProcessorEditor editor (processor);
            auto& meta = processor.getMetaState();
            editor.showAdvancedTab (ui::AdvancedView::modulationTab);
            auto& chips = editor.getAdvancedView().modSourceBar();

            const auto entries = flatten (chips.buildDestinationMenu (Source::macro1));
            const auto* toPan = find (entries, "Amp / Pan");
            const auto* toMacro = find (entries, "Macros / Macro 2");
            const auto* toReverb = find (entries, "FX Reverb / Reverb Mix");
            expect (toPan != nullptr && toPan->enabled && toReverb != nullptr && toReverb->enabled);
            expect (toMacro != nullptr && ! toMacro->enabled, "Macro to Macro cannot be made");
            expect (find (entries, "Output Gain") == nullptr && find (entries, "Preset Level") == nullptr && find (entries, "Delay Time") == nullptr);

            if (toPan != nullptr)
                toPan->action();

            expect (meta.getModRoutes().size() == 1 && meta.getModRoutes()[0] == mod::Route { Source::macro1, Dest::pan, ui::defaultRouteAmount, false, true });

        }

        beginTest ("Fixed: every built-in route with where to set it, its value and whether it works (and why not)");
        {
            TempFolder root;
            PolyBriskAudioProcessor processor (root.folder);
            PolyBriskAudioProcessorEditor ed (processor);
            ed.showAdvancedTab (ui::AdvancedView::modulationTab);
            ed.getAdvancedView().modulationView().show (ui::ModulationTab::Sub::fixed);
            auto& fixed = ed.getAdvancedView().fixedRoutesView();
            const auto lineOf = [&fixed] (const juce::String& route) -> ui::FixedRoutesView::Line
            {
                for (const auto& l : fixed.lines())
                    if (l.route == route)
                        return l;

                return {};
            };

            setParam (processor, ids::filterKeyTrack, 30.0f);
            setParam (processor, ids::lfoPitch, 0.0f);
            setParam (processor, ids::lfoPulseWidth, 40.0f);
            setParam (processor, ids::oscA.wave, 0.0f);
            setParam (processor, ids::oscB.wave, 0.0f);
            setParam (processor, ids::transientEnabled, 0.0f);
            setParam (processor, ids::transientPitchSnap, 12.0f);
            fixed.refresh();
            expectEquals (static_cast<int> (fixed.lines().size()), ui::FixedRoutesView::numLines);

            auto key = lineOf ("Key > Cutoff");
            expect (key.active && key.value == "30.0 %" && key.status == "Active" && key.where == "Filter & Mod  >  Filter  >  Key Track", key.where + " " + key.value);
            auto pitch = lineOf ("LFO 1 > Pitch");
            expect (! pitch.active && pitch.status == "Off (0)" && pitch.where.startsWith ("Filter & Mod  >  LFO"));
            expectEquals (lineOf ("LFO 1 > Pulse Width").status, juce::String ("No OSC plays a Pulse wave"));
            expectEquals (lineOf ("Transient > Pitch").status, juce::String ("Transient is off"));
            expect (lineOf ("Mod Wheel > Vibrato").where.startsWith ("Performance  >  Vibrato"));
            expect (lineOf ("Transient > Pitch").where.startsWith ("OSC  >  Transient"));
            expect (lineOf ("Macro 1 > its targets").where.startsWith ("Macros  >  "));

            // 条件がそろえば、効いている
            setParam (processor, ids::oscA.wave, 2.0f);     // OSC A は既定で ON (OSC B は OFF なので、Pulse にしても効かない)
            setParam (processor, ids::transientEnabled, 1.0f);
            setParam (processor, ids::transientMode, 1.0f);
            setParam (processor, ids::transientAmount, 50.0f);
            fixed.refresh();
            expect (lineOf ("LFO 1 > Pulse Width").active && lineOf ("Transient > Pitch").active);
            setParam (processor, ids::transientMode, 0.0f);
            fixed.refresh();
            expectEquals (lineOf ("Transient > Pitch").status, juce::String ("Mode is Noise Burst"));

            // 全部の行が、画面の高さに収まる (スクロールしない)
            expect (ui::FixedRoutesView::fullHeight <= fixed.getHeight(), juce::String (fixed.getHeight()));
        }

        beginTest ("Modulation tab: Sources / Matrix / Fixed sub-tabs, Matrix first, one screen at a time, and nothing scrolls");
        {
            TempFolder root;
            PolyBriskAudioProcessor processor (root.folder);
            PolyBriskAudioProcessorEditor editor (processor);
            using Sub = ui::ModulationTab::Sub;
            auto& advanced = editor.getAdvancedView();
            auto& tab = advanced.modulationView();
            editor.showAdvancedTab (ui::AdvancedView::modulationTab);
            expect (tab.isVisible() && tab.getParentComponent() != nullptr && tab.getWidth() > 0);
            expect (tab.shown() == Sub::matrix, "Matrix is shown first");
            expect (tab.button (Sub::matrix).getToggleState() && ! tab.button (Sub::sources).getToggleState());

            for (const auto sub : { Sub::sources, Sub::matrix, Sub::fixed })
            {
                clickButton (tab.button (sub));   // 本物のクリックと同じ経路 (マウスの押し・離し)
                expect (tab.shown() == sub);

                for (const auto other : { Sub::sources, Sub::matrix, Sub::fixed })
                    expect (tab.content (other).isVisible() == (other == sub));

                // 画面の中身は、タブの中に収まる (Viewport に入っていない: スクロールの仕組みがない)
                expect (tab.getLocalBounds().contains (tab.content (sub).getBounds()));
                expect (tab.findParentComponentOfClass<juce::Viewport>() == nullptr);

                // 選ばれているボタンは 1 つだけ (2 つが選ばれたままになる不具合の再発の防止)
                for (const auto other : { Sub::sources, Sub::matrix, Sub::fixed })
                    expect (tab.button (other).getToggleState() == (other == sub), "only the shown sub-tab is selected");
            }

            // 同じボタンをもう一度押しても、選択は外れない
            clickButton (tab.button (Sub::fixed));
            expect (tab.shown() == Sub::fixed && tab.button (Sub::fixed).getToggleState());
            clickButton (tab.button (Sub::sources));
            clickButton (tab.button (Sub::matrix));
            expect (tab.button (Sub::matrix).getToggleState() && ! tab.button (Sub::sources).getToggleState() && ! tab.button (Sub::fixed).getToggleState());

            // Sources: 4 つのセクション (LFO 1・LFO 2・Mod Envelope 1・2) が、画面の高さに収まる
            auto& sources = dynamic_cast<ui::Page&> (tab.content (Sub::sources));
            expect (sources.layout (sources.getWidth(), false) <= sources.getHeight(),
                    "Sources needs " + juce::String (sources.layout (sources.getWidth(), false)) + " px, has " + juce::String (sources.getHeight()));

            // Matrix: 16 行と Add route の行が、画面の高さに収まる
            expect (ui::ModMatrixEditor::fullHeight <= advanced.matrixEditor().getHeight(),
                    "Matrix needs " + juce::String (ui::ModMatrixEditor::fullHeight) + " px, has " + juce::String (advanced.matrixEditor().getHeight()));

            // ほかのタブも、標準の大きさでは縦にスクロールしない (OSC は、いちばん長い Pulse の行で)
            setParam (processor, ids::oscA.wave, 2.0f);
            setParam (processor, ids::oscB.wave, 2.0f);

            // タブを開いた状態 (チップの列の有無で高さが変わる) で、そのタブを確かめる
            int viewportTabs = 0;

            for (int tabIndex = 0; tabIndex < PolyBriskAudioProcessorEditor::numAdvancedTabs; ++tabIndex)
            {
                editor.showAdvancedTab (tabIndex);

                if (auto* viewport = dynamic_cast<juce::Viewport*> (advanced.tabContent (tabIndex)))
                {
                    ++viewportTabs;
                    auto* content = viewport->getViewedComponent();
                    expect (content != nullptr && content->getHeight() <= viewport->getMaximumVisibleHeight(),
                            "tab " + juce::String (tabIndex) + ": " + juce::String (content != nullptr ? content->getHeight() : -1) + " > " + juce::String (viewport->getMaximumVisibleHeight()));
                }
            }

            expectEquals (viewportTabs, 5);

            // サブタブの選択は保存しない: 新しく開いたエディターは Matrix から
            tab.show (Sub::fixed);
            PolyBriskAudioProcessorEditor again (processor);
            expect (again.getAdvancedView().modulationView().shown() == Sub::matrix);
        }

        beginTest ("Matrix with 0, 1, 8, 9 and 16 routes: every row and the footer are inside the screen; the count is on the sub-tab");
        {
            TempFolder root;
            PolyBriskAudioProcessor processor (root.folder);
            PolyBriskAudioProcessorEditor editor (processor);
            auto& meta = processor.getMetaState();
            auto& advanced = editor.getAdvancedView();
            auto& matrix = advanced.matrixEditor();
            auto& tab = advanced.modulationView();
            editor.showAdvancedTab (ui::AdvancedView::modulationTab);
            const auto visibleArea = matrix.getLocalBounds();

            for (const int wanted : { 0, 1, 8, 9, 16 })
            {
                meta.clearModRoutes();

                for (int i = 0; i < wanted; ++i)
                    meta.addModRoute ({ Source::lfo2, static_cast<Dest> (1 + i), 0.1f, true, true });

                meta.dispatchPendingMessages();
                advanced.refresh();
                expectEquals (matrix.numShownRows(), wanted);
                expectEquals (tab.button (ui::ModulationTab::Sub::matrix).getButtonText(),
                              wanted > 0 ? "Matrix (" + juce::String (wanted) + ")" : juce::String ("Matrix"));

                for (int i = 0; i < mod::maxRoutes; ++i)
                {
                    auto& r = matrix.row (i);

                    for (auto* c : std::initializer_list<juce::Component*> { &r.on, &r.source, &r.dest, &r.amount, &r.polarity, &r.remove, &r.note })
                    {
                        expect (c->isVisible() == (i < wanted));

                        if (i < wanted)
                            expect (visibleArea.contains (c->getBounds()), "row " + juce::String (i) + " is cut off");
                    }
                }

                expect (visibleArea.contains (matrix.addButton().getBounds()), "Add route is cut off at " + juce::String (wanted));
                expect (matrix.addButton().isEnabled() == (wanted < mod::maxRoutes));
            }

            // 足したばかりの行は短い間だけ明るい。まとめて変わったとき (音色の読み込み) は明るくしない
            meta.clearModRoutes();
            meta.dispatchPendingMessages();
            meta.addModRoute ({ Source::lfo1, Dest::cutoff, 0.2f, true, true });
            meta.dispatchPendingMessages();
            expectEquals (matrix.highlightedRow(), 0);
            processor.getPresetManager().load (0);
            meta.dispatchPendingMessages();
            expectEquals (matrix.highlightedRow(), -1);

            // 描いても落ちない (16 行、強調あり)
            for (int i = 0; i < mod::maxRoutes; ++i)
                meta.addModRoute ({ Source::modWheel, Dest::amp, 0.1f, false, true });
            meta.dispatchPendingMessages();
            expect (editor.createComponentSnapshot (editor.getLocalBounds(), true, 1.0f).isValid());
        }

        beginTest ("Routes made outside the Matrix screen (drop on a knob, chip menu) appear in the Matrix and keep their rings");
        {
            TempFolder root;
            PolyBriskAudioProcessor processor (root.folder);
            PolyBriskAudioProcessorEditor editor (processor);
            auto& advanced = editor.getAdvancedView();
            editor.showAdvancedTab (ui::AdvancedView::modulationTab);
            advanced.modulationView().show (ui::ModulationTab::Sub::sources);

            // Sources の画面を出したまま、チップのメニューから足す
            const auto entries = flatten (advanced.modSourceBar().buildDestinationMenu (Source::lfo2));
            if (const auto* toCutoff = find (entries, "Filter / Filter Cutoff"))
                toCutoff->action();

            processor.getMetaState().dispatchPendingMessages();
            expectEquals (advanced.matrixEditor().numShownRows(), 1);
            expect (advanced.modulationView().shown() == ui::ModulationTab::Sub::sources, "the sub-tab does not jump");
            advanced.refresh();
            expectEquals (advanced.modulationView().button (ui::ModulationTab::Sub::matrix).getButtonText(), juce::String ("Matrix (1)"));

            // ほかのタブのノブへのドロップ
            editor.showAdvancedTab (1);
            if (auto* resonance = knobFor (editor, Dest::resonance))
            {
                resonance->itemDropped (dragOf (Source::velocity, advanced.modSourceBar()));
                editor.refreshModKnobs();
                expect (resonance->ring().shown);
            }

            processor.getMetaState().dispatchPendingMessages();
            expectEquals (advanced.matrixEditor().numShownRows(), 2);
        }

        beginTest ("Tabs: those with knobs a chip can be dropped on come first and show the chips; the others come after and do not");
        {
            TempFolder root;
            PolyBriskAudioProcessor processor (root.folder);
            PolyBriskAudioProcessorEditor editor (processor);
            auto& advanced = editor.getAdvancedView();
            auto& bar = advanced.modSourceBar();
            bool seenTabWithoutChips = false;

            for (int tab = 0; tab < PolyBriskAudioProcessorEditor::numAdvancedTabs; ++tab)
            {
                editor.showAdvancedTab (tab);
                auto* content = advanced.tabContent (tab);
                expect (content != nullptr);

                // このタブに、チップを受けられるノブがあるか (どれか 1 つのソースを受ければよい)
                std::vector<ui::ParamKnob*> knobs;
                collect (*content, knobs);
                const bool droppable = std::any_of (knobs.begin(), knobs.end(), [&bar] (ui::ParamKnob* k)
                {
                    for (int s = 1; s < mod::numSources; ++s)   // 0 は none
                        if (k->isInterestedInDragSource (dragOf (static_cast<Source> (s), bar)))
                            return true;
                    return false;
                });

                expect (droppable == ui::AdvancedView::showsSourceBar (tab), "tab " + juce::String (tab) + (droppable ? " has drop targets" : " has none"));
                expect (bar.isVisible() == droppable, "chips on tab " + juce::String (tab));

                if (bar.isVisible())
                {
                    expect (! seenTabWithoutChips, "tabs with chips come first");
                    expectEquals (bar.getBottom(), advanced.getHeight());
                    expect (content->getBottom() <= bar.getY() + 1);
                }
                else
                {
                    seenTabWithoutChips = true;
                }
            }
        }

        beginTest ("Opening, drawing and closing the editor does not change the sound of a patch with routes");
        {
            TempFolder root;
            const std::vector<TimedMidi> notes { { 0, juce::MidiMessage::noteOn (1, 57, 0.8f) }, { 300, juce::MidiMessage::controllerEvent (1, 1, 100) } };

            const auto render = [&] (bool withEditor)
            {
                PolyBriskAudioProcessor processor (root.folder);
                processor.getPresetManager().load (2);
                processor.getMetaState().addModRoute ({ Source::lfo2, Dest::cutoff, 0.3f, true, true });
                processor.getMetaState().addModRoute ({ Source::modWheel, Dest::reverbMix, 0.5f, false, true });
                processor.getMetaState().addModRoute ({ Source::modEnv1, Dest::macro1, 0.5f, false, true });
                std::unique_ptr<PolyBriskAudioProcessorEditor> editor;

                if (withEditor)
                {
                    editor = std::make_unique<PolyBriskAudioProcessorEditor> (processor);
                    editor->showAdvancedTab (ui::AdvancedView::modulationTab);
                }

                auto first = polybrisk::test::renderProcessor (processor, 48000.0, { 256 }, 12000, notes);

                if (editor != nullptr)
                {
                    editor->refreshModKnobs();
                    editor->createComponentSnapshot (editor->getLocalBounds(), true, 1.0f);
                    editor.reset();
                }

                return first;
            };

            const auto without = render (false), with = render (true);
            expect (without.getMagnitude (0, 12000) > 0.01f);
            expect (std::memcmp (without.getReadPointer (0), with.getReadPointer (0), sizeof (float) * 12000) == 0
                    && std::memcmp (without.getReadPointer (1), with.getReadPointer (1), sizeof (float) * 12000) == 0);
        }
    }
};

const ModUiTests modUiTests;
} // namespace
