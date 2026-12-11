#include "PluginProcessor.h"
#include "TestHelpers.h"
#include "state/Parameters.h"
#include "synth/ModMatrix.h"

#include <cmath>
#include <cstring>

/** Mod Matrix をプロセッサーを通して確かめる (D-096、SPEC §7.8): 追加したパラメーター、ルートの編集のモデル、
    Global の行き先 (FX・Detune・マクロ)、基準値と実効値、ホストへ書き戻さないこと。
    エンジンだけの検査は tests/dsp/ModMatrixTests.cpp、保存は tests/state/ModMatrixStateTests.cpp。 */
namespace
{
namespace ids = polybrisk::params::id;
namespace mod = polybrisk::mod;
using mod::Dest;
using mod::Source;
using polybrisk::test::TimedMidi;

constexpr double sr = 48000.0;

void setParam (PolyBriskAudioProcessor& processor, const char* parameterId, float realValue)
{
    auto* param = processor.getValueTreeState().getParameter (parameterId);
    param->setValueNotifyingHost (param->convertTo0to1 (realValue));
}

float getParam (PolyBriskAudioProcessor& processor, const char* parameterId)
{
    return processor.getValueTreeState().getRawParameterValue (parameterId)->load();
}

float effective (PolyBriskAudioProcessor& processor, const char* parameterId)
{
    return processor.getEffectiveValue (polybrisk::params::indexOf (parameterId));
}

juce::AudioBuffer<float> run (PolyBriskAudioProcessor& processor, int numSamples, const std::vector<TimedMidi>& events = {},
                              const std::vector<int>& blocks = { 256 })
{
    return polybrisk::test::renderProcessor (processor, sr, blocks, numSamples, events);
}

TimedMidi cc (int position, int controller, int value) { return { position, juce::MidiMessage::controllerEvent (1, controller, value) }; }
TimedMidi on (int position, int note, float velocity = 0.8f) { return { position, juce::MidiMessage::noteOn (1, note, velocity) }; }

bool identical (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
{
    return a.getNumSamples() == b.getNumSamples()
        && std::memcmp (a.getReadPointer (0), b.getReadPointer (0), sizeof (float) * static_cast<size_t> (a.getNumSamples())) == 0
        && std::memcmp (a.getReadPointer (1), b.getReadPointer (1), sizeof (float) * static_cast<size_t> (a.getNumSamples())) == 0;
}

float maxDifference (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
{
    float diff = 0.0f;

    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < a.getNumSamples(); ++i)
            diff = std::max (diff, std::abs (a.getSample (ch, i) - b.getSample (ch, i)));

    return diff;
}

/** パラメーターの通知を数える (ホストのオートメーションに見える変化)。 */
struct ChangeCounter final : juce::AudioProcessorListener
{
    void audioProcessorParameterChanged (juce::AudioProcessor*, int, float) override { ++values; }
    void audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails&) override { ++other; }
    void audioProcessorParameterChangeGestureBegin (juce::AudioProcessor*, int) override { ++gestures; }
    void audioProcessorParameterChangeGestureEnd (juce::AudioProcessor*, int) override {}

    int values = 0, other = 0, gestures = 0;
};

class ModRoutingTests final : public juce::UnitTest
{
public:
    ModRoutingTests() : juce::UnitTest ("Mod Matrix (processor: parameters, routes, global destinations, macros)", "state") {}

    void runTest() override
    {
        beginTest ("Parameters: the 140 existing ones keep their place and version hint; 14 new ones follow with version hint 2");
        {
            const auto definitions = polybrisk::params::all();
            expectEquals (static_cast<int> (definitions.size()), 154);
            expectEquals (polybrisk::params::indexOf (ids::presetLevel), 139);
            expectEquals (polybrisk::params::indexOf (ids::oscA.enabled), 0);

            const polybrisk::test::TempFolder root;
            PolyBriskAudioProcessor processor (root.folder);
            const auto& parameters = processor.getParameters();
            expectEquals (parameters.size(), 154);

            const char* const added[] = { "lfo2.wave", "lfo2.sync", "lfo2.rate", "lfo2.division", "lfo2.scope", "lfo2.trigger",
                                          "modEnv1.attack", "modEnv1.decay", "modEnv1.sustain", "modEnv1.release",
                                          "modEnv2.attack", "modEnv2.decay", "modEnv2.sustain", "modEnv2.release" };

            for (int i = 0; i < parameters.size(); ++i)
            {
                const auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*> (parameters[i]);
                expect (withId != nullptr);

                if (withId == nullptr)
                    continue;

                expectEquals (withId->paramID, juce::String (definitions[static_cast<size_t> (i)].id));
                expectEquals (withId->getVersionHint(), i < 140 ? 1 : 2, withId->paramID);
                expectEquals (definitions[static_cast<size_t> (i)].versionHint, i < 140 ? 1 : 2);

                if (i >= 140)
                    expectEquals (withId->paramID, juce::String (added[i - 140]));
            }

            // Global の行き先は、同じ ID の連続値のパラメーター。OUT と Preset Level は入っていない
            for (int d = mod::firstParamDest; d < mod::firstMacroDest; ++d)
            {
                const auto& info = mod::dests[static_cast<size_t> (d)];
                const auto* definition = polybrisk::params::find (info.parameterId);
                expect (definition != nullptr && definition->kind == polybrisk::params::Kind::continuous, info.id);
                expectEquals (juce::String (info.id), juce::String (info.parameterId));
            }

            for (const auto& info : mod::dests)
                expect (info.parameterId == nullptr
                        || (juce::String (info.parameterId) != ids::outputGain && juce::String (info.parameterId) != ids::presetLevel
                            && polybrisk::params::find (info.parameterId) != nullptr), info.id);
        }

        beginTest ("Route model: add, edit, remove; 16 at most; amounts are clamped; editing marks the sound as changed");
        {
            const polybrisk::test::TempFolder root;
            PolyBriskAudioProcessor processor (root.folder);
            auto& meta = processor.getMetaState();
            meta.setDirty (false);
            expect (meta.getModRoutes().empty() && meta.buildRouteTable().count == 0);

            expectEquals (meta.addModRoute ({ Source::lfo2, Dest::cutoff, 7.0f, true, true }), 0);
            expect (meta.isDirty());
            expectEquals (meta.getModRoutes()[0].amount, 1.0f);
            expectEquals (meta.addModRoute ({ Source::velocity, Dest::none, std::nanf (""), false, true }), 1);
            expectEquals (meta.getModRoutes()[1].amount, 0.0f);

            meta.setModRoute (1, { Source::velocity, Dest::pan, -0.5f, false, false });
            auto routes = meta.getModRoutes();
            expect (routes[1].dest == Dest::pan && ! routes[1].enabled && juce::exactlyEqual (routes[1].amount, -0.5f));
            meta.setModRoute (9, { Source::velocity, Dest::pan, 1.0f, false, true });     // 範囲の外: 何もしない
            expectEquals (static_cast<int> (meta.getModRoutes().size()), 2);

            meta.removeModRoute (0);
            routes = meta.getModRoutes();
            expect (routes.size() == 1 && routes[0].source == Source::velocity);

            for (int i = 1; i < mod::maxRoutes; ++i)
                expectEquals (meta.addModRoute ({ Source::modWheel, Dest::amp, 0.1f, false, true }), i);

            expectEquals (meta.addModRoute ({ Source::modWheel, Dest::amp, 0.1f, false, true }), -1, "the 17th route is refused");
            expectEquals (meta.buildRouteTable().count, mod::maxRoutes);

            meta.reset();
            expect (meta.getModRoutes().empty());
        }

        beginTest ("LFO 2 and Mod Envelope settings change nothing while there is no route (bit-identical output)");
        {
            const polybrisk::test::TempFolder root;
            const std::vector<TimedMidi> notes { on (0, 57), on (700, 64, 0.5f), { 20000, juce::MidiMessage::noteOff (1, 57) } };

            const auto render = [&] (bool changeSettings)
            {
                PolyBriskAudioProcessor processor (root.folder);
                processor.getPresetManager().load (3);

                if (changeSettings)
                {
                    setParam (processor, ids::lfo2Wave, 3.0f);
                    setParam (processor, ids::lfo2Rate, 11.0f);
                    setParam (processor, ids::lfo2Scope, 1.0f);
                    setParam (processor, ids::lfo2Trigger, 1.0f);
                    setParam (processor, ids::modEnvs[0].attack, 500.0f);
                    setParam (processor, ids::modEnvs[1].sustain, 70.0f);
                }

                return run (processor, 30000, notes);
            };

            const auto reference = render (false);
            expect (reference.getMagnitude (0, 30000) > 0.01f);
            expect (identical (reference, render (true)));
        }

        beginTest ("Global destination: the effective value moves, the host parameter and its automation do not");
        {
            const polybrisk::test::TempFolder root;
            PolyBriskAudioProcessor processor (root.folder);
            setParam (processor, ids::reverbMix, 20.0f);
            setParam (processor, ids::oscA.detune, 10.0f);
            processor.getMetaState().addModRoute ({ Source::modWheel, Dest::reverbMix, 0.5f, false, true });
            processor.getMetaState().addModRoute ({ Source::modWheel, Dest::oscADetune, -1.0f, false, true });
            processor.syncFromAudioThread();

            ChangeCounter counter;
            processor.addListener (&counter);

            run (processor, 12000, { cc (0, 1, 127) });
            expectWithinAbsoluteError (effective (processor, ids::reverbMix), 70.0f, 0.2f);     // 20 % + 100 % × 0.5
            expectWithinAbsoluteError (effective (processor, ids::oscA.detune), 0.0f, 0.01f);   // 下の端で止まる
            expectEquals (getParam (processor, ids::reverbMix), 20.0f);
            expectEquals (getParam (processor, ids::oscA.detune), 10.0f);

            // 画面の表示用の値は、再生中にオーディオスレッドが書く (止めると 0 に戻る)
            {
                processor.prepareToPlay (sr, 256);
                juce::AudioBuffer<float> buffer (2, 256);
                juce::MidiBuffer midi;
                midi.addEvent (juce::MidiMessage::controllerEvent (1, 1, 127), 0);

                for (int block = 0; block < 40; ++block)
                {
                    processor.processBlock (buffer, midi);
                    midi.clear();
                }

                expectWithinAbsoluteError (processor.getModSum (Dest::reverbMix), 0.5f, 1.0e-3f);
                expectWithinAbsoluteError (processor.getModSource (Source::modWheel), 1.0f, 1.0e-3f);
                processor.releaseResources();
                expectEquals (processor.getModSum (Dest::reverbMix), 0.0f);
            }

            run (processor, 12000, { cc (0, 1, 0) });
            expectWithinAbsoluteError (effective (processor, ids::reverbMix), 20.0f, 0.05f);
            processor.syncFromAudioThread();

            expectEquals (counter.values, 0, "no parameter was written back");
            expectEquals (counter.gestures, 0);
            processor.removeListener (&counter);

            // ノブを動かすと、基準値が動き、足し分はその上に乗る
            setParam (processor, ids::reverbMix, 40.0f);
            run (processor, 12000, { cc (0, 1, 127) });
            expectWithinAbsoluteError (effective (processor, ids::reverbMix), 90.0f, 0.2f);
            expectEquals (getParam (processor, ids::reverbMix), 40.0f);
        }

        beginTest ("Macro as a destination: its assignments follow the effective value; the macro knob stays; macro as a source reads it");
        {
            const polybrisk::test::TempFolder root;
            PolyBriskAudioProcessor processor (root.folder);
            auto& meta = processor.getMetaState();
            setParam (processor, ids::filterCutoff, 1000.0f);
            setParam (processor, ids::delayMix, 0.0f);
            expect (meta.setMapping (0, { ids::filterCutoff, -0.3f, 0.3f, polybrisk::macro::Curve::linear }));
            meta.addModRoute ({ Source::modWheel, Dest::macro1, 0.5f, false, true });       // 実効値 = 50 % + 50 % × ホイール
            meta.addModRoute ({ Source::macro1, Dest::delayMix, 1.0f, false, true });       // マクロの実効値を Delay Mix へ
            meta.addModRoute ({ Source::macro1, Dest::macro2, 1.0f, false, true });         // 循環: 効かない

            run (processor, 12000);
            const float neutral = effective (processor, ids::filterCutoff);
            expectWithinAbsoluteError (neutral, 1000.0f, 0.5f);
            expectWithinAbsoluteError (processor.getMacroEffective (0), 0.5f, 1.0e-4f);
            expectWithinAbsoluteError (effective (processor, ids::delayMix), 50.0f, 0.2f);

            run (processor, 12000, { cc (0, 1, 127) });
            expectWithinAbsoluteError (processor.getMacroEffective (0), 1.0f, 1.0e-3f);
            expectWithinAbsoluteError (processor.getMacroEffective (1), 0.5f, 1.0e-6f);     // Macro → Macro は効かない

            const auto* cutoff = processor.getValueTreeState().getParameter (ids::filterCutoff);
            const float expected = cutoff->convertFrom0to1 (cutoff->convertTo0to1 (1000.0f) + 0.3f);
            expectWithinAbsoluteError (effective (processor, ids::filterCutoff), expected, expected * 0.01f);
            expectWithinAbsoluteError (effective (processor, ids::delayMix), 100.0f, 0.3f);
            expectEquals (getParam (processor, ids::macros[0]), 50.0f, "the macro knob keeps its base value");
            expectWithinAbsoluteError (getParam (processor, ids::filterCutoff), 1000.0f, 0.01f);

            // マクロのノブ (基準値) を動かすと、その上に足し分が乗る (端で止まる)
            setParam (processor, ids::macros[0], 20.0f);
            run (processor, 24000, { cc (0, 1, 64) });
            expectWithinAbsoluteError (processor.getMacroEffective (0), 0.2f + 0.5f * 64.0f / 127.0f, 2.0e-3f);
        }

        beginTest ("FX modulated by a free-running LFO 2: the output does not depend on the host block size");
        {
            const polybrisk::test::TempFolder root;

            const auto render = [&] (const std::vector<int>& blocks, bool routed)
            {
                PolyBriskAudioProcessor processor (root.folder);
                processor.getPresetManager().load (0);
                setParam (processor, ids::lfo2Scope, 1.0f);     // Global
                setParam (processor, ids::lfo2Rate, 6.0f);
                setParam (processor, ids::driveEnabled, 1.0f);
                setParam (processor, ids::delayEnabled, 1.0f);
                setParam (processor, ids::phaserEnabled, 1.0f);

                if (routed)
                {
                    auto& meta = processor.getMetaState();
                    meta.addModRoute ({ Source::lfo2, Dest::driveAmount, 0.4f, true, true });
                    meta.addModRoute ({ Source::lfo2, Dest::delayMix, 0.3f, true, true });
                    meta.addModRoute ({ Source::lfo2, Dest::phaserFeedback, 0.3f, true, true });
                    meta.addModRoute ({ Source::lfo2, Dest::eqMidGain, 0.5f, true, true });
                    meta.addModRoute ({ Source::ampEnv, Dest::imagerWidth, -0.5f, false, true });
                    meta.addModRoute ({ Source::lfo2, Dest::macro1, 0.3f, true, true });
                }

                return run (processor, 36000, { on (0, 52), on (9001, 59, 0.6f), { 24000, juce::MidiMessage::noteOff (1, 52) } }, blocks);
            };

            const auto reference = render ({ 128 }, true);
            expect (reference.getMagnitude (0, 36000) > 0.01f);
            expect (! identical (reference, render ({ 128 }, false)), "the routes are audible");

            for (const auto& blocks : std::vector<std::vector<int>> { { 32 }, { 1024 }, { 480 }, { 17, 500, 64, 3 } })
            {
                const float routed = maxDifference (reference, render (blocks, true));
                const float plain = maxDifference (render ({ 128 }, false), render (blocks, false));
                logMessage ("block " + juce::String (blocks.front()) + ": max diff with routes " + juce::String (routed, 9) + ", without " + juce::String (plain, 9));
                expect (routed <= std::max (2.0e-5f, 4.0f * plain), "max diff " + juce::String (routed, 9) + " (without routes " + juce::String (plain, 9) + ")");
            }
        }

        beginTest ("Macro as a destination, and the macro passing it on to FX, voices and other routes: independent of the host block size");
        {
            // 上のテストは、マクロ行きのルートを FX 行きのルートと一緒に確かめている。ここでは、マクロの経路だけを取り出す
            // (LFO 2 → Macro 1 だけ。Macro 1 の割当、または Macro 1 をソースにしたルートで、FX・ボイスへ波及する)
            const polybrisk::test::TempFolder root;
            enum class Via { fxMapping, voiceMapping, macroAsSource };

            const auto render = [&] (Via via, const std::vector<int>& blocks, bool routed)
            {
                PolyBriskAudioProcessor processor (root.folder);
                processor.getPresetManager().load (0);
                setParam (processor, ids::lfo2Scope, 1.0f);     // Global
                setParam (processor, ids::lfo2Rate, 6.0f);
                setParam (processor, ids::reverbEnabled, 1.0f);
                auto& meta = processor.getMetaState();
                meta.clearMacro (0);

                if (via == Via::fxMapping)
                    meta.setMapping (0, { ids::reverbMix, -0.3f, 0.6f, polybrisk::macro::Curve::linear });
                else if (via == Via::voiceMapping)
                    meta.setMapping (0, { ids::filterCutoff, -0.3f, 0.3f, polybrisk::macro::Curve::linear });

                if (routed)
                {
                    meta.addModRoute ({ Source::lfo2, Dest::macro1, 0.5f, true, true });

                    if (via == Via::macroAsSource)     // Macro 1 の実効値 (基準値 + LFO 2) で、FX を動かす
                        meta.addModRoute ({ Source::macro1, Dest::reverbMix, 0.6f, true, true });
                }

                return run (processor, 36000, { on (0, 52), on (9001, 59, 0.6f), { 24000, juce::MidiMessage::noteOff (1, 52) } }, blocks);
            };

            for (const auto via : { Via::fxMapping, Via::voiceMapping, Via::macroAsSource })
            {
                const juce::String name (via == Via::fxMapping ? "macro mapping to FX" : (via == Via::voiceMapping ? "macro mapping to a voice" : "macro as a source of an FX route"));
                const auto reference = render (via, { 128 }, true);
                expect (reference.getMagnitude (0, 36000) > 0.01f);
                expect (! identical (reference, render (via, { 128 }, false)), name + ": the route through the macro is audible");

                for (const auto& blocks : std::vector<std::vector<int>> { { 32 }, { 1024 }, { 480 }, { 17, 500, 64, 3 } })
                {
                    const float routed = maxDifference (reference, render (via, blocks, true));
                    const float plain = maxDifference (render (via, { 128 }, false), render (via, blocks, false));
                    logMessage (name + ", block " + juce::String (blocks.front()) + ": max diff with routes " + juce::String (routed, 9) + ", without " + juce::String (plain, 9));
                    expect (routed <= std::max (2.0e-5f, 4.0f * plain), name + ": max diff " + juce::String (routed, 9) + " (without routes " + juce::String (plain, 9) + ")");
                }
            }
        }

        beginTest ("Routes can be edited while audio runs: the hand-over is picked up at the next block, values stay finite");
        {
            const polybrisk::test::TempFolder root;
            PolyBriskAudioProcessor processor (root.folder);
            processor.getPresetManager().load (5);
            auto& meta = processor.getMetaState();
            juce::Random random (20261211);
            run (processor, 4800, { on (0, 60), on (10, 67) });

            for (int step = 0; step < 60; ++step)
            {
                const mod::Route route { static_cast<Source> (random.nextInt (mod::numSources)), static_cast<Dest> (random.nextInt (mod::numDests)),
                                         random.nextFloat() * 2.0f - 1.0f, random.nextBool(), random.nextInt (4) != 0 };
                const auto routes = meta.getModRoutes();

                if (routes.size() < 6 || random.nextBool())
                    meta.addModRoute (route);
                else if (random.nextBool())
                    meta.setModRoute (random.nextInt (static_cast<int> (routes.size())), route);
                else
                    meta.removeModRoute (random.nextInt (static_cast<int> (routes.size())));

                const auto out = run (processor, 2000, { cc (0, 1, random.nextInt (128)) }, { 1 + random.nextInt (700) });
                expect (polybrisk::test::allFinite (out) && out.getMagnitude (0, 2000) <= 1.0f);
            }

            // 全部外すと、足し分は 0 に戻り、実効値は基準値に戻る
            meta.clearModRoutes();
            run (processor, 24000);

            for (int d = 1; d < mod::numDests; ++d)
                expectEquals (processor.getModSum (static_cast<Dest> (d)), 0.0f, mod::dests[static_cast<size_t> (d)].id);

            for (int d = mod::firstParamDest; d < mod::firstMacroDest; ++d)
            {
                const char* id = mod::dests[static_cast<size_t> (d)].parameterId;
                expectEquals (effective (processor, id), getParam (processor, id), id);
            }
        }
    }
};

const ModRoutingTests modRoutingTests;
} // namespace
