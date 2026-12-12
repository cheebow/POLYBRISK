#include "PluginProcessor.h"
#include "TestHelpers.h"
#include "state/Parameters.h"
#include "state/PresetSerializer.h"
#include "state/StateSerializer.h"
#include "synth/ModMatrix.h"

#include <cmath>

/** Mod Matrix の保存と互換性 (D-096、SPEC §7.8): DAW の状態 (XML) とプリセット (JSON) への保存と復元、
    新しい機能を使っていない音色のファイルが前の版と同じ内容であること、前の版の状態の読み込み、壊れたデータ。 */
namespace
{
namespace ids = polybrisk::params::id;
namespace mod = polybrisk::mod;
using mod::Dest;
using mod::Source;
using polybrisk::test::readFixture;
using polybrisk::test::restoreStateFromXml;
using polybrisk::test::stateAsXml;

void setParam (PolyBriskAudioProcessor& processor, const char* parameterId, float realValue)
{
    auto* param = processor.getValueTreeState().getParameter (parameterId);
    param->setValueNotifyingHost (param->convertTo0to1 (realValue));
}

float getParam (PolyBriskAudioProcessor& processor, const char* parameterId)
{
    return processor.getValueTreeState().getRawParameterValue (parameterId)->load();
}

void addExampleRoutes (polybrisk::MetaState& meta)
{
    meta.addModRoute ({ Source::lfo2, Dest::cutoff, 0.3f, true, true });
    meta.addModRoute ({ Source::modEnv1, Dest::oscBPitch, -0.25f, false, true });
    meta.addModRoute ({ Source::velocity, Dest::reverbMix, 0.5f, false, false });
    meta.addModRoute ({ Source::macro1, Dest::macro2, 1.0f, false, true });     // 効かないルートも、消さずに保存する
    meta.addModRoute ({ Source::keyTrack, Dest::none, 0.0f, true, true });      // 編集の途中 (行き先がまだない)
}

juce::String presetJson (PolyBriskAudioProcessor& processor)
{
    polybrisk::PresetInfo info;
    info.id = "11111111-2222-3333-4444-555555555555";
    info.name = "Matrix Test";
    info.category = "Lead";
    return polybrisk::preset::toJson (processor.getValueTreeState(), processor.getMetaState(), info);
}

bool loadPresetJson (PolyBriskAudioProcessor& processor, const juce::String& json)
{
    polybrisk::preset::Parsed parsed;
    return polybrisk::preset::parse (json, parsed).wasOk()
        && polybrisk::preset::apply (parsed, processor.getValueTreeState(), processor.getMetaState(), false);
}

class ModMatrixStateTests final : public juce::UnitTest
{
public:
    ModMatrixStateTests() : juce::UnitTest ("Mod Matrix (state and presets: saving, restoring, older and broken data)", "state") {}

    void runTest() override
    {
        beginTest ("A sound that does not use the new features is saved exactly as before: no new parameters, no matrix");
        {
            const polybrisk::test::TempFolder root;
            PolyBriskAudioProcessor processor (root.folder);
            processor.getPresetManager().load (7);

            const auto xml = stateAsXml (processor);
            const auto json = presetJson (processor);

            for (const auto& text : { xml, json })
            {
                expect (! text.contains ("lfo2.") && ! text.contains ("modEnv") && ! text.containsIgnoreCase ("modMatrix"));
                expect (text.contains ("preset.level"));
            }

            // 後から足したパラメーターだけが省かれる: 既存の 140 個は、既定値でも必ず書く
            int written = 0;
            for (const auto& d : polybrisk::params::all())
                written += xml.contains ("id=\"" + juce::String (d.id) + "\"") ? 1 : 0;
            expectEquals (written, 140);

            // 既定値に戻すと、また書かれなくなる
            setParam (processor, ids::lfo2Rate, 5.0f);
            expect (stateAsXml (processor).contains ("lfo2.rate") && presetJson (processor).contains ("lfo2.rate"));
            setParam (processor, ids::lfo2Rate, 2.0f);
            expect (! stateAsXml (processor).contains ("lfo2.") && ! presetJson (processor).contains ("lfo2."));
        }

        beginTest ("DAW state: routes and the new parameters come back exactly; the matrix sits directly under META");
        {
            const polybrisk::test::TempFolder root;
            PolyBriskAudioProcessor source (root.folder);
            source.getPresetManager().load (2);
            addExampleRoutes (source.getMetaState());
            setParam (source, ids::lfo2Wave, 3.0f);
            setParam (source, ids::lfo2Sync, 1.0f);
            setParam (source, ids::lfo2Division, 5.0f);
            setParam (source, ids::lfo2Scope, 1.0f);
            setParam (source, ids::lfo2Trigger, 1.0f);
            setParam (source, ids::modEnvs[0].attack, 123.0f);
            setParam (source, ids::modEnvs[1].sustain, 45.0f);

            const auto xml = stateAsXml (source);
            const auto parsed = juce::parseXML (xml);
            expect (parsed != nullptr);

            if (parsed != nullptr)
            {
                const auto* meta = parsed->getChildByName ("META");
                expect (meta != nullptr && meta->getChildByName ("MODMATRIX") != nullptr);
                expectEquals (parsed->getIntAttribute ("stateVersion"), 1, "the state version is not raised");

                if (meta != nullptr && meta->getChildByName ("MODMATRIX") != nullptr)
                {
                    const auto* first = meta->getChildByName ("MODMATRIX")->getFirstChildElement();
                    expectEquals (meta->getChildByName ("MODMATRIX")->getNumChildElements(), 5);
                    expectEquals (first->getStringAttribute ("source"), juce::String ("lfo2"));
                    expectEquals (first->getStringAttribute ("dest"), juce::String ("filter.cutoff"));
                    expectEquals (first->getStringAttribute ("polarity"), juce::String ("bipolar"));
                }
            }

            PolyBriskAudioProcessor restored (root.folder);
            restored.getMetaState().addModRoute ({ Source::aftertouch, Dest::pan, 1.0f, false, true });   // 上書きされる
            restoreStateFromXml (restored, xml);
            expect (restored.getMetaState().getModRoutes() == source.getMetaState().getModRoutes());
            expectEquals (getParam (restored, ids::lfo2Wave), 3.0f);
            expectEquals (getParam (restored, ids::lfo2Sync), 1.0f);
            expectEquals (getParam (restored, ids::lfo2Division), 5.0f);
            expectEquals (getParam (restored, ids::lfo2Scope), 1.0f);
            expectEquals (getParam (restored, ids::lfo2Trigger), 1.0f);
            expectWithinAbsoluteError (getParam (restored, ids::modEnvs[0].attack), 123.0f, 1.0e-3f);
            expectWithinAbsoluteError (getParam (restored, ids::modEnvs[1].sustain), 45.0f, 1.0e-4f);
            expectEquals (stateAsXml (restored), xml, "saving again gives the same state");
        }

        beginTest ("Preset: routes and the new parameters come back; the schema version is not raised");
        {
            const polybrisk::test::TempFolder root;
            PolyBriskAudioProcessor source (root.folder);
            source.getPresetManager().load (4);
            addExampleRoutes (source.getMetaState());
            setParam (source, ids::lfo2Scope, 1.0f);
            setParam (source, ids::modEnvs[0].decay, 800.0f);

            const auto json = presetJson (source);
            const auto root1 = juce::JSON::parse (json);
            expectEquals (static_cast<int> (root1["schemaVersion"]), 1);
            expect (root1["modMatrix"].isArray() && root1["modMatrix"].size() == 5);
            expectEquals (root1["modMatrix"][1]["source"].toString(), juce::String ("modEnv1"));
            expectEquals (root1["modMatrix"][1]["dest"].toString(), juce::String ("osc.b.pitch"));
            expectEquals (root1["modMatrix"][1]["polarity"].toString(), juce::String ("unipolar"));
            expectEquals (root1["parameters"]["lfo2.scope"].toString(), juce::String ("Global"));

            PolyBriskAudioProcessor restored (root.folder);
            expect (loadPresetJson (restored, json));
            expect (restored.getMetaState().getModRoutes() == source.getMetaState().getModRoutes());
            expectEquals (getParam (restored, ids::lfo2Scope), 1.0f);
            expectWithinAbsoluteError (getParam (restored, ids::modEnvs[0].decay), 800.0f, 0.1f);
            expect (! restored.getMetaState().isDirty());
            expectEquals (presetJson (restored), json);

            // ルートのないプリセットを読むと、ルートも新しいパラメーターも元に戻る
            restored.getPresetManager().load (4);
            expect (restored.getMetaState().getModRoutes().empty());
            expectEquals (getParam (restored, ids::lfo2Scope), 0.0f);
            expectWithinAbsoluteError (getParam (restored, ids::modEnvs[0].decay), 300.0f, 0.01f);
        }

        beginTest ("A state saved by 0.1.0 clears the matrix and puts the new parameters at their defaults");
        {
            const polybrisk::test::TempFolder root;
            PolyBriskAudioProcessor processor (root.folder);
            addExampleRoutes (processor.getMetaState());
            setParam (processor, ids::lfo2Rate, 9.0f);
            setParam (processor, ids::modEnvs[1].release, 3000.0f);

            restoreStateFromXml (processor, readFixture ("state-0.1.0-anthem-saw.xml"));
            expect (processor.getMetaState().getModRoutes().empty());

            for (const auto& d : polybrisk::params::all())
                if (polybrisk::params::isLaterAddition (d))
                    expectWithinAbsoluteError (getParam (processor, d.id), d.defaultValue, 1.0e-4f, d.id);
        }

        beginTest ("Unknown sources and destinations are skipped, too many routes are cut, amounts are tidied; the rest is kept");
        {
            const polybrisk::test::TempFolder root;
            PolyBriskAudioProcessor processor (root.folder);
            auto xml = juce::parseXML (stateAsXml (processor));
            auto* matrix = xml->getChildByName ("META")->createNewChildElement ("MODMATRIX");

            const auto add = [matrix] (const char* source, const char* dest, const char* amount, const char* polarity, const char* enabled)
            {
                auto* route = matrix->createNewChildElement ("ROUTE");
                route->setAttribute ("source", source);
                route->setAttribute ("dest", dest);
                if (amount != nullptr)   route->setAttribute ("amount", amount);
                if (polarity != nullptr) route->setAttribute ("polarity", polarity);
                if (enabled != nullptr)  route->setAttribute ("enabled", enabled);
            };

            add ("lfo1", "pan", "0.5", nullptr, nullptr);                   // Polarity なし: LFO は両極、enabled なし: On
            add ("lfo9", "pan", "0.5", "bipolar", "1");                     // 知らないソース: 読み飛ばす
            add ("velocity", "output.gain", "0.5", "unipolar", "1");        // OUT は行き先ではない: 読み飛ばす
            add ("velocity", "preset.level", "0.5", "unipolar", "1");
            add ("velocity", "amp", "7", "unipolar", "0");                  // 範囲の外: 収める
            add ("modWheel", "fx.delay.mix", "nan", "sideways", "1");       // 非有限: 0。知らない Polarity: ソースの自然な範囲
            add ("", "", "0.25", "unipolar", "1");                          // 編集の途中

            for (int i = 0; i < 20; ++i)
                add ("aftertouch", "filter.cutoff", "0.1", "unipolar", "1");

            restoreStateFromXml (processor, xml->toString());
            const auto routes = processor.getMetaState().getModRoutes();
            expectEquals (static_cast<int> (routes.size()), mod::maxRoutes);
            expect (routes[0] == mod::Route { Source::lfo1, Dest::pan, 0.5f, true, true });
            expect (routes[1] == mod::Route { Source::velocity, Dest::amp, 1.0f, false, false });
            expect (routes[2] == mod::Route { Source::modWheel, Dest::delayMix, 0.0f, false, true });
            expect (routes[3] == mod::Route { Source::none, Dest::none, 0.25f, false, true });
            expect (routes[4].source == Source::aftertouch && routes[15].source == Source::aftertouch);
        }

        beginTest ("A structurally broken matrix in a DAW state rejects the whole state and leaves everything as it was");
        {
            const polybrisk::test::TempFolder root;
            PolyBriskAudioProcessor processor (root.folder);
            processor.getPresetManager().load (1);
            processor.getMetaState().addModRoute ({ Source::lfo2, Dest::pan, 0.4f, true, true });
            setParam (processor, ids::filterCutoff, 777.0f);
            const auto before = stateAsXml (processor);

            const auto broken = [&] (const std::function<void (juce::XmlElement&)>& damage)
            {
                auto xml = juce::parseXML (before);
                xml->getChildByName ("PARAMETERS")->getFirstChildElement()->setAttribute ("value", "0");   // 適用されれば変わる値
                damage (*xml->getChildByName ("META"));
                restoreStateFromXml (processor, xml->toString());
                return stateAsXml (processor) == before;
            };

            expect (broken ([] (juce::XmlElement& meta) { meta.getChildByName ("MODMATRIX")->createNewChildElement ("MAPPING"); }), "a child that is not a route");
            expect (broken ([] (juce::XmlElement& meta) { meta.getChildByName ("MODMATRIX")->getFirstChildElement()->setAttribute ("amount", "12abc"); }), "an amount that is not a number");
            expect (broken ([] (juce::XmlElement& meta) { meta.getChildByName ("MODMATRIX")->getFirstChildElement()->setAttribute ("enabled", "maybe"); }), "a flag that is not a flag");
            expect (broken ([] (juce::XmlElement& meta) { meta.createNewChildElement ("MODMATRIX"); }), "two matrices");

            // 対照: 壊していなければ適用される
            auto xml = juce::parseXML (before);
            xml->getChildByName ("PARAMETERS")->getFirstChildElement()->setAttribute ("value", "0");
            restoreStateFromXml (processor, xml->toString());
            expect (stateAsXml (processor) != before);
        }

        beginTest ("Preset: a broken or foreign modMatrix never blocks the preset; the usable routes are read");
        {
            const polybrisk::test::TempFolder root;
            PolyBriskAudioProcessor source (root.folder);
            source.getPresetManager().load (6);
            const auto plain = presetJson (source);

            const auto withMatrix = [&] (const juce::String& matrixJson)
            {
                return plain.upToLastOccurrenceOf ("}", false, false).trimEnd() + ",\n  \"modMatrix\": " + matrixJson + "\n}\n";
            };

            PolyBriskAudioProcessor processor (root.folder);
            expect (loadPresetJson (processor, withMatrix ("\"not an array\"")));
            expect (processor.getMetaState().getModRoutes().empty());

            expect (loadPresetJson (processor, withMatrix ("[ 3, \"x\", { \"source\": \"velocity\", \"dest\": \"pan\", \"amount\": 0.5 },"
                                                           " { \"source\": \"future\", \"dest\": \"pan\", \"amount\": 0.5 },"
                                                           " { \"source\": \"lfo2\", \"dest\": \"amp\", \"amount\": \"loud\", \"enabled\": false } ]")));
            const auto routes = processor.getMetaState().getModRoutes();
            expectEquals (static_cast<int> (routes.size()), 2);

            if (routes.size() == 2)
            {
                expect (routes[0] == mod::Route { Source::velocity, Dest::pan, 0.5f, false, true });
                expect (routes[1] == mod::Route { Source::lfo2, Dest::amp, 0.0f, true, false });
            }
        }

        beginTest ("Factory presets have no routes and leave the new parameters at their defaults");
        {
            const polybrisk::test::TempFolder root;
            PolyBriskAudioProcessor processor (root.folder);
            auto& presets = processor.getPresetManager();
            int checked = 0, added = 0;

            for (int i = 0; i < presets.getNumPresets(); ++i)
            {
                processor.getMetaState().addModRoute ({ Source::lfo2, Dest::pan, 0.4f, true, true });
                presets.load (i);

                // 0.2.0 で足した Factory 音色 (D-098) はルートを持つ。ここで確かめるのは、0.1.x からの 128 音色
                static const juce::StringArray addedIn020 {
                    "Wheel Riser Saw", "Breathing Saw", "Touch Layer Saw", "Offbeat Duck Saw", "Crescendo Wheel Brass", "Scoop Horns",
                    "Dynamic Section Brass", "Idol Fanfare Brass", "Auto Wah Brass", "Keyboard Spread Stab", "Hard Soft Rave Stab",
                    "Random Colour Stab", "Wheel Echo Stab", "Power Fifth Stack", "Arena Power Chord", "Festival Lead",
                    "Sparkle Hook Lead", "Pulse Motion Lead", "Sweep Sequence Pluck", "Accent Pluck", "Left Right Pluck",
                    "Drift Poly", "Morph Keys", "Wheel Phase Poly" };

                if (i < presets.getNumFactoryPresets() && addedIn020.contains (presets.getEntry (i).info.name))
                {
                    ++added;
                    expect (! processor.getMetaState().getModRoutes().empty(), "preset " + juce::String (i));
                    continue;
                }

                expect (processor.getMetaState().getModRoutes().empty(), "preset " + juce::String (i));

                for (const auto& d : polybrisk::params::all())
                    if (polybrisk::params::isLaterAddition (d))
                        expectWithinAbsoluteError (getParam (processor, d.id), d.defaultValue, 1.0e-4f, d.id);

                ++checked;
            }

            expectEquals (checked, 128);
            expectEquals (added, 24);
        }

        beginTest ("The Factory presets added in 0.2.0: every route changes the sound (none is decoration), and the output stays finite and below full scale");
        {
            polybrisk::test::TempFolder root ("mod-factory");
            PolyBriskAudioProcessor probe (root.folder);
            int tested = 0, routesTested = 0;

            for (int i = 0; i < probe.getPresetManager().getNumFactoryPresets(); ++i)
            {
                // 強く弾く和音、ホイールを上げる、アフタータッチ、再生中のホスト (128 BPM): どのソースも値を持つ弾き方
                const auto render = [&] (int routeToDrop) -> juce::AudioBuffer<float>
                {
                    PolyBriskAudioProcessor processor (root.folder);
                    expect (processor.getPresetManager().load (i).wasOk());
                    if (routeToDrop >= 0) processor.getMetaState().removeModRoute (routeToDrop);

                    std::vector<polybrisk::test::TimedMidi> events;
                    events.push_back ({ 0, juce::MidiMessage::controllerEvent (1, 1, 110) });
                    for (const int note : { 48, 60, 67, 76 })
                    {
                        events.push_back ({ 64, juce::MidiMessage::noteOn (1, note, 1.0f) });
                        events.push_back ({ 60000, juce::MidiMessage::noteOff (1, note) });
                    }
                    events.push_back ({ 4800, juce::MidiMessage::channelPressureChange (1, 110) });
                    return polybrisk::test::renderProcessor (processor, 48000.0, { 256 }, 72000, events, 128.0);
                };

                PolyBriskAudioProcessor processor (root.folder);
                expect (processor.getPresetManager().load (i).wasOk());
                const auto name = processor.getPresetManager().getEntry (i).info.name;
                const auto routes = processor.getMetaState().getModRoutes();
                if (routes.empty()) continue;

                const auto full = render (-1);
                float peak = 0.0f;
                bool finite = true;
                for (int ch = 0; ch < full.getNumChannels(); ++ch)
                    for (int n = 0; n < full.getNumSamples(); ++n)
                    {
                        const float v = full.getSample (ch, n);
                        finite = finite && std::isfinite (v);
                        peak = std::max (peak, std::abs (v));
                    }
                expect (finite && peak > 0.01f && peak < 1.0f, name + " peak " + juce::String (peak));

                for (int r = 0; r < static_cast<int> (routes.size()); ++r)
                {
                    const auto without = render (r);
                    float difference = 0.0f;
                    for (int ch = 0; ch < full.getNumChannels(); ++ch)
                        for (int n = 0; n < full.getNumSamples(); ++n)
                            difference = std::max (difference, std::abs (full.getSample (ch, n) - without.getSample (ch, n)));
                    expect (difference > 1.0e-3f, name + ": route " + juce::String (r + 1) + " (" + mod::info (routes[static_cast<std::size_t> (r)].source).name
                                                    + " > " + mod::info (routes[static_cast<std::size_t> (r)].dest).name + ") changes nothing");
                    ++routesTested;
                }

                ++tested;
            }

            expectEquals (tested, 24);
            expect (routesTested >= 24 * 3 - 4);
        }
    }
};

const ModMatrixStateTests modMatrixStateTests;
} // namespace
