// 修正の前後を比べるための出力ツール (開発用)。結果はすべて標準出力に書き、ファイルは作らない。
//   polybrisk_qa params     ホストに公開しているパラメーターの定義 (順序・ID・範囲・既定値・表示)
//   polybrisk_qa states     Factory の各音色を読んだときのホスト状態 (XML) とプリセット JSON、復元の往復
//   polybrisk_qa audio      Factory の全音色のレンダリング (サンプル単位のハッシュ)。固定ブロックと可変ブロック
//   polybrisk_qa tempo      Gate / Arp を使う音色の、テンポとブロック長ごとのレンダリング (ハッシュと発音位置)
//   polybrisk_qa restore    状態の復元を prepareToPlay の前に行った場合と後に行った場合の、最初の発音の差
//   polybrisk_qa resave <xml>  XML のファイルを状態として復元し、取り出し直した状態を出力する (fixture の期待値を作る)
//   polybrisk_qa restoredetail  その差の中身 (音量の包絡、ピーク、落ち着くまでの時間) と、プリセット切り替えとの一致
//
// ユーザーのプリセットフォルダーには触れない (空の一時フォルダーを使い、最後に消す)。
#include "PluginProcessor.h"
#include "TestHelpers.h"

#include <cstdint>
#include <cstdio>
#include <iostream>
#include <vector>

namespace
{
using polybrisk::test::TimedMidi;

std::uint64_t hashOf (const juce::AudioBuffer<float>& buffer)
{
    std::uint64_t h = 1469598103934665603ull;   // FNV-1a 64

    for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
    {
        const auto* bytes = reinterpret_cast<const unsigned char*> (buffer.getReadPointer (ch));

        for (size_t i = 0; i < static_cast<size_t> (buffer.getNumSamples()) * sizeof (float); ++i)
        {
            h ^= bytes[i];
            h *= 1099511628211ull;
        }
    }

    return h;
}

juce::String hex (std::uint64_t value)
{
    return juce::String::toHexString (static_cast<juce::int64> (value)).paddedLeft ('0', 16);
}

int firstAbove (const juce::AudioBuffer<float>& buffer, float threshold)
{
    for (int i = 0; i < buffer.getNumSamples(); ++i)
        if (std::abs (buffer.getSample (0, i)) > threshold || std::abs (buffer.getSample (1, i)) > threshold)
            return i;

    return -1;
}

std::vector<TimedMidi> chordPhrase (double sampleRate)
{
    std::vector<TimedMidi> events;
    const auto at = [sampleRate] (double seconds) { return static_cast<int> (seconds * sampleRate); };

    for (const int note : { 45, 57, 60, 64 })
    {
        events.push_back ({ at (0.0) + 7, juce::MidiMessage::noteOn (1, note, 0.8f) });
        events.push_back ({ at (0.9), juce::MidiMessage::noteOff (1, note) });
    }

    // 短い音 (Stab)、ベロシティ違い、ベンド、モジュレーション、ペダル、アフタータッチ
    events.push_back ({ at (1.0), juce::MidiMessage::noteOn (1, 62, 1.0f) });
    events.push_back ({ at (1.1), juce::MidiMessage::noteOff (1, 62) });
    events.push_back ({ at (1.25), juce::MidiMessage::noteOn (1, 69, 0.35f) });
    events.push_back ({ at (1.3), juce::MidiMessage::pitchWheel (1, 12000) });
    events.push_back ({ at (1.35), juce::MidiMessage::controllerEvent (1, 1, 100) });
    events.push_back ({ at (1.4), juce::MidiMessage::controllerEvent (1, 64, 127) });
    events.push_back ({ at (1.45), juce::MidiMessage::noteOff (1, 69) });
    events.push_back ({ at (1.5), juce::MidiMessage::channelPressureChange (1, 90) });
    events.push_back ({ at (1.6), juce::MidiMessage::pitchWheel (1, 8192) });
    events.push_back ({ at (1.7), juce::MidiMessage::controllerEvent (1, 64, 0) });
    events.push_back ({ at (1.75), juce::MidiMessage::controllerEvent (1, 1, 0) });

    std::stable_sort (events.begin(), events.end(), [] (const TimedMidi& a, const TimedMidi& b) { return a.samplePosition < b.samplePosition; });
    return events;
}

const std::vector<int> variableBlocks { 1, 37, 512, 3, 64, 2048, 129 };

struct Scratch
{
    Scratch() : folder (juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("polybrisk_qa_" + juce::Uuid().toString())) {}
    ~Scratch() { folder.deleteRecursively(); }
    juce::File folder;
};

int dumpParams (const juce::File& scratch)
{
    PolyBriskAudioProcessor processor (scratch);
    std::printf ("name=%s tail=%.3f latency=%d inputs=%d outputs=%d acceptsMidi=%d producesMidi=%d programs=%d\n",
                 processor.getName().toRawUTF8(), processor.getTailLengthSeconds(), processor.getLatencySamples(),
                 processor.getTotalNumInputChannels(), processor.getTotalNumOutputChannels(),
                 processor.acceptsMidi() ? 1 : 0, processor.producesMidi() ? 1 : 0, processor.getNumPrograms());

    int index = 0;

    for (auto* p : processor.getParameters())
    {
        auto* ranged = dynamic_cast<juce::RangedAudioParameter*> (p);
        const auto range = ranged != nullptr ? ranged->getNormalisableRange() : juce::NormalisableRange<float>();
        juce::String texts;

        for (const float n : { 0.0f, 0.1f, 0.25f, 0.5f, 0.75f, 0.9f, 1.0f })
            texts << "|" << p->getText (n, 64);

        std::printf ("%03d id=%s hint=%d name=\"%s\" label=\"%s\" steps=%d default=%.9g discrete=%d bool=%d automatable=%d meta=%d category=%d "
                     "range=[%.9g,%.9g] interval=%.9g skew=%.9g symmetric=%d texts=%s\n",
                     index++, ranged != nullptr ? ranged->getParameterID().toRawUTF8() : "?", ranged != nullptr ? ranged->getVersionHint() : -1,
                     p->getName (64).toRawUTF8(), p->getLabel().toRawUTF8(), p->getNumSteps(), static_cast<double> (p->getDefaultValue()),
                     p->isDiscrete() ? 1 : 0, p->isBoolean() ? 1 : 0, p->isAutomatable() ? 1 : 0, p->isMetaParameter() ? 1 : 0,
                     static_cast<int> (p->getCategory()), static_cast<double> (range.start), static_cast<double> (range.end),
                     static_cast<double> (range.interval), static_cast<double> (range.skew), range.symmetricSkew ? 1 : 0, texts.toRawUTF8());
    }

    return 0;
}

juce::String stateXml (PolyBriskAudioProcessor& processor)
{
    juce::MemoryBlock block;
    processor.getStateInformation (block);
    const auto xml = juce::AudioProcessor::getXmlFromBinary (block.getData(), static_cast<int> (block.getSize()));
    return xml != nullptr ? xml->toString (juce::XmlElement::TextFormat().singleLine()) : juce::String ("<null>");
}

int dumpStates (const juce::File& scratch)
{
    int count = 0;
    {
        PolyBriskAudioProcessor probe (scratch);
        count = probe.getPresetManager().getNumPresets();
        std::printf ("### default\n%s\n", stateXml (probe).toRawUTF8());
    }

    for (int i = 0; i < count; ++i)
    {
        PolyBriskAudioProcessor processor (scratch);
        processor.getPresetManager().load (i);
        const auto xml = stateXml (processor);
        std::printf ("### %03d %s\n%s\n", i + 1, processor.getMetaState().getPresetInfo().name.toRawUTF8(), xml.toRawUTF8());

        // 復元の往復: 別のインスタンスへ復元して、もう一度取り出すと同じになるか
        juce::MemoryBlock block;
        processor.getStateInformation (block);
        PolyBriskAudioProcessor other (scratch);
        other.setStateInformation (block.getData(), static_cast<int> (block.getSize()));
        const auto restored = stateXml (other);
        std::printf ("roundtrip=%s\n", restored == xml ? "same" : "DIFFERENT");

        if (restored != xml)
        {
            juce::StringArray before, after;
            before.addTokens (xml, "<", "\"");
            after.addTokens (restored, "<", "\"");

            for (int t = 0; t < juce::jmin (before.size(), after.size()); ++t)
                if (before[t] != after[t])
                    std::printf ("  saved:    <%s\n  restored: <%s\n", before[t].toRawUTF8(), after[t].toRawUTF8());
        }
    }

    return 0;
}

int dumpAudio (const juce::File& scratch)
{
    int count = 0;
    {
        PolyBriskAudioProcessor probe (scratch);
        count = probe.getPresetManager().getNumPresets();
    }

    for (int i = 0; i < count; ++i)
    {
        juce::String line;
        juce::String name;

        for (const double sampleRate : { 48000.0, 44100.0, 96000.0 })
        {
            const int total = static_cast<int> (sampleRate * 3.0);

            for (int pattern = 0; pattern < 2; ++pattern)
            {
                if (pattern == 1 && ! juce::exactlyEqual (sampleRate, 48000.0))
                    continue;

                PolyBriskAudioProcessor processor (scratch);
                processor.getPresetManager().load (i);
                name = processor.getMetaState().getPresetInfo().name;
                const auto out = polybrisk::test::renderProcessor (processor, sampleRate, pattern == 0 ? std::vector<int> { 128 } : variableBlocks,
                                                                   total, chordPhrase (sampleRate), 128.0);
                line << " " << static_cast<int> (sampleRate) << (pattern == 0 ? "/128=" : "/var=") << hex (hashOf (out))
                     << " peak=" << juce::String (static_cast<double> (polybrisk::test::peakLevel (out)), 6)
                     << " onset=" << firstAbove (out, 1.0e-4f);
            }
        }

        std::printf ("%03d %-24s%s\n", i + 1, name.toRawUTF8(), line.toRawUTF8());
        std::fflush (stdout);
    }

    return 0;
}

int dumpTempo (const juce::File& scratch)
{
    int count = 0;
    {
        PolyBriskAudioProcessor probe (scratch);
        count = probe.getPresetManager().getNumPresets();
    }

    const double sampleRate = 48000.0;
    const int total = static_cast<int> (sampleRate * 4.0);

    for (int i = 0; i < count; ++i)
    {
        {
            PolyBriskAudioProcessor probe (scratch);
            probe.getPresetManager().load (i);
            const auto raw = [&] (const char* id) { return probe.getValueTreeState().getRawParameterValue (id)->load(); };

            if (raw ("gate.enabled") < 0.5f && raw ("arp.enabled") < 0.5f && raw ("lfo.sync") < 0.5f && raw ("fx.delay.sync") < 0.5f)
                continue;
        }

        juce::String line, name;

        for (const double bpm : { 0.0, 90.0, 128.0, 174.0 })       // 0 = ホストのテンポなし (内部クロック)
        {
            for (int pattern = 0; pattern < 3; ++pattern)
            {
                PolyBriskAudioProcessor processor (scratch);
                processor.getPresetManager().load (i);
                name = processor.getMetaState().getPresetInfo().name;

                std::vector<TimedMidi> events;
                for (const int note : { 45, 57, 60, 64 })
                {
                    events.push_back ({ 11, juce::MidiMessage::noteOn (1, note, 0.8f) });
                    events.push_back ({ static_cast<int> (sampleRate * 3.0), juce::MidiMessage::noteOff (1, note) });
                }

                const std::vector<int> blocks = pattern == 0 ? std::vector<int> { 64 } : (pattern == 1 ? std::vector<int> { 1024 } : variableBlocks);
                const auto out = polybrisk::test::renderProcessor (processor, sampleRate, blocks, total, events, bpm);

                // 発音の位置: 20 ms ごとの RMS が直前の 4 倍を超えた場所 (Gate / Arp のステップの頭) を数える
                int onsets = 0, firstOnset = -1, lastOnset = -1;
                const int window = 960;
                double previous = 0.0;

                for (int start = 0; start + window <= total; start += window)
                {
                    const double level = polybrisk::test::rms (out.getReadPointer (0, start), window);

                    if (level > 1.0e-4 && level > previous * 4.0)
                    {
                        ++onsets;
                        if (firstOnset < 0) firstOnset = start;
                        lastOnset = start;
                    }

                    previous = level;
                }

                line << " " << static_cast<int> (bpm) << (pattern == 0 ? "/64=" : (pattern == 1 ? "/1024=" : "/var=")) << hex (hashOf (out))
                     << " onsets=" << onsets << "@" << firstOnset << ".." << lastOnset;
            }
        }

        std::printf ("%03d %-24s%s\n", i + 1, name.toRawUTF8(), line.toRawUTF8());
        std::fflush (stdout);
    }

    return 0;
}

/** processor を sampleRate / block で準備済みにして、events を total サンプル分レンダリングする (prepareToPlay は呼ばない)。 */
juce::AudioBuffer<float> renderPrepared (PolyBriskAudioProcessor& processor, int block, int total, const std::vector<TimedMidi>& events)
{
    juce::AudioBuffer<float> output (2, total);
    output.clear();
    juce::AudioBuffer<float> buffer (2, block);

    for (int position = 0; position < total; position += block)
    {
        const int n = std::min (block, total - position);
        juce::MidiBuffer midi;

        for (const auto& e : events)
            if (e.samplePosition >= position && e.samplePosition < position + n)
                midi.addEvent (e.message, e.samplePosition - position);

        juce::AudioBuffer<float> view (buffer.getArrayOfWritePointers(), 2, n);
        processor.processBlock (view, midi);

        for (int ch = 0; ch < 2; ++ch)
            output.copyFrom (ch, position, view, ch, 0, n);
    }

    return output;
}

int dumpRestore (const juce::File& scratch)
{
    int count = 0;
    {
        PolyBriskAudioProcessor probe (scratch);
        count = probe.getPresetManager().getNumPresets();
    }

    const double sampleRate = 48000.0;
    const int total = 48000;
    const std::vector<TimedMidi> note { { 0, juce::MidiMessage::noteOn (1, 57, 0.8f) }, { 0, juce::MidiMessage::noteOn (1, 64, 0.8f) } };
    const std::vector<TimedMidi> previousNote { { 0, juce::MidiMessage::noteOn (1, 48, 1.0f) }, { 4800, juce::MidiMessage::noteOff (1, 48) } };

    // 「前の音色」: 性格の違うものをいくつか (先頭・中ほど・末尾)。「復元する音色」: 全部
    const std::vector<int> previousPresets { 0, 4, 9, 20, count / 2, count - 1 };
    double worstIdle = 0.0, worstPlayed = 0.0;
    int idleNonZero = 0, playedNonZero = 0, cases = 0;

    for (int target = 0; target < count; ++target)
    {
        juce::MemoryBlock state;
        juce::String name;
        {
            PolyBriskAudioProcessor source (scratch);
            source.getPresetManager().load (target);
            source.getStateInformation (state);
            name = source.getMetaState().getPresetInfo().name;
        }

        for (const int block : { 64, 1024 })
        {
            double idle = 0.0, played = 0.0;
            int idleWorstPrevious = -1, playedWorstPrevious = -1;
            float peak = 0.0f;

            for (int mode = 0; mode < 2; ++mode)
            {
                // 最初の発音の前に流す分 (どちらの側も同じだけ流す。時間で進む LFO・クロック・乱数の差を入れないため)。
                // mode 0: 無音を 4 ブロック。 mode 1: 1 音鳴らして、鳴りやむまで 20 秒待つ
                const int preRoll = mode == 0 ? block * 4 : static_cast<int> (sampleRate * 20.0);
                const auto preRollEvents = mode == 0 ? std::vector<TimedMidi>() : previousNote;

                // 基準: 準備の前に復元 (最初からこの音色だったインスタンス)
                PolyBriskAudioProcessor before (scratch);
                before.setStateInformation (state.getData(), static_cast<int> (state.getSize()));
                before.setRateAndBufferSizeDetails (sampleRate, block);
                before.prepareToPlay (sampleRate, block);
                renderPrepared (before, block, preRoll, preRollEvents);
                const auto reference = renderPrepared (before, block, total, note);
                peak = polybrisk::test::peakLevel (reference);

                for (const int previous : previousPresets)
                {
                    // 鳴らしてから待つ方は時間がかかるので、前の音色を 2 つに絞る
                    if (mode == 1 && previous != previousPresets.front() && previous != count / 2)
                        continue;

                    // 比べる側: 別の音色で準備 → 同じだけ流す → 復元 → 発音
                    PolyBriskAudioProcessor after (scratch);
                    after.getPresetManager().load (previous);
                    after.setRateAndBufferSizeDetails (sampleRate, block);
                    after.prepareToPlay (sampleRate, block);
                    renderPrepared (after, block, preRoll, preRollEvents);
                    after.setStateInformation (state.getData(), static_cast<int> (state.getSize()));
                    const auto out = renderPrepared (after, block, total, note);

                    double diff = 0.0;
                    for (int ch = 0; ch < 2; ++ch)
                        for (int i = 0; i < total; ++i)
                            diff = std::max (diff, static_cast<double> (std::abs (out.getSample (ch, i) - reference.getSample (ch, i))));

                    ++cases;
                    if (mode == 0 && diff > 0.0) ++idleNonZero;
                    if (mode == 1 && diff > 0.0) ++playedNonZero;
                    if (mode == 0 && diff > idle)   { idle = diff; idleWorstPrevious = previous; }
                    if (mode == 1 && diff > played) { played = diff; playedWorstPrevious = previous; }
                }
            }

            worstIdle = std::max (worstIdle, idle);
            worstPlayed = std::max (worstPlayed, played);
            std::printf ("%03d|%s|block=%d|idleDiff=%.6g|prev=%d|playedDiff=%.6g|prev=%d|peak=%.4f\n", target + 1, name.toRawUTF8(), block,
                         idle, idleWorstPrevious + 1, played, playedWorstPrevious + 1, static_cast<double> (peak));
            std::fflush (stdout);
        }
    }

    std::printf ("cases=%d idleNonZero=%d playedNonZero=%d worst idleDiff=%.6g playedDiff=%.6g (full scale = 1.0)\n",
                 cases, idleNonZero, playedNonZero, worstIdle, worstPlayed);
    return 0;
}
/** restore で差が出た場合の中身: 音量の包絡 (5 ms ごとの RMS) がどれだけ・いつまで違うか、ピークが基準を超えるか。
    あわせて、「準備済みのインスタンスでプリセットを切り替えた直後の発音」(通常の操作) と同じ出力かどうかも見る。 */
int dumpRestoreDetail (const juce::File& scratch)
{
    int count = 0;
    {
        PolyBriskAudioProcessor probe (scratch);
        count = probe.getPresetManager().getNumPresets();
    }

    const double sampleRate = 48000.0;
    const int total = 48000, block = 64, window = 240;
    const std::vector<TimedMidi> note { { 0, juce::MidiMessage::noteOn (1, 57, 0.8f) }, { 0, juce::MidiMessage::noteOn (1, 64, 0.8f) } };
    const std::vector<int> previousPresets { 0, 4, 9, 20, count / 2, count - 1 };

    double worstDb = 0.0, worstOvershootDb = 0.0, worstSettleMs = 0.0, worstSwitchDiff = 0.0, worstHeadDb = 0.0, worstBodyDb = 0.0;
    int headOver1Db = 0, headOver3Db = 0, bodyOver1Db = 0;

    // 位相の違いに左右されない比べ方: 長めの区間全体の RMS (左右の大きい方) の比
    const auto levelRatioDb = [] (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b, int start, int length)
    {
        const double la = std::max (polybrisk::test::rms (a.getReadPointer (0, start), length), polybrisk::test::rms (a.getReadPointer (1, start), length));
        const double lb = std::max (polybrisk::test::rms (b.getReadPointer (0, start), length), polybrisk::test::rms (b.getReadPointer (1, start), length));
        return std::max (la, lb) < 1.0e-4 ? 0.0 : 20.0 * std::log10 (std::max (lb, 1.0e-6) / std::max (la, 1.0e-6));
    };
    int cases = 0, over1Db = 0, over3Db = 0, settleOver20 = 0, settleOver50 = 0, sameAsSwitch = 0;

    for (int target = 0; target < count; ++target)
    {
        juce::MemoryBlock state;
        juce::String name;
        {
            PolyBriskAudioProcessor source (scratch);
            source.getPresetManager().load (target);
            source.getStateInformation (state);
            name = source.getMetaState().getPresetInfo().name;
        }

        PolyBriskAudioProcessor before (scratch);
        before.setStateInformation (state.getData(), static_cast<int> (state.getSize()));
        before.setRateAndBufferSizeDetails (sampleRate, block);
        before.prepareToPlay (sampleRate, block);
        renderPrepared (before, block, block * 4, {});
        const auto reference = renderPrepared (before, block, total, note);
        const double referencePeak = static_cast<double> (polybrisk::test::peakLevel (reference));

        double targetDb = 0.0, targetOvershoot = 0.0, targetSettle = 0.0, targetHead = 0.0, targetBody = 0.0;
        int targetPrevious = -1, targetPeakAt = 0;

        for (const int previous : previousPresets)
        {
            PolyBriskAudioProcessor after (scratch);
            after.getPresetManager().load (previous);
            after.setRateAndBufferSizeDetails (sampleRate, block);
            after.prepareToPlay (sampleRate, block);
            renderPrepared (after, block, block * 4, {});
            after.setStateInformation (state.getData(), static_cast<int> (state.getSize()));
            const auto out = renderPrepared (after, block, total, note);

            // 通常の操作: 同じ条件で、状態の復元の代わりにプリセットを読み込む
            PolyBriskAudioProcessor switched (scratch);
            switched.getPresetManager().load (previous);
            switched.setRateAndBufferSizeDetails (sampleRate, block);
            switched.prepareToPlay (sampleRate, block);
            renderPrepared (switched, block, block * 4, {});
            switched.getPresetManager().load (target);
            const auto viaSwitch = renderPrepared (switched, block, total, note);

            double switchDiff = 0.0;
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < total; ++i)
                    switchDiff = std::max (switchDiff, static_cast<double> (std::abs (out.getSample (ch, i) - viaSwitch.getSample (ch, i))));

            worstSwitchDiff = std::max (worstSwitchDiff, switchDiff);
            sameAsSwitch += switchDiff == 0.0 ? 1 : 0;

            double maxDb = 0.0, settleMs = 0.0;

            for (int start = 0; start + window <= total; start += window)
            {
                const double a = std::max (polybrisk::test::rms (reference.getReadPointer (0, start), window), polybrisk::test::rms (reference.getReadPointer (1, start), window));
                const double b = std::max (polybrisk::test::rms (out.getReadPointer (0, start), window), polybrisk::test::rms (out.getReadPointer (1, start), window));

                if (std::max (a, b) < 1.0e-3)   // -60 dBFS より小さい区間は比べない
                    continue;

                const double db = std::abs (20.0 * std::log10 (std::max (b, 1.0e-6) / std::max (a, 1.0e-6)));
                maxDb = std::max (maxDb, db);

                if (db > 0.5)
                    settleMs = 1000.0 * (start + window) / sampleRate;
            }

            const double peak = static_cast<double> (polybrisk::test::peakLevel (out));
            const double overshoot = 20.0 * std::log10 (std::max (peak, 1.0e-6) / std::max (referencePeak, 1.0e-6));

            // 最初の 30 ms (アタック) と、300 ms 以降 (落ち着いたあと) の音量の比
            const double head = levelRatioDb (reference, out, 0, 1440);
            const double body = levelRatioDb (reference, out, 14400, total - 14400);
            headOver1Db += std::abs (head) > 1.0 ? 1 : 0;
            headOver3Db += std::abs (head) > 3.0 ? 1 : 0;
            bodyOver1Db += std::abs (body) > 1.0 ? 1 : 0;

            if (std::abs (head) > std::abs (targetHead)) targetHead = head;
            if (std::abs (body) > std::abs (targetBody)) targetBody = body;

            if (overshoot >= targetOvershoot)
            {
                int at = 0;
                for (int i = 0; i < total; ++i)
                    if (std::max (std::abs (out.getSample (0, i)), std::abs (out.getSample (1, i))) >= static_cast<float> (peak))
                    {
                        at = i;
                        break;
                    }

                targetPeakAt = at;
            }

            ++cases;
            over1Db += maxDb > 1.0 ? 1 : 0;
            over3Db += maxDb > 3.0 ? 1 : 0;
            settleOver20 += settleMs > 20.0 ? 1 : 0;
            settleOver50 += settleMs > 50.0 ? 1 : 0;

            if (maxDb > targetDb) { targetDb = maxDb; targetPrevious = previous; }
            targetOvershoot = std::max (targetOvershoot, overshoot);
            targetSettle = std::max (targetSettle, settleMs);
        }

        worstDb = std::max (worstDb, targetDb);
        worstOvershootDb = std::max (worstOvershootDb, targetOvershoot);
        worstSettleMs = std::max (worstSettleMs, targetSettle);
        worstHeadDb = std::max (worstHeadDb, std::abs (targetHead));
        worstBodyDb = std::max (worstBodyDb, std::abs (targetBody));
        std::printf ("%03d|%s|envelopeDiffDb=%.2f|prev=%d|peakOvershootDb=%.2f|peakAtMs=%.1f|first30msDb=%+.2f|after300msDb=%+.2f|settledAfterMs=%.0f|referencePeak=%.4f\n",
                     target + 1, name.toRawUTF8(), targetDb, targetPrevious + 1, targetOvershoot, 1000.0 * targetPeakAt / sampleRate, targetHead, targetBody,
                     targetSettle, referencePeak);
        std::fflush (stdout);
    }

    std::printf ("cases=%d envelope>1dB=%d envelope>3dB=%d settle>20ms=%d settle>50ms=%d worstEnvelopeDb=%.2f worstPeakOvershootDb=%.2f worstSettleMs=%.0f "
                 "sameAsPresetSwitch=%d worstDiffFromPresetSwitch=%.6g first30ms>1dB=%d first30ms>3dB=%d worstFirst30msDb=%.2f after300ms>1dB=%d worstAfter300msDb=%.2f\n",
                 cases, over1Db, over3Db, settleOver20, settleOver50, worstDb, worstOvershootDb, worstSettleMs, sameAsSwitch, worstSwitchDiff,
                 headOver1Db, headOver3Db, worstHeadDb, bodyOver1Db, worstBodyDb);
    return 0;
}
/** ファイルの XML をホストの状態として復元し、取り出し直した状態を出力する (旧バージョンの状態の fixture と、その期待値を作る)。 */
int resave (const juce::File& scratch, const juce::File& input)
{
    PolyBriskAudioProcessor processor (scratch);
    processor.getPresetManager().load (6);      // 既定値ではない音色から始める (復元されなかった値が見分けられるように)
    polybrisk::test::restoreStateFromXml (processor, input.loadFileAsString());
    std::printf ("%s\n", stateXml (processor).toRawUTF8());
    return 0;
}
} // namespace

int main (int argc, char** argv)
{
    const juce::String mode = argc > 1 ? juce::String::fromUTF8 (argv[1]) : juce::String();

    if (mode == "resave" && argc > 2)
    {
        juce::ScopedJuceInitialiser_GUI juceInit;
        const Scratch scratch;
        return resave (scratch.folder, juce::File::getCurrentWorkingDirectory().getChildFile (juce::String::fromUTF8 (argv[2])));
    }

    if (mode != "params" && mode != "states" && mode != "audio" && mode != "tempo" && mode != "restore" && mode != "restoredetail")
    {
        std::cerr << "usage: polybrisk_qa params | states | audio | tempo | restore | restoredetail   (everything goes to stdout)" << std::endl;
        return 2;
    }

    juce::ScopedJuceInitialiser_GUI juceInit;
    const Scratch scratch;

    if (mode == "params")  return dumpParams (scratch.folder);
    if (mode == "states")  return dumpStates (scratch.folder);
    if (mode == "audio")   return dumpAudio (scratch.folder);
    if (mode == "tempo")   return dumpTempo (scratch.folder);
    if (mode == "restoredetail") return dumpRestoreDetail (scratch.folder);
    return dumpRestore (scratch.folder);
}
