#include "TestHelpers.h"
#include "synth/ModMatrix.h"
#include "synth/SynthEngine.h"

#include <cmath>
#include <cstring>
#include <random>
#include <set>
#include <string>
#include <vector>

/** Mod Matrix のエンジン側 (D-096、SPEC §7.8): ルートの評価、Voice / Global、LFO 2、Mod Envelope、固定の変調との共存。
    プロセッサーを通す検査 (パラメーター、FX、マクロ、保存) は tests/state/ModRoutingTests.cpp。 */
namespace
{
using namespace polybrisk;
using mod::Dest;
using mod::Source;

constexpr double sr = 48000.0;

EngineParams sinePatch()
{
    EngineParams p;
    p.oscA.waveform = Waveform::sine;
    p.amp = { 0.001f, 0.05f, 1.0f, 0.02f };
    return p;
}

void addRoute (EngineParams& p, Source source, Dest dest, float amount, bool bipolar, bool enabled = true)
{
    auto& table = p.mod.routes;
    table.routes[static_cast<std::size_t> (table.count++)] = { source, dest, amount, bipolar, enabled };
}

juce::AudioBuffer<float> render (SynthEngine& engine, int numSamples, int blockSize = 128)
{
    juce::AudioBuffer<float> out (2, numSamples);
    for (int pos = 0; pos < numSamples; pos += blockSize)
        engine.render (out.getWritePointer (0, pos), out.getWritePointer (1, pos), std::min (blockSize, numSamples - pos));
    return out;
}

double frequencyAt (const juce::AudioBuffer<float>& buffer, double startSeconds, double lengthSeconds, int channel = 0)
{
    return polybrisk::test::estimateFrequency (buffer.getReadPointer (channel, static_cast<int> (startSeconds * sr)),
                                               static_cast<int> (lengthSeconds * sr), sr);
}

double rmsAt (const juce::AudioBuffer<float>& buffer, double startSeconds, double lengthSeconds, int channel = 0)
{
    return polybrisk::test::rms (buffer.getReadPointer (channel, static_cast<int> (startSeconds * sr)), static_cast<int> (lengthSeconds * sr));
}

double semitones (double f, double reference) { return 12.0 * std::log2 (f / reference); }

bool identical (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
{
    if (a.getNumSamples() != b.getNumSamples())
        return false;

    for (int ch = 0; ch < 2; ++ch)
        if (std::memcmp (a.getReadPointer (ch), b.getReadPointer (ch), sizeof (float) * static_cast<size_t> (a.getNumSamples())) != 0)
            return false;

    return true;
}

float maxDifference (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
{
    float diff = a.getNumSamples() == b.getNumSamples() ? 0.0f : 1.0e9f;

    for (int ch = 0; ch < 2 && diff < 1.0e9f; ++ch)
        for (int i = 0; i < a.getNumSamples(); ++i)
            diff = std::max (diff, std::abs (a.getSample (ch, i) - b.getSample (ch, i)));

    return diff;
}

/** Global の行き先の足し分を記録する受け口 (パラメーターは変えない)。 */
struct RecordingSink final : GlobalModSink
{
    void applyGlobalModulation (const mod::GlobalOffsets& offsets, EngineParams&) noexcept override
    {
        last = offsets;
        ++calls;
    }

    mod::GlobalOffsets last;
    int calls = 0;
};

class ModMatrixTests final : public juce::UnitTest
{
public:
    ModMatrixTests() : juce::UnitTest ("Mod Matrix (engine: routes, voice / global, LFO 2, mod envelopes)", "dsp") {}

    void runTest() override
    {
        const double a4 = SynthEngine::midiNoteToHz (69);

        beginTest ("Tables: every source and destination has a unique id, and the ranges of the enum match the tables");
        {
            std::set<std::string> ids;

            for (int i = 0; i < mod::numSources; ++i)
            {
                const auto& s = mod::sources[static_cast<size_t> (i)];
                expectEquals (static_cast<int> (s.source), i);
                expect (i == 0 || ids.insert (std::string ("s:") + s.id).second, s.id);
                expect (i == 0 || mod::sourceFromId (s.id) == s.source);
            }

            int voice = 0, param = 0, macro = 0;

            for (int i = 0; i < mod::numDests; ++i)
            {
                const auto& d = mod::dests[static_cast<size_t> (i)];
                expectEquals (static_cast<int> (d.dest), i);
                expect (i == 0 || ids.insert (std::string ("d:") + d.id).second, d.id);
                expect (i == 0 || mod::destFromId (d.id) == d.dest);
                voice += mod::isVoiceDest (d.dest) ? 1 : 0;
                param += mod::isParamDest (d.dest) ? 1 : 0;
                macro += mod::isMacroDest (d.dest) ? 1 : 0;
            }

            expectEquals (voice, mod::numVoiceDests);
            expectEquals (param, mod::numParamDests);
            expectEquals (macro, mod::numMacroDests);
            expect (mod::sourceFromId ("nope") == Source::none && mod::destFromId ("output.gain") == Dest::none
                    && mod::destFromId ("preset.level") == Dest::none, "OUT and Preset Level are not destinations");

            // マクロ → マクロは評価しない (循環の元)。ほかの組み合わせは、すべて作れる
            for (int s = 1; s < mod::numSources; ++s)
                for (int d = 1; d < mod::numDests; ++d)
                    expect (mod::canRoute (static_cast<Source> (s), static_cast<Dest> (d))
                            == ! (mod::isMacroSource (static_cast<Source> (s)) && mod::isMacroDest (static_cast<Dest> (d))));

            expectEquals (mod::shape (0.25f, false, false), 0.25f);
            expectEquals (mod::shape (0.25f, false, true), -0.5f);
            expectEquals (mod::shape (-0.5f, true, true), -0.5f);
            expectEquals (mod::shape (-0.5f, true, false), 0.25f);
        }

        beginTest ("No route, a disabled route, an amount of 0 and a macro-to-macro route leave the output bit-identical");
        {
            auto base = sinePatch();
            base.oscA.waveform = Waveform::pulse;
            base.oscA.unisonVoices = 5;
            base.oscB.enabled = true;
            base.filter.cutoffHz = 1800.0f;
            base.filter.envAmount = 0.4f;
            base.sub.level = 0.3f;
            base.lfo.toCutoff = 0.2f;

            const auto run = [&] (const EngineParams& p)
            {
                SynthEngine engine;
                engine.prepare (sr);
                engine.setParams (p);
                engine.noteOn (57, 0.8f);
                engine.noteOn (64, 0.5f);
                auto out = render (engine, 9000, 96);
                engine.noteOff (57);
                auto tail = render (engine, 3000, 96);
                juce::AudioBuffer<float> all (2, 12000);
                for (int ch = 0; ch < 2; ++ch)
                {
                    all.copyFrom (ch, 0, out, ch, 0, 9000);
                    all.copyFrom (ch, 9000, tail, ch, 0, 3000);
                }
                return all;
            };

            const auto reference = run (base);
            expect (reference.getMagnitude (0, 12000) > 0.01f);

            // LFO 2 と Mod Envelope の設定だけを変えても (ルートなし)、音は変わらない
            auto settings = base;
            settings.mod.lfo2 = { LfoWave::square, true, 9.0f, 0.5, false, true };
            settings.mod.env[0] = { 0.5f, 0.1f, 0.2f, 0.4f };
            settings.mod.macroValues = { 0.0f, 1.0f, 0.3f, 0.9f };
            expect (identical (reference, run (settings)), "LFO 2 / Mod Env settings without a route");

            auto disabled = base;
            addRoute (disabled, Source::lfo2, Dest::pitch, 1.0f, true, false);
            addRoute (disabled, Source::velocity, Dest::cutoff, 0.0f, false, true);
            addRoute (disabled, Source::macro1, Dest::macro2, 1.0f, false, true);
            addRoute (disabled, Source::none, Dest::amp, 1.0f, false, true);
            addRoute (disabled, Source::modEnv1, Dest::none, 1.0f, false, true);
            expect (identical (reference, run (disabled)), "routes that are off, at 0, circular or incomplete");

            auto active = base;
            addRoute (active, Source::lfo2, Dest::pitch, 0.2f, true);
            expect (! identical (reference, run (active)), "an effective route does change the output");
        }

        beginTest ("LFO 2 to pitch: 100 % x a square wave moves the pitch by +-24 semitones scaled by the amount; polarity");
        {
            auto p = sinePatch();
            p.mod.lfo2 = { LfoWave::square, false, 2.0f, 4.0, true, true };     // Voice、Retrigger: ノートオンから +1、0.25 s 後に -1
            addRoute (p, Source::lfo2, Dest::pitch, 0.25f, true);               // ±6 半音

            SynthEngine engine;
            engine.prepare (sr);
            engine.setParams (p);
            engine.noteOn (69, 1.0f);
            const auto out = render (engine, static_cast<int> (sr));
            expectWithinAbsoluteError (semitones (frequencyAt (out, 0.05, 0.15), a4), 6.0, 0.05);
            expectWithinAbsoluteError (semitones (frequencyAt (out, 0.30, 0.15), a4), -6.0, 0.05);

            // 単極 (0..1) にすると、+1 の半周期は +6、-1 の半周期は 0
            p.mod.routes.routes[0].bipolar = false;
            SynthEngine uni;
            uni.prepare (sr);
            uni.setParams (p);
            uni.noteOn (69, 1.0f);
            const auto outUni = render (uni, static_cast<int> (sr));
            expectWithinAbsoluteError (semitones (frequencyAt (outUni, 0.05, 0.15), a4), 6.0, 0.05);
            expectWithinAbsoluteError (semitones (frequencyAt (outUni, 0.30, 0.15), a4), 0.0, 0.05);
        }

        beginTest ("OSC A / OSC B pitch are separate destinations; the common pitch moves both and the sub");
        {
            auto p = sinePatch();
            p.oscB.enabled = true;
            p.oscB.waveform = Waveform::sine;
            p.oscB.level = 1.0f;
            p.oscA.spread = 0.0f;
            p.oscB.spread = 0.0f;
            addRoute (p, Source::velocity, Dest::oscBPitch, 0.5f, false);       // Velocity 1 で OSC B だけ +12 半音

            SynthEngine engine;
            engine.prepare (sr);
            engine.setParams (p);
            engine.noteOn (57, 1.0f);
            const auto out = render (engine, 1 << 15);
            const auto spectrum = polybrisk::test::magnitudeSpectrum (out.getReadPointer (0, 8192), 14);
            const double f = SynthEngine::midiNoteToHz (57);
            const float atBase = polybrisk::test::magnitudeNear (spectrum, sr, f);
            const float atOctave = polybrisk::test::magnitudeNear (spectrum, sr, 2.0 * f);
            expect (atBase > 0.01f && atOctave > 0.5f * atBase && atOctave < 2.0f * atBase, "OSC A stays, OSC B is an octave up");
        }

        beginTest ("Mod Envelope to pitch: follows attack, decay and sustain; released with the key");
        {
            auto p = sinePatch();
            p.amp.release = 0.5f;
            p.mod.env[0] = { 0.1f, 0.1f, 0.5f, 0.05f };
            addRoute (p, Source::modEnv1, Dest::oscAPitch, 0.5f, false);        // レベル 1 で +12 半音

            SynthEngine engine;
            engine.prepare (sr);
            engine.setParams (p);
            engine.noteOn (69, 1.0f);
            const auto held = render (engine, static_cast<int> (0.6 * sr));
            expect (semitones (frequencyAt (held, 0.0, 0.02), a4) < 2.5, "starts near the base pitch");
            expect (semitones (frequencyAt (held, 0.09, 0.015), a4) > 10.0, "reaches the peak at the end of the attack");
            expectWithinAbsoluteError (semitones (frequencyAt (held, 0.45, 0.1), a4), 6.0, 0.1);    // Sustain 50 %

            engine.noteOff (69);
            const auto released = render (engine, static_cast<int> (0.3 * sr));
            expectWithinAbsoluteError (semitones (frequencyAt (released, 0.15, 0.1), a4), 0.0, 0.1);
        }

        beginTest ("Voice destinations are computed per voice: key track to pan sends low notes left and high notes right");
        {
            auto p = sinePatch();
            p.oscA.spread = 0.0f;
            addRoute (p, Source::keyTrack, Dest::pan, 1.0f, true);

            SynthEngine engine;
            engine.prepare (sr);
            engine.setParams (p);
            engine.noteOn (36, 1.0f);       // (36 - 60) / 60 = -0.4 → 左
            engine.noteOn (96, 1.0f);       // +0.6 → 右
            const auto out = render (engine, 1 << 15);
            const auto left = polybrisk::test::magnitudeSpectrum (out.getReadPointer (0, 8192), 14);
            const auto right = polybrisk::test::magnitudeSpectrum (out.getReadPointer (1, 8192), 14);
            const double low = SynthEngine::midiNoteToHz (36), high = SynthEngine::midiNoteToHz (96);

            const float lowL = polybrisk::test::magnitudeNear (left, sr, low), lowR = polybrisk::test::magnitudeNear (right, sr, low);
            const float highL = polybrisk::test::magnitudeNear (left, sr, high), highR = polybrisk::test::magnitudeNear (right, sr, high);
            expectWithinAbsoluteError (lowR / lowL, 0.6f, 0.03f);      // 左はそのまま、右が 1 - 0.4
            expectWithinAbsoluteError (highL / highR, 0.4f, 0.03f);    // 右はそのまま、左が 1 - 0.6
        }

        beginTest ("Levels: a route can raise a level that is 0 at the knob (Sub), and is clamped to the knob's range");
        {
            auto p = sinePatch();
            p.oscA.level = 1.0f;
            addRoute (p, Source::velocity, Dest::subLevel, 0.5f, false);        // Sub Level 0 + 50 %
            addRoute (p, Source::velocity, Dest::oscALevel, 1.0f, false);       // 100 % + 100 % → 100 % のまま

            const auto run = [&] (const EngineParams& patch)
            {
                SynthEngine engine;
                engine.prepare (sr);
                engine.setParams (patch);
                engine.noteOn (69, 1.0f);
                return render (engine, 1 << 15);
            };

            // ノブで Sub Level 50 % にした音と同じ (OSC A は 100 % で頭打ち)
            auto reference = sinePatch();
            reference.sub.level = 0.5f;
            const auto out = run (p), expected = run (reference), plain = run (sinePatch());
            const auto subOf = [&] (const juce::AudioBuffer<float>& buffer)
            {
                return polybrisk::test::magnitudeNear (polybrisk::test::magnitudeSpectrum (buffer.getReadPointer (0, 8192), 14), sr, 0.5 * a4);
            };
            const auto mainOf = [&] (const juce::AudioBuffer<float>& buffer)
            {
                return polybrisk::test::magnitudeNear (polybrisk::test::magnitudeSpectrum (buffer.getReadPointer (0, 8192), 14), sr, a4);
            };

            expect (subOf (expected) > 100.0f * subOf (plain), "the reference has a sub, the plain patch has none");
            expectWithinAbsoluteError (subOf (out) / subOf (expected), 1.0f, 0.01f);
            expectWithinAbsoluteError (mainOf (out) / mainOf (expected), 1.0f, 0.01f);
            expectWithinAbsoluteError (rmsAt (out, 0.3, 0.3), rmsAt (expected, 0.3, 0.3), 1.0e-4);
        }

        beginTest ("Cutoff, resonance and amp: the matrix moves the same values as the knobs");
        {
            auto p = sinePatch();
            p.oscA.waveform = Waveform::saw;
            p.filter.cutoffHz = 400.0f;

            const auto run = [&] (const EngineParams& patch)
            {
                SynthEngine engine;
                engine.prepare (sr);
                engine.setParams (patch);
                engine.noteOn (45, 1.0f);
                return render (engine, static_cast<int> (0.5 * sr));
            };

            // Velocity 1 × 30 % = +3 オクターブ → 3200 Hz のノブと同じ音
            auto routed = p;
            addRoute (routed, Source::velocity, Dest::cutoff, 0.3f, false);
            auto knob = p;
            knob.filter.cutoffHz = 3200.0f;
            expectWithinAbsoluteError (rmsAt (run (routed), 0.2, 0.25), rmsAt (run (knob), 0.2, 0.25), 2.0e-4);
            const auto highOf = [&] (const juce::AudioBuffer<float>& buffer)
            {
                return polybrisk::test::magnitudeNear (polybrisk::test::magnitudeSpectrum (buffer.getReadPointer (0, 4096), 14), sr, 2200.0);
            };
            expect (highOf (run (routed)) > 5.0f * highOf (run (p)), "the filter opens");

            // Resonance 0 + 70 % は、ノブの 70 % と同じ
            auto resonant = p;
            addRoute (resonant, Source::velocity, Dest::resonance, 0.7f, false);
            auto resonantKnob = p;
            resonantKnob.filter.resonance = 0.7f;
            expectWithinAbsoluteError (rmsAt (run (resonant), 0.2, 0.25), rmsAt (run (resonantKnob), 0.2, 0.25), 2.0e-4);

            // Amp: -50 % で半分、+100 % で 2 倍 (0..2 に収める)
            auto half = p, twice = p;
            addRoute (half, Source::velocity, Dest::amp, -0.5f, false);
            addRoute (twice, Source::velocity, Dest::amp, 1.0f, false);
            addRoute (twice, Source::velocity, Dest::amp, 1.0f, false);
            const double plain = rmsAt (run (p), 0.2, 0.25);
            expectWithinAbsoluteError (rmsAt (run (half), 0.2, 0.25) / plain, 0.5, 0.01);
            expectWithinAbsoluteError (rmsAt (run (twice), 0.2, 0.25) / plain, 2.0, 0.02);
        }

        beginTest ("Fixed modulation and the matrix add up on the same destination; neither is applied twice");
        {
            // 固定の LFO → Pitch 300 cent (Key Sync の Square) と、Matrix の Velocity → Pitch +2 半音
            auto p = sinePatch();
            p.lfo.wave = LfoWave::square;
            p.lfo.rateHz = 2.0f;
            p.lfo.retrigger = true;
            p.lfo.toPitchCents = 300.0f;
            addRoute (p, Source::velocity, Dest::pitch, 2.0f / 24.0f, false);
            addRoute (p, Source::lfo1, Dest::pitch, 1.0f / 24.0f, true);        // 同じ LFO を Matrix からも +1 半音

            SynthEngine engine;
            engine.prepare (sr);
            engine.setParams (p);
            engine.noteOn (69, 1.0f);
            const auto out = render (engine, static_cast<int> (sr));
            expectWithinAbsoluteError (semitones (frequencyAt (out, 0.05, 0.15), a4), 3.0 + 2.0 + 1.0, 0.05);
            expectWithinAbsoluteError (semitones (frequencyAt (out, 0.30, 0.15), a4), -3.0 + 2.0 - 1.0, 0.05);

            // 固定の深さが 0 でも、LFO 1 は Matrix のソースとして動く
            auto matrixOnly = sinePatch();
            matrixOnly.lfo.wave = LfoWave::square;
            matrixOnly.lfo.rateHz = 2.0f;
            matrixOnly.lfo.retrigger = true;
            addRoute (matrixOnly, Source::lfo1, Dest::pitch, 0.25f, true);
            SynthEngine second;
            second.prepare (sr);
            second.setParams (matrixOnly);
            second.noteOn (69, 1.0f);
            const auto outSecond = render (second, static_cast<int> (sr));
            expectWithinAbsoluteError (semitones (frequencyAt (outSecond, 0.05, 0.15), a4), 6.0, 0.05);
            expectWithinAbsoluteError (semitones (frequencyAt (outSecond, 0.30, 0.15), a4), -6.0, 0.05);
        }

        beginTest ("Adding, removing and re-pointing a route while a note sounds does not click");
        {
            auto p = sinePatch();
            p.oscA.spread = 0.0f;
            SynthEngine engine;
            engine.prepare (sr);
            engine.setParams (p);
            engine.noteOn (45, 1.0f);       // 110 Hz: 1 サンプルの変化は小さい
            const auto steady = render (engine, 9600);
            const float reference = polybrisk::test::maxAbsDelta (steady.getReadPointer (0, 4800), 4800);

            auto withAmp = p;
            addRoute (withAmp, Source::velocity, Dest::amp, -1.0f, false);      // 無音まで絞る
            engine.setParams (withAmp);
            const auto fading = render (engine, 9600);
            expect (polybrisk::test::maxAbsDelta (fading.getReadPointer (0), 9600) < 1.5f * reference, "adding a route");
            expect (rmsAt (fading, 0.15, 0.04) < 1.0e-4, "the route is in effect after the fade");

            auto repointed = p;
            addRoute (repointed, Source::velocity, Dest::pan, 1.0f, false);     // 同じ枠の行き先を Pan へ
            engine.setParams (repointed);
            const auto moving = render (engine, 9600);
            expect (polybrisk::test::maxAbsDelta (moving.getReadPointer (0), 9600) < 1.5f * reference, "re-pointing a route (left)");
            expect (polybrisk::test::maxAbsDelta (moving.getReadPointer (1), 9600) < 1.5f * reference, "re-pointing a route (right)");
            expect (rmsAt (moving, 0.15, 0.04, 0) < 1.0e-4 && rmsAt (moving, 0.15, 0.04, 1) > 0.01, "panned fully right");

            engine.setParams (p);
            const auto back = render (engine, 9600);
            expect (polybrisk::test::maxAbsDelta (back.getReadPointer (0), 9600) < 1.5f * reference, "removing a route");
            expectWithinAbsoluteError (rmsAt (back, 0.15, 0.04, 0), rmsAt (steady, 0.15, 0.04, 0), 1.0e-4);
        }

        beginTest ("After a route is removed, the output returns to exactly what an engine without routes produces");
        {
            // 位相をそろえるために、同じ手順を 2 つのエンジンで行い、片方だけ途中でルートを足して外す
            auto p = sinePatch();
            p.oscA.waveform = Waveform::saw;
            p.filter.cutoffHz = 900.0f;
            auto routed = p;
            addRoute (routed, Source::velocity, Dest::cutoff, 0.2f, false);
            addRoute (routed, Source::modWheel, Dest::driveMix, 0.5f, false);

            SynthEngine plain, edited;
            plain.prepare (sr);
            edited.prepare (sr);
            plain.setParams (p);
            edited.setParams (p);
            plain.noteOn (50, 0.9f);
            edited.noteOn (50, 0.9f);
            render (plain, 4800);
            render (edited, 4800);
            edited.setParams (routed);
            render (plain, 4800);
            render (edited, 4800);
            edited.setParams (p);
            render (plain, 24000);      // Amount が 0 に戻るまで (5 ms の追従) と、フィルターの状態がそろうまで
            render (edited, 24000);
            plain.noteOff (50);
            edited.noteOff (50);
            render (plain, 24000);
            render (edited, 24000);

            // 次のノートは、ルートのない経路だけを通る
            plain.noteOn (62, 0.7f);
            edited.noteOn (62, 0.7f);
            expect (identical (render (plain, 9600), render (edited, 9600)));
        }

        beginTest ("Global destinations: offsets on a fixed grid, the newest sounding voice for voice sources, held when silent");
        {
            auto p = sinePatch();
            p.amp.release = 0.01f;
            addRoute (p, Source::modWheel, Dest::macro1, 0.5f, false);
            addRoute (p, Source::velocity, Dest::reverbMix, 1.0f, false);
            addRoute (p, Source::macro2, Dest::macro3, 1.0f, false);        // 循環: 評価しない
            addRoute (p, Source::macro2, Dest::delayMix, -0.5f, false);
            p.mod.macroValues = { 0.5f, 0.8f, 0.5f, 0.5f };

            RecordingSink sink;
            SynthEngine engine;
            engine.prepare (sr);
            engine.setGlobalModSink (&sink);
            engine.setParams (p);
            engine.setModWheel (0.6f);
            render (engine, 9600);

            const auto macroOffset = [&] (int index) { return sink.last.macro[static_cast<size_t> (index)]; };
            const auto paramOffset = [&] (Dest d) { return sink.last.param[static_cast<size_t> (mod::paramDestIndex (d))]; };
            expectWithinAbsoluteError (macroOffset (0), 0.3f, 1.0e-3f);
            expectEquals (macroOffset (2), 0.0f, "macro to macro is skipped");
            expectWithinAbsoluteError (paramOffset (Dest::delayMix), -0.4f, 1.0e-4f);
            expectEquals (paramOffset (Dest::reverbMix), 0.0f, "no voice has sounded yet");
            expect (engine.getGlobalOffsets() == sink.last);

            // 2 つのノート: 新しい方 (Velocity 0.25) の値になる。離しても、最後の値を保つ
            engine.noteOn (60, 1.0f);
            render (engine, 4800);
            expectWithinAbsoluteError (paramOffset (Dest::reverbMix), 1.0f, 1.0e-3f);
            engine.noteOn (64, 0.25f);
            render (engine, 4800);
            expectWithinAbsoluteError (paramOffset (Dest::reverbMix), 0.25f, 1.0e-3f);
            engine.noteOff (60);
            engine.noteOff (64);
            render (engine, 24000);
            expect (engine.isSilent());
            expectWithinAbsoluteError (paramOffset (Dest::reverbMix), 0.25f, 1.0e-3f);

            // 画面の表示用の値は、オーディオスレッドが書いたもの
            expectWithinAbsoluteError (engine.getModSumForUi (Dest::macro1), 0.3f, 1.0e-3f);
            expectWithinAbsoluteError (engine.getModSourceForUi (Source::modWheel), 0.6f, 1.0e-3f);
            expectWithinAbsoluteError (engine.getModSourceForUi (Source::macro2), 0.8f, 1.0e-6f);

            // ルートを外すと、足し分は 0 に戻り、受け口は呼ばれなくなる
            auto none = sinePatch();
            engine.setParams (none);
            render (engine, 9600);
            expect (sink.last.isZero() && engine.getGlobalOffsets().isZero());
            const int calls = sink.calls;
            render (engine, 9600);
            expectEquals (sink.calls, calls);
            expectEquals (engine.getModSumForUi (Dest::macro1), 0.0f);
        }

        beginTest ("A macro as a source reads its effective value (base + matrix)");
        {
            auto p = sinePatch();
            p.mod.macroValues = { 0.25f, 0.5f, 0.5f, 0.5f };
            addRoute (p, Source::modWheel, Dest::macro1, 0.5f, false);      // 実効値 = 0.25 + 0.5 × ホイール
            addRoute (p, Source::macro1, Dest::pitch, 0.5f, false);         // 実効値 1 で +12 半音

            RecordingSink sink;
            SynthEngine engine;
            engine.prepare (sr);
            engine.setGlobalModSink (&sink);
            engine.setParams (p);
            engine.noteOn (69, 1.0f);
            const auto base = render (engine, static_cast<int> (0.3 * sr));
            expectWithinAbsoluteError (semitones (frequencyAt (base, 0.1, 0.15), a4), 3.0, 0.05);

            engine.setModWheel (1.0f);
            const auto raised = render (engine, static_cast<int> (0.3 * sr));
            expectWithinAbsoluteError (semitones (frequencyAt (raised, 0.1, 0.15), a4), 9.0, 0.05);
        }

        beginTest ("LFO 2 scope and trigger: Voice + Retrigger starts with each note, Global + Retrigger with the first key only");
        {
            const auto pitchAt = [&] (SynthEngine& engine, double seconds)
            {
                const auto out = render (engine, static_cast<int> (seconds * sr));
                return semitones (frequencyAt (out, seconds - 0.06, 0.05), 1.0);
            };

            // Saw は +1 から -1 へ下がる: ノートごとに始まるなら、後から弾いたノートは高い位置から始まる
            auto p = sinePatch();
            p.mod.lfo2 = { LfoWave::saw, false, 1.0f, 4.0, true, true };
            addRoute (p, Source::lfo2, Dest::pitch, 0.5f, true);

            SynthEngine perVoice;
            perVoice.prepare (sr);
            perVoice.setParams (p);
            perVoice.noteOn (69, 1.0f);
            render (perVoice, static_cast<int> (0.5 * sr));
            perVoice.noteOff (69);
            render (perVoice, static_cast<int> (0.2 * sr));
            perVoice.noteOn (69, 1.0f);
            // 2 つめのノートは位相 0 から: 0.1 s 後は 1 - 2 × 0.1 = 0.8 → +9.6 半音
            expectWithinAbsoluteError (pitchAt (perVoice, 0.1) - semitones (a4, 1.0), 12.0 * (1.0 - 2.0 * 0.075), 0.4);

            // Global + Retrigger: 鍵を押さえたまま次を弾いても始め直さない。全部離してから弾くと始め直す
            p.mod.lfo2.voiceScope = false;
            SynthEngine global;
            global.prepare (sr);
            global.setParams (p);
            global.noteOn (60, 1.0f);
            render (global, static_cast<int> (0.4 * sr));
            global.noteOn (69, 1.0f);       // 重ねて弾く: 位相は 0.4 のまま進む
            global.noteOff (60);
            render (global, static_cast<int> (0.03 * sr));
            const auto legato = render (global, static_cast<int> (0.1 * sr));
            const double expectedLegato = 12.0 * (1.0 - 2.0 * 0.48);
            expectWithinAbsoluteError (semitones (frequencyAt (legato, 0.02, 0.06), a4), expectedLegato, 0.5);

            global.noteOff (69);
            render (global, static_cast<int> (0.2 * sr));
            global.noteOn (69, 1.0f);       // 全部離した後の最初の鍵: 位相 0 から
            const auto restarted = render (global, static_cast<int> (0.1 * sr));
            expectWithinAbsoluteError (semitones (frequencyAt (restarted, 0.02, 0.06), a4), 12.0 * (1.0 - 2.0 * 0.05), 0.5);

            // Global + Free: 鍵に関係なく進み続ける
            p.mod.lfo2.retrigger = false;
            SynthEngine free;
            free.prepare (sr);
            free.setParams (p);
            render (free, static_cast<int> (0.5 * sr));
            free.noteOn (69, 1.0f);
            const auto running = render (free, static_cast<int> (0.1 * sr));
            expectWithinAbsoluteError (semitones (frequencyAt (running, 0.02, 0.06), a4), 12.0 * (1.0 - 2.0 * 0.55), 0.5);
        }

        beginTest ("LFO 2 tempo sync: locked to the host position when free, independent of block size");
        {
            auto p = sinePatch();
            p.mod.lfo2 = { LfoWave::square, true, 2.0f, 1.0, false, false };    // 1 拍で 1 周期、Global・Free
            addRoute (p, Source::lfo2, Dest::pitch, 0.25f, true);

            const auto run = [&] (int blockSize)
            {
                SynthEngine engine;
                engine.prepare (sr);
                engine.setParams (p);
                juce::AudioBuffer<float> out (2, static_cast<int> (sr));
                const double startPpq = 16.0;      // 4 小節目から再生

                for (int pos = 0; pos < out.getNumSamples(); pos += blockSize)
                {
                    const int n = std::min (blockSize, out.getNumSamples() - pos);
                    engine.setTransport ({ 120.0, true, true, startPpq + pos * 120.0 / (60.0 * sr) });

                    if (pos == 0)
                        engine.noteOn (69, 1.0f);

                    engine.render (out.getWritePointer (0, pos), out.getWritePointer (1, pos), n);
                }

                return out;
            };

            // 120 BPM: 1 拍 = 0.5 s。前半 0.25 s は +6、後半は -6
            const auto out = run (128);
            expectWithinAbsoluteError (semitones (frequencyAt (out, 0.05, 0.15), a4), 6.0, 0.05);
            expectWithinAbsoluteError (semitones (frequencyAt (out, 0.30, 0.15), a4), -6.0, 0.05);
            // ルートのないエンジンと同じ精度で、ブロックの大きさによらない (既存の LFO のテストと同じ許容差)
            const float d32 = maxDifference (out, run (32)), d500 = maxDifference (out, run (500));
            expect (d32 < 1.0e-4f && d500 < 1.0e-4f, "max diff " + juce::String (d32, 8) + " / " + juce::String (d500, 8));
        }

        beginTest ("Voice destinations: the output does not depend on the block size while the modulation is moving");
        {
            auto p = sinePatch();
            p.oscA.waveform = Waveform::pulse;
            p.oscA.unisonVoices = 3;
            p.oscB.enabled = true;
            p.filter.cutoffHz = 700.0f;
            p.filter.resonance = 0.3f;
            p.mod.lfo2 = { LfoWave::triangle, false, 7.0f, 1.0, true, false };
            p.mod.env[0] = { 0.05f, 0.2f, 0.3f, 0.3f };
            addRoute (p, Source::lfo2, Dest::cutoff, 0.2f, true);
            addRoute (p, Source::lfo2, Dest::oscAPulseWidth, 0.3f, true);
            addRoute (p, Source::modEnv1, Dest::oscBPitch, 0.2f, false);
            addRoute (p, Source::lfo1, Dest::pan, 0.8f, true);
            addRoute (p, Source::ampEnv, Dest::resonance, 0.4f, false);
            addRoute (p, Source::filterEnv, Dest::oscBLevel, -0.5f, false);
            addRoute (p, Source::keyTrack, Dest::amp, 0.5f, true);
            addRoute (p, Source::velocity, Dest::noiseLevel, 0.2f, false);

            // 比較の相手: ルートがなく、固定の LFO → Cutoff が動いているパッチ。カットオフが動いているあいだ、フィルターの係数の
            // 補間 (既存の仕組み) は、区間の切り方で丸めが 1e-7 程度ずれる。Matrix の経路も、それと同じ大きさに収まること
            auto unrouted = p;
            unrouted.mod.routes = {};
            unrouted.lfo.rateHz = 7.0f;
            unrouted.lfo.toCutoff = 0.5f;

            const auto runWith = [&] (const EngineParams& patch, const std::vector<int>& blocks)
            {
                SynthEngine engine;
                engine.prepare (sr);
                engine.setParams (patch);
                juce::AudioBuffer<float> out (2, 30000);
                int pos = 0;
                size_t index = 0;
                bool first = false, second = false, off = false;

                // ノートの位置は、ブロックの大きさによらず同じ (プロセッサーは MIDI の位置でブロックを切る)
                const auto renderTo = [&] (int end)
                {
                    while (pos < end)
                    {
                        const int n = std::min (blocks[index++ % blocks.size()], end - pos);
                        engine.render (out.getWritePointer (0, pos), out.getWritePointer (1, pos), n);
                        pos += n;
                    }
                };

                renderTo (1000);
                engine.noteOn (52, 0.9f);
                first = true;
                renderTo (7001);
                engine.noteOn (71, 0.4f);
                second = true;
                renderTo (20011);
                engine.noteOff (52);
                off = true;
                renderTo (30000);
                juce::ignoreUnused (first, second, off);
                return out;
            };

            const auto run = [&] (const std::vector<int>& blocks) { return runWith (p, blocks); };
            const auto reference = run ({ 128 });
            expect (reference.getMagnitude (0, 30000) > 0.01f);

            for (const auto& blocks : std::vector<std::vector<int>> { { 32 }, { 1024 }, { 7, 301, 64, 1, 190 } })
            {
                const float routed = maxDifference (reference, run (blocks));
                const float plain = maxDifference (runWith (unrouted, { 128 }), runWith (unrouted, blocks));
                logMessage ("block " + juce::String (blocks.front()) + ": max diff with routes " + juce::String (routed, 9) + ", without " + juce::String (plain, 9));
                expect (routed < 2.0e-6f, "max diff " + juce::String (routed, 9));
                expect (plain < 2.0e-6f, "max diff of the fixed path " + juce::String (plain, 9));
            }
        }

        beginTest ("Mono retriggers the mod envelopes, Legato does not; arpeggiated notes do not restart a global LFO 2");
        {
            auto p = sinePatch();
            p.mod.env[0] = { 0.2f, 0.2f, 0.0f, 0.1f };      // 0.2 s で頂点、そのあと 0 へ
            addRoute (p, Source::modEnv1, Dest::pitch, 0.5f, false);

            const auto secondNotePitch = [&] (VoiceMode mode)
            {
                auto patch = p;
                patch.voiceMode = mode;
                SynthEngine engine;
                engine.prepare (sr);
                engine.setParams (patch);
                engine.noteOn (69, 1.0f);
                render (engine, static_cast<int> (1.0 * sr));      // エンベロープは 0 まで下がりきる
                engine.noteOn (69, 1.0f);                           // 同じ高さをもう一度 (押さえたまま)
                const auto out = render (engine, static_cast<int> (0.25 * sr));
                return semitones (frequencyAt (out, 0.17, 0.05), a4);
            };

            expect (secondNotePitch (VoiceMode::mono) > 8.0, "Mono restarts the envelope");
            expect (std::abs (secondNotePitch (VoiceMode::legato)) < 0.5, "Legato leaves it where it was");

            // Arp: 生成ノートは、Global + Retrigger の LFO 2 を始め直さない (最初の鍵だけ)
            auto arp = sinePatch();
            arp.arp.enabled = true;
            arp.arp.rateBeats = 0.25;
            arp.mod.lfo2 = { LfoWave::saw, false, 0.5f, 4.0, false, true };   // 2 s で +1 → -1
            addRoute (arp, Source::lfo2, Dest::pitch, 0.5f, true);
            SynthEngine engine;
            engine.prepare (sr);
            engine.setParams (arp);
            engine.noteOn (69, 1.0f);
            const auto out = render (engine, static_cast<int> (1.6 * sr));

            // 120 BPM・1/16 = 0.125 s ごとに生成ノートが始まる。始め直していれば、どのノートも +12 付近のまま
            expect (semitones (frequencyAt (out, 0.03, 0.05), a4) > 10.0);
            expectWithinAbsoluteError (semitones (frequencyAt (out, 1.51, 0.05), a4), 12.0 * (1.0 - 1.535), 0.6);
        }

        beginTest ("Random routes of every source and destination never produce NaN / Inf, and stay bounded");
        {
            std::mt19937 rng (20261211u);
            std::uniform_real_distribution<float> unit (0.0f, 1.0f);
            RecordingSink sink;

            for (int trial = 0; trial < 24; ++trial)
            {
                EngineParams p;
                p.oscA.waveform = static_cast<Waveform> (trial % 6);
                p.oscB.enabled = true;
                p.oscB.waveform = Waveform::pulse;
                p.sub.level = unit (rng);
                p.noise.level = unit (rng) * 0.5f;
                p.filter.cutoffHz = 100.0f + 8000.0f * unit (rng);
                p.filter.resonance = unit (rng);
                p.filter.character = static_cast<FilterCharacter> (trial % 3);
                p.voiceMode = static_cast<VoiceMode> (trial % 3);
                p.mod.lfo2 = { static_cast<LfoWave> (trial % 5), trial % 2 == 0, 0.05f + 19.9f * unit (rng), 0.25, trial % 3 == 0, trial % 4 < 2 };
                p.mod.env[0] = { unit (rng) * 0.2f, unit (rng) * 0.3f, unit (rng), unit (rng) * 0.3f };
                p.mod.env[1] = { unit (rng) * 0.01f, unit (rng) * 0.05f, 0.0f, 0.01f };
                p.mod.macroValues = { unit (rng), unit (rng), unit (rng), unit (rng) };

                for (int r = 0; r < mod::maxRoutes; ++r)
                    addRoute (p, static_cast<Source> (rng() % mod::numSources), static_cast<Dest> (rng() % mod::numDests),
                              2.0f * unit (rng) - 1.0f, rng() % 2 == 0, rng() % 5 != 0);

                SynthEngine engine;
                engine.prepare (trial % 2 == 0 ? 44100.0 : 96000.0);
                engine.setGlobalModSink (&sink);
                engine.setParams (p);
                engine.setModWheel (unit (rng));
                engine.setAftertouch (unit (rng));

                for (int n = 0; n < 6; ++n)
                    engine.noteOn (36 + static_cast<int> (rng() % 60), unit (rng));

                const auto out = render (engine, 12000, 1 + static_cast<int> (rng() % 400));
                expect (polybrisk::test::allFinite (out), "finite, trial " + juce::String (trial));
                expect (out.getMagnitude (0, 12000) <= 1.0f && out.getMagnitude (1, 0, 12000) <= 1.0f, "bounded by the output limiter");

                for (const float v : sink.last.macro)
                    expect (std::isfinite (v) && std::abs (v) <= 1.0f);

                for (const float v : sink.last.param)
                    expect (std::isfinite (v) && std::abs (v) <= 1.0f);
            }
        }
    }
};

const ModMatrixTests modMatrixTests;
} // namespace
