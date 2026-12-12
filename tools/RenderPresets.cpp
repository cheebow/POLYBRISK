// Factory プリセットの試聴・検証ツール。
//   polybrisk_render <output-dir> [sample-rate]   各プリセットを短いフレーズで WAV に書き出す
//   polybrisk_render --levels                     各プリセットの音量を計測し、JSON で出力する (tools/level_presets.py 用)
//   polybrisk_render --screenshots <output-dir>   エディターの画面を PNG に書き出す
//   polybrisk_render --help                       使い方を表示する (何も書かない)
//
// 既にあるファイルは置き換えない (LEGACY-012): 出力先に同じ名前のファイルが 1 つでもあれば、何も書かずに終わる。
// 意図して上書きするときだけ、--overwrite を付ける。引数が足りない・知らないオプションでも、何も書かない。
#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "TestHelpers.h"
#include "state/NumberText.h"
#include "state/SafeFile.h"

#include <cmath>
#include <cstdio>
#include <iostream>
#include <vector>

namespace
{
using polybrisk::test::TimedMidi;
constexpr double demoBpm = 128.0;

struct Phrase
{
    std::vector<TimedMidi> events;
    double lengthSeconds = 0.0;
};

void addChord (Phrase& phrase, double sampleRate, double start, double length, const std::vector<int>& notes, float velocity)
{
    for (const int note : notes)
    {
        phrase.events.push_back ({ static_cast<int> (start * sampleRate), juce::MidiMessage::noteOn (1, note, velocity) });
        phrase.events.push_back ({ static_cast<int> ((start + length) * sampleRate), juce::MidiMessage::noteOff (1, note) });
    }

    phrase.lengthSeconds = std::max (phrase.lengthSeconds, start + length);
}

/** カテゴリごとの試聴フレーズ (SPEC §15「音質の試聴シナリオ」)。128 BPM。 */
Phrase phraseFor (const polybrisk::PresetInfo& info, bool usesRhythm, double sampleRate)
{
    Phrase phrase;
    const double beat = 60.0 / demoBpm;
    const std::vector<std::vector<int>> progression { { 45, 57, 60, 64, 69 }, { 41, 53, 57, 60, 65 }, { 48, 55, 60, 64, 67 }, { 43, 55, 59, 62, 67 } };

    if (info.category == "Bass")
    {
        // 単音のベースライン (和音のルートの 1 オクターブ下)。Arp の音色は 1 音を押さえたままにする。
        // 3 つめと 4 つめの音は重ねて弾き、Legato のグライドが出るようにする
        for (int bar = 0; bar < 4; ++bar)
        {
            const int root = progression[static_cast<size_t> (bar)].front() - 12;
            const double t = bar * 4.0 * beat;

            if (usesRhythm)
            {
                addChord (phrase, sampleRate, t, beat * 3.95, { root }, 0.8f);
                continue;
            }

            addChord (phrase, sampleRate, t,               beat * 0.9,  { root },      1.0f);
            addChord (phrase, sampleRate, t + beat * 1.5,  beat * 0.4,  { root },      0.8f);
            addChord (phrase, sampleRate, t + beat * 2.0,  beat * 0.6,  { root + 12 }, 0.9f);
            addChord (phrase, sampleRate, t + beat * 2.5,  beat * 0.95, { root + 7 },  0.8f);
            addChord (phrase, sampleRate, t + beat * 3.5,  beat * 0.4,  { root },      0.8f);
        }
    }
    else if (usesRhythm || info.category == "SuperSAW" || info.category == "Octave / Layered" || info.category == "Bright Poly"
             || info.category == "Pad / Strings")
    {
        // 4〜5 声の和音を 1 小節ずつ (Am - F - C - G)。Gate / Arp の音色は押さえたままにする
        double t = 0.0;
        for (const auto& chord : progression)
        {
            addChord (phrase, sampleRate, t, beat * (usesRhythm ? 3.95 : 3.75), chord, 0.8f);
            t += beat * 4.0;
        }
    }
    else if (info.category == "Synth Brass")
    {
        // 短音 → レガート気味のコード。後半はベロシティを変える
        const std::vector<int> a { 53, 57, 60, 65 }, b { 55, 58, 62, 67 }, c { 51, 55, 58, 63 };
        double t = 0.0;
        for (int i = 0; i < 4; ++i, t += beat * 0.5)
            addChord (phrase, sampleRate, t, beat * 0.25, i % 2 == 0 ? a : b, 0.9f);
        addChord (phrase, sampleRate, t, beat * 2.0, a, 1.0f);  t += beat * 1.95;
        addChord (phrase, sampleRate, t, beat * 2.0, b, 0.6f);  t += beat * 1.95;
        addChord (phrase, sampleRate, t, beat * 2.0, c, 0.35f); t += beat * 1.95;
        addChord (phrase, sampleRate, t, beat * 3.0, a, 1.0f);
    }
    else if (info.category == "Lead / Hook")
    {
        // 単旋律のフック
        const int melody[] = { 69, 72, 76, 74, 72, 69, 67, 69, 72, 76, 79, 76, 74, 72, 74, 76 };
        for (int i = 0; i < 16; ++i)
            addChord (phrase, sampleRate, i * beat * 0.5, beat * (i % 4 == 3 ? 0.9 : 0.45), { melody[i] }, i % 4 == 0 ? 1.0f : 0.8f);
    }
    else
    {
        // Stab / Pluck: 8 分 / 16 分の反復
        const double pattern[] = { 0.0, 0.75, 1.5, 2.0, 2.5, 2.75, 3.25, 3.5 };
        for (int bar = 0; bar < 4; ++bar)
            for (const double step : pattern)
                addChord (phrase, sampleRate, (bar * 4.0 + step) * beat, beat * 0.2,
                          { progression[static_cast<size_t> (bar)].begin() + 1, progression[static_cast<size_t> (bar)].end() },
                          step == 0.0 ? 1.0f : 0.8f);
    }

    std::stable_sort (phrase.events.begin(), phrase.events.end(),
                      [] (const TimedMidi& x, const TimedMidi& y) { return x.samplePosition < y.samplePosition; });
    phrase.lengthSeconds += 2.5; // Release と残響の余韻
    return phrase;
}

bool overwriteExisting = false;     // --overwrite

/** 出力ファイルを書く。一時ファイルに全部書いてから名前を与えるので、失敗しても書きかけのファイルは残らない。
    --overwrite がなければ、同じ名前のファイルがあるときは書かない (並行して動いている別の実行が先に作った場合も)。 */
bool writeOutput (const juce::File& file, const void* data, size_t size)
{
    polybrisk::files::SafeFileWriter writer (file);
    writer.write (data, size);

    if (writer.finish().failed())
        return false;

    return (overwriteExisting ? writer.publishOver() : writer.publishAsNew()).wasOk();
}

/** 書く予定のファイルのうち、既にあるものを報告する。1 つでもあれば false (--overwrite のときは常に true)。 */
bool nothingInTheWay (const juce::File& outputDir, const juce::StringArray& names)
{
    if (overwriteExisting)
        return true;

    bool clear = true;

    for (const auto& name : names)
        if (outputDir.getChildFile (name).exists())
        {
            std::cerr << "already exists: " << outputDir.getChildFile (name).getFullPathName() << std::endl;
            clear = false;
        }

    if (! clear)
        std::cerr << "nothing was written. Choose a new output folder, or pass --overwrite to replace the files." << std::endl;

    return clear;
}

void put (std::vector<unsigned char>& bytes, std::uint32_t value, int count)
{
    for (int i = 0; i < count; ++i)
        bytes.push_back (static_cast<unsigned char> ((value >> (8 * i)) & 0xff));
}

/** 24 bit PCM の WAV を書く。 */
bool writeWav (const juce::File& file, const juce::AudioBuffer<float>& buffer, double sampleRate)
{
    const auto channels = static_cast<std::uint32_t> (buffer.getNumChannels());
    const auto frames = static_cast<std::uint32_t> (buffer.getNumSamples());
    const std::uint32_t dataBytes = frames * channels * 3;

    std::vector<unsigned char> bytes;
    bytes.reserve (44 + dataBytes);
    bytes.insert (bytes.end(), { 'R', 'I', 'F', 'F' });
    put (bytes, 36 + dataBytes, 4);
    bytes.insert (bytes.end(), { 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ' });
    put (bytes, 16, 4);
    put (bytes, 1, 2);
    put (bytes, channels, 2);
    put (bytes, static_cast<std::uint32_t> (sampleRate), 4);
    put (bytes, static_cast<std::uint32_t> (sampleRate) * channels * 3, 4);
    put (bytes, channels * 3, 2);
    put (bytes, 24, 2);
    bytes.insert (bytes.end(), { 'd', 'a', 't', 'a' });
    put (bytes, dataBytes, 4);

    for (int i = 0; i < buffer.getNumSamples(); ++i)
        for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
        {
            const double clamped = juce::jlimit (-1.0, 1.0, static_cast<double> (buffer.getSample (ch, i)));
            const auto value = static_cast<std::int32_t> (std::lround (clamped * 8388607.0));
            put (bytes, static_cast<std::uint32_t> (value), 3);
        }

    return writeOutput (file, bytes.data(), bytes.size());
}

struct Rendered
{
    polybrisk::PresetInfo info;
    juce::AudioBuffer<float> audio;
    double peakDb = -200.0;
    double loudnessDb = -200.0;   // 400 ms の窓での最大 RMS (左右の平均)。音量をそろえる目安
};

double toDb (double x) { return 20.0 * std::log10 (std::max (x, 1.0e-10)); }

Rendered renderPreset (int index, double sampleRate, const juce::File& scratch)
{
    PolyBriskAudioProcessor processor (scratch);
    auto& manager = processor.getPresetManager();
    manager.load (index);

    Rendered result;
    result.info = manager.getEntry (index).info;

    const auto raw = [&] (const char* id) { return processor.getValueTreeState().getRawParameterValue (id)->load(); };
    const bool usesRhythm = raw ("gate.enabled") >= 0.5f || raw ("arp.enabled") >= 0.5f;

    const auto phrase = phraseFor (result.info, usesRhythm, sampleRate);
    const int totalSamples = static_cast<int> (phrase.lengthSeconds * sampleRate);
    result.audio = polybrisk::test::renderProcessor (processor, sampleRate, { 128 }, totalSamples, phrase.events, demoBpm);
    result.peakDb = toDb (polybrisk::test::peakLevel (result.audio));

    const int window = static_cast<int> (0.4 * sampleRate);
    double best = 0.0;
    for (int start = 0; start + window <= totalSamples; start += window / 4)
    {
        const double l = polybrisk::test::rms (result.audio.getReadPointer (0, start), window);
        const double r = polybrisk::test::rms (result.audio.getReadPointer (1, start), window);
        best = std::max (best, std::sqrt (0.5 * (l * l + r * r)));
    }
    result.loudnessDb = toDb (best);
    return result;
}

juce::StringArray screenshotNames()
{
    juce::StringArray names { "polybrisk_simple.png", "polybrisk_standalone.png" };

    for (int tab = 0; tab < PolyBriskAudioProcessorEditor::numAdvancedTabs; ++tab)
        names.add ("polybrisk_advanced_" + juce::String (tab + 1) + ".png");

    names.addArray ({ "polybrisk_osc_pulse.png", "polybrisk_rhythm_stereo.png", "polybrisk_browser.png",
                      "polybrisk_modulation_sources.png", "polybrisk_modulation_matrix.png", "polybrisk_modulation_fixed.png",
                      "polybrisk_modulation_matrix16.png", "polybrisk_modulation_matrix16_70.png", "polybrisk_modulation_matrix16_200.png",
                      "polybrisk_modulation_rings.png", "polybrisk_modulation_focus.png", "polybrisk_modulation_popup.png",
                      "polybrisk_modulation_drag.png", "polybrisk_modulation_chips.png", "polybrisk_modulation_source_list.png",
                      "polybrisk_modulation_source_list_70.png", "polybrisk_modulation_jump.png", "polybrisk_header.png",
                      "polybrisk_about.png", "polybrisk_modulation_simple.png" });
    return names;
}

int writeScreenshots (const juce::File& outputDir, const juce::File& scratch)
{
    // 描画を始める前に、書く予定の名前をすべて調べる
    if (! nothingInTheWay (outputDir, screenshotNames()))
        return 1;

    PolyBriskAudioProcessor processor (scratch);
    processor.getPresetManager().load (0);

    // scale: 画像の倍率 (既定は Retina と同じ 2 倍)。ウインドウの大きさを変えた画面は 1 倍 (そのままの画素) で撮る
    const auto save = [&] (juce::Component& component, const juce::String& name, float scale = 2.0f, int topOnly = 0)
    {
        const auto image = component.createComponentSnapshot (topOnly > 0 ? component.getLocalBounds().removeFromTop (topOnly) : component.getLocalBounds(), true, scale);
        juce::MemoryOutputStream stream;
        juce::PNGImageFormat png;

        jassert (screenshotNames().contains (name));

        if (! png.writeImageToStream (image, stream) || ! writeOutput (outputDir.getChildFile (name), stream.getData(), stream.getDataSize()))
        {
            std::cerr << "failed to write " << name << std::endl;
            return false;
        }

        std::cout << outputDir.getChildFile (name).getFullPathName() << std::endl;
        return true;
    };

    bool ok = true;

    processor.getMetaState().setAdvancedView (false);
    {
        PolyBriskAudioProcessorEditor editor (processor);
        ok = ok && save (editor, "polybrisk_simple.png");
    }

    {
        // Standalone の見た目 (画面内鍵盤とホイール)。ラッパーの種類は生成時に決まるので、別のインスタンスを作る
        juce::AudioProcessor::setTypeOfNextNewPlugin (juce::AudioProcessor::wrapperType_Standalone);
        PolyBriskAudioProcessor standalone (scratch);
        juce::AudioProcessor::setTypeOfNextNewPlugin (juce::AudioProcessor::wrapperType_Undefined);
        standalone.getPresetManager().load (0);
        PolyBriskAudioProcessorEditor editor (standalone);
        ok = ok && save (editor, "polybrisk_standalone.png");
    }

    processor.getMetaState().setAdvancedView (true);
    for (int tab = 0; tab < PolyBriskAudioProcessorEditor::numAdvancedTabs; ++tab)
    {
        PolyBriskAudioProcessorEditor editor (processor);
        editor.showAdvancedTab (tab);
        ok = ok && save (editor, "polybrisk_advanced_" + juce::String (tab + 1) + ".png");
    }

    {
        // OSC タブ: 波形が Pulse のとき (Pulse Width のノブが出て、行がいちばん長くなる)
        const auto pulse = [&processor] (const char* parameterId)
        {
            if (auto* parameter = processor.getValueTreeState().getParameter (parameterId))
                parameter->setValueNotifyingHost (parameter->convertTo0to1 (static_cast<float> (polybrisk::Waveform::pulse)));
        };

        pulse (polybrisk::params::id::oscA.wave);
        pulse (polybrisk::params::id::oscB.wave);

        // Phase は文字数の多い Retrigger にしておく
        for (const char* parameterId : { polybrisk::params::id::oscA.phaseMode, polybrisk::params::id::oscB.phaseMode })
            if (auto* parameter = processor.getValueTreeState().getParameter (parameterId))
                parameter->setValueNotifyingHost (1.0f);

        {
            PolyBriskAudioProcessorEditor editor (processor);
            editor.showAdvancedTab (0);
            ok = ok && save (editor, "polybrisk_osc_pulse.png");
        }

        processor.getPresetManager().load (0);
    }

    {
        // Rhythm タブ: ステレオの Gate パターン (上段が左、下段が右)
        const auto set = [&processor] (const char* parameterId, float normalised)
        {
            if (auto* parameter = processor.getValueTreeState().getParameter (parameterId))
                parameter->setValueNotifyingHost (normalised);
        };

        for (size_t i = 0; i < polybrisk::factoryGatePatterns.size(); ++i)
            if (juce::String (polybrisk::factoryGatePatterns[i].name) == "Split Gallop")
                processor.getMetaState().setFactoryGatePattern (static_cast<int> (i));

        set (polybrisk::params::id::gateEnabled, 1.0f);
        set (polybrisk::params::id::gateStereo, 1.0f);

        {
            PolyBriskAudioProcessorEditor editor (processor);
            editor.showAdvancedTab (polybrisk::ui::AdvancedView::rhythmTab);
            ok = ok && save (editor, "polybrisk_rhythm_stereo.png");
        }

        set (polybrisk::params::id::gateEnabled, 0.0f);
        set (polybrisk::params::id::gateStereo, 0.0f);
        processor.getPresetManager().load (0);
    }

    {
        PolyBriskAudioProcessorEditor editor (processor);
        editor.showBrowser (true);
        ok = ok && save (editor, "polybrisk_browser.png");
    }

    {
        // Mod Matrix (D-096): ルートのある音色。音を鳴らして、リングの今の値とソースの値が出ている状態で撮る
        namespace mod = polybrisk::mod;
        auto& meta = processor.getMetaState();
        const auto set = [&processor] (const char* parameterId, float realValue)
        {
            if (auto* parameter = processor.getValueTreeState().getParameter (parameterId))
                parameter->setValueNotifyingHost (parameter->convertTo0to1 (realValue));
        };

        set (polybrisk::params::id::lfo2Rate, 0.7f);
        set (polybrisk::params::id::lfo2Wave, 1.0f);
        set (polybrisk::params::id::modEnvs[0].attack, 400.0f);
        set (polybrisk::params::id::modEnvs[0].sustain, 60.0f);
        meta.addModRoute ({ mod::Source::lfo2, mod::Dest::cutoff, 0.22f, true, true });
        meta.addModRoute ({ mod::Source::modEnv1, mod::Dest::oscBPitch, 0.25f, false, true });
        meta.addModRoute ({ mod::Source::velocity, mod::Dest::resonance, 0.3f, false, true });
        meta.addModRoute ({ mod::Source::modWheel, mod::Dest::reverbMix, 0.5f, false, true });
        meta.addModRoute ({ mod::Source::lfo2, mod::Dest::macro1, 0.3f, true, true });
        meta.addModRoute ({ mod::Source::macro2, mod::Dest::macro3, 0.5f, false, true });      // 効かない (循環)
        meta.addModRoute ({ mod::Source::aftertouch, mod::Dest::phaserDepth, 0.4f, false, true });
        meta.addModRoute ({ mod::Source::keyTrack, mod::Dest::pan, 0.6f, true, false });        // Off

        processor.prepareToPlay (48000.0, 512);
        juce::AudioBuffer<float> buffer (2, 512);
        juce::MidiBuffer midi;
        midi.addEvent (juce::MidiMessage::noteOn (1, 57, 0.8f), 0);
        midi.addEvent (juce::MidiMessage::controllerEvent (1, 1, 90), 0);

        for (int block = 0; block < 60; ++block)
        {
            processor.processBlock (buffer, midi);
            midi.clear();
        }

        using Sub = polybrisk::ui::ModulationTab::Sub;
        const auto showSub = [] (PolyBriskAudioProcessorEditor& editor, Sub sub)
        {
            editor.showAdvancedTab (polybrisk::ui::AdvancedView::modulationTab);
            editor.getAdvancedView().modulationView().show (sub);
            editor.getAdvancedView().refresh();
        };

        {
            PolyBriskAudioProcessorEditor editor (processor);
            showSub (editor, Sub::matrix);
            ok = ok && save (editor, "polybrisk_modulation_matrix.png");
            showSub (editor, Sub::sources);
            ok = ok && save (editor, "polybrisk_modulation_sources.png");
            showSub (editor, Sub::fixed);
            ok = ok && save (editor, "polybrisk_modulation_fixed.png");
        }

        // 16 ルート (上限): 今の 8 本に 8 本を足す。100 %、70 %、200 % の大きさで撮る
        {
            meta.addModRoute ({ mod::Source::lfo1, mod::Dest::oscAPulseWidth, 0.35f, true, true });   // OSC A が Pulse でない: 理由が出る
            meta.addModRoute ({ mod::Source::modEnv2, mod::Dest::driveAmount, 0.5f, false, true });
            meta.addModRoute ({ mod::Source::ampEnv, mod::Dest::chorusMix, -0.3f, false, true });
            meta.addModRoute ({ mod::Source::filterEnv, mod::Dest::oscADetune, 0.2f, false, true });
            meta.addModRoute ({ mod::Source::macro4, mod::Dest::delayMix, 0.6f, false, true });
            meta.addModRoute ({ mod::Source::lfo2, mod::Dest::imagerWidth, 0.25f, true, true });
            meta.addModRoute ({ mod::Source::velocity, mod::Dest::amp, 0.15f, false, true });
            meta.addModRoute ({ mod::Source::modWheel, mod::Dest::pitch, 0.04f, false, true });
            meta.dispatchPendingMessages();

            PolyBriskAudioProcessorEditor editor (processor);
            showSub (editor, Sub::matrix);
            ok = ok && save (editor, "polybrisk_modulation_matrix16.png");

            const int width = editor.getWidth(), height = editor.getHeight();
            editor.setSize (width * 7 / 10, height * 7 / 10);
            ok = ok && save (editor, "polybrisk_modulation_matrix16_70.png", 1.0f);
            editor.setSize (width * 2, height * 2);
            ok = ok && save (editor, "polybrisk_modulation_matrix16_200.png", 1.0f);
        }

        {
            PolyBriskAudioProcessorEditor editor (processor);
            editor.showAdvancedTab (1);     // Filter & Mod: Cutoff と Resonance にリング
            ok = ok && save (editor, "polybrisk_modulation_rings.png");

            // ソースを選んだ (LFO 2): そのソースのルートのあるノブが強く、ほかのリングが薄く (PS-002 R32)
            editor.modFocus().set (mod::info (mod::Source::lfo2).id);
            ok = ok && save (editor, "polybrisk_modulation_focus.png");
            editor.modFocus().clear();

            // 16 ルートのうち、後から足した 8 本を外す (上限でない状態を撮る)
            for (int i = static_cast<int> (meta.getModRoutes().size()) - 1; i >= 8; --i)
                meta.removeModRoute (i);

            meta.dispatchPendingMessages();
            editor.refreshModKnobs();

            // ドラッグ中 (Velocity): 置けるノブの枠、置けないノブ、チップの列の文 (PS-002 R18)
            editor.setModDragSource (mod::Source::velocity);
            editor.getAdvancedView().modSourceBar().setDragStatus (editor.modDragStatus (editor, { 2, 2 }));
            ok = ok && save (editor, "polybrisk_modulation_drag.png");
            editor.setModDragSource (mod::Source::none);
            editor.getAdvancedView().modSourceBar().setDragStatus ({});

            // 件数の印から開く、ノブごとのルートの編集 (PS-002 R33)。Cutoff へのルートを 3 つにする (1 つは Off)
            meta.addModRoute ({ mod::Source::velocity, mod::Dest::cutoff, 0.2f, false, true });
            meta.addModRoute ({ mod::Source::modWheel, mod::Dest::cutoff, -0.15f, false, false });
            meta.dispatchPendingMessages();
            editor.refreshModKnobs();
            std::vector<polybrisk::ui::ParamKnob*> knobs;
            const std::function<void (juce::Component&)> collect = [&] (juce::Component& c)
            {
                if (auto* knob = dynamic_cast<polybrisk::ui::ParamKnob*> (&c))
                    knobs.push_back (knob);

                for (auto* child : c.getChildren())
                    if (child->isVisible())
                        collect (*child);
            };
            collect (editor);

            for (auto* knob : knobs)
                if (knob->modDest() == mod::Dest::cutoff && knob->routeBadgeShown())
                {
                    editor.showModRoutes (*knob);
                    break;
                }

            editor.getAdvancedView().modSourceBar().refresh();     // チップの数を、今のルートに合わせる (画面ではタイマーが行う)
            ok = ok && save (editor, "polybrisk_modulation_popup.png");
            editor.modRoutePopup().close();

            // ソースの側の一覧 (PS-002 R34): チップの件数の印から。LFO 2 に、ノブのない行き先 (Pitch) と FX のタブの行き先を足す
            meta.addModRoute ({ mod::Source::lfo2, mod::Dest::pitch, 0.05f, true, true });
            meta.addModRoute ({ mod::Source::lfo2, mod::Dest::reverbMix, 0.25f, true, false });      // Off
            meta.dispatchPendingMessages();
            editor.showAdvancedTab (0);
            editor.refreshModKnobs();
            auto& bar = editor.getAdvancedView().modSourceBar();
            bar.refresh();
            ok = ok && save (editor, "polybrisk_modulation_chips.png");
            bar.clickBadge (mod::Source::lfo2);
            ok = ok && save (editor, "polybrisk_modulation_source_list.png");
            {
                const int width = editor.getWidth(), height = editor.getHeight();
                editor.setSize (width * 7 / 10, height * 7 / 10);
                ok = ok && save (editor, "polybrisk_modulation_source_list_70.png", 1.0f);
                editor.setSize (width, height);
            }

            // 一覧の Go: 行き先のタブ (FX) を開き、ノブを短い間だけ強調する (PS-002 R35)
            {
                const auto routes = meta.getModRoutes();

                for (int i = 0; i < static_cast<int> (routes.size()); ++i)
                    if (routes[static_cast<size_t> (i)].source == mod::Source::lfo2 && routes[static_cast<size_t> (i)].dest == mod::Dest::reverbMix)
                        editor.goToModRoute (i);
            }
            ok = ok && save (editor, "polybrisk_modulation_jump.png");
            editor.modJumpHighlight().stop();

            // ヘッダー (上端だけ)
            ok = ok && save (editor, "polybrisk_header.png", 2.0f, 60);    // ヘッダーの高さ (54) と少し下

            // About (ロゴと製品名をクリック)。通信はしない (ボタンを押したときだけ)
            editor.showAbout ([] (const juce::String&, int, int, cheebow::audio::ui::FetchCancel&) { return cheebow::audio::ui::FetchResponse {}; });
            ok = ok && save (editor, "polybrisk_about.png");
        }

        processor.getMetaState().setAdvancedView (false);
        {
            PolyBriskAudioProcessorEditor editor (processor);
            ok = ok && save (editor, "polybrisk_modulation_simple.png");
        }

        processor.releaseResources();
        processor.getPresetManager().load (0);
    }

    return ok ? 0 : 1;
}
int usage (std::ostream& out, int exitCode)
{
    out << "usage: polybrisk_render <output-dir> [sample-rate] [--overwrite]\n"
           "       polybrisk_render --levels\n"
           "       polybrisk_render --screenshots <output-dir> [--overwrite]\n"
           "       polybrisk_render --help\n"
           "Existing files are never replaced unless --overwrite is given." << std::endl;
    return exitCode;
}

juce::String wavNameFor (int index, const juce::String& presetName)
{
    return juce::String (index + 1).paddedLeft ('0', 3) + "_" + juce::File::createLegalFileName (presetName).replaceCharacter (' ', '_') + ".wav";
}
} // namespace

int main (int argc, char** argv)
{
    // ---- 引数を調べる。ここで決まるまでは、フォルダーも含めて何も作らない ----
    juce::StringArray arguments;
    bool levelsOnly = false, screenshots = false;

    for (int i = 1; i < argc; ++i)
    {
        const auto argument = juce::String::fromUTF8 (argv[i]);

        if (argument == "--help" || argument == "-h")
            return usage (std::cout, 0);

        if (argument == "--overwrite")          overwriteExisting = true;
        else if (argument == "--levels")        levelsOnly = true;
        else if (argument == "--screenshots")   screenshots = true;
        else if (argument.startsWith ("-"))     return usage (std::cerr, 2);    // 知らないオプションを、出力先の名前として扱わない
        else                                    arguments.add (argument);
    }

    double sampleRate = 48000.0;

    if (levelsOnly)
    {
        if (screenshots || overwriteExisting || ! arguments.isEmpty())
            return usage (std::cerr, 2);
    }
    else if (screenshots)
    {
        if (arguments.size() != 1)              // 出力先は必ず指定する (省略時にカレントディレクトリへ書くことはしない)
            return usage (std::cerr, 2);
    }
    else
    {
        if (arguments.size() < 1 || arguments.size() > 2)
            return usage (std::cerr, 2);

        if (arguments.size() == 2)
        {
            const auto rate = polybrisk::text::parseDecimal (arguments[1].toStdString());

            if (! rate.has_value() || *rate < 8000.0 || *rate > 768000.0)
            {
                std::cerr << "not a usable sample rate: " << arguments[1] << std::endl;
                return 2;
            }

            sampleRate = *rate;
        }
    }

    juce::ScopedJuceInitialiser_GUI juceInit;

    // ユーザーのプリセットフォルダーに触れないよう、空の一時フォルダーを使う (Factory だけが見える)
    const auto scratch = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("polybrisk_render_" + juce::Uuid().toString());
    const auto outputDir = levelsOnly ? juce::File() : juce::File::getCurrentWorkingDirectory().getChildFile (arguments[0]);
    int exitCode = 0;

    if (screenshots)
    {
        exitCode = outputDir.createDirectory() ? writeScreenshots (outputDir, scratch) : 1;
    }
    else
    {
        if (! levelsOnly && ! outputDir.createDirectory())
        {
            std::cerr << "cannot use output directory" << std::endl;
            return 1;
        }

        int count = 0;
        juce::StringArray wavNames;
        {
            PolyBriskAudioProcessor probe (scratch);
            count = probe.getPresetManager().getNumPresets();

            for (int i = 0; i < count; ++i)
                wavNames.add (wavNameFor (i, probe.getPresetManager().getEntry (i).info.name));
        }

        // レンダリングを始める前に、書く予定の名前をすべて調べる
        if (! levelsOnly && ! nothingInTheWay (outputDir, wavNames))
        {
            scratch.deleteRecursively();
            return 1;
        }

        if (levelsOnly)
            std::printf ("{\n");

        for (int i = 0; i < count; ++i)
        {
            const auto rendered = renderPreset (i, sampleRate, scratch);

            if (levelsOnly)
            {
                std::printf ("  %s: { \"peakDb\": %.2f, \"loudnessDb\": %.2f }%s\n", juce::JSON::toString (juce::var (rendered.info.name)).toRawUTF8(),
                             rendered.peakDb, rendered.loudnessDb, i + 1 < count ? "," : "");
                continue;
            }

            const auto file = outputDir.getChildFile (wavNameFor (i, rendered.info.name));

            if (! writeWav (file, rendered.audio, sampleRate))
            {
                std::cerr << "failed to write " << file.getFullPathName() << std::endl;
                exitCode = 1;
                break;
            }

            std::printf ("%-22s %-18s peak %6.1f dBFS  loudness %6.1f dB  %s\n", rendered.info.name.toRawUTF8(), rendered.info.category.toRawUTF8(),
                         rendered.peakDb, rendered.loudnessDb, file.getFileName().toRawUTF8());
        }

        if (levelsOnly)
            std::printf ("}\n");
    }

    scratch.deleteRecursively();
    return exitCode;
}
