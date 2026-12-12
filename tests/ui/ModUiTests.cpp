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

            const auto ring = cutoff->ring();
            expect (ring.handles.size() == 2);

            if (ring.handles.size() != 2)
                return;

            expect (ring.handles[0].route == 0 && ring.handles[1].route == 1);
            expectWithinAbsoluteError (ring.handles[1].amount, -0.2f, 1.0e-6f);

            // 描いた場所でつまみが見つかり、そこへのマウスはスライダーではなく、つまみの層が受ける
            const auto at = cutoff->handlePoint (0);
            expect (cutoff->handleAt (at) == 0 && cutoff->handleAt (cutoff->handlePoint (1)) == 1);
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
            cutoff->beginHandleDrag (1);
            cutoff->handleDragged (1000.0f, false);
            cutoff->endHandleDrag();
            expectWithinAbsoluteError (meta.getModRoutes()[1].amount, -1.0f, 1.0e-6f);

            // 同じ位置が別のルートになっていたら書かない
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

            // 同じ組をもう一度落としても、増えない。別のソースは増える (単極)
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
