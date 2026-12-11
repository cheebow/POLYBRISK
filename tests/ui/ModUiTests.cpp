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

            editor.showAdvancedTab (6);     // Macros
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

            editor.showAdvancedTab (6);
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

            auto& fixed = editor.getAdvancedView().fixedRoutesView();
            setParam (processor, ids::filterKeyTrack, 30.0f);
            setParam (processor, ids::lfoPitch, 0.0f);
            fixed.refresh();
            const auto joined = fixed.lines().joinIntoString ("\n");
            expect (joined.contains ("Key > Cutoff\tFilter: Key Track  30.0 %"), joined);
            expect (joined.contains ("0LFO 1 > Pitch\tLFO: > Pitch  0 (off)"));
            expect (joined.contains ("Mod Wheel > Vibrato") && joined.contains ("Velocity > Amp") && joined.contains ("Macro 1 > its targets"));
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
