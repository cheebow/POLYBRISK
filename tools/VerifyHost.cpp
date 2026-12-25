// Windows の追加自動検証のための、検証専用のプログラム (M11.1-4c)。製品のバイナリーには入らない (テストと同じ扱い)。
//   polybrisk_verify audio                       Factory の全音色と代表の音色のレンダリングを測る (無音、異常値、左右、再現性など)
//   polybrisk_verify save <root> <record.json>   <root> を保存先にして、音色を保存し、設定を変え、記録を書いて終わる
//   polybrisk_verify load <root> <record.json>   新しいプロセスで <root> を読み、記録と比べる (プロセスをまたぐ永続化)
//   polybrisk_verify ui <root> [seconds]         製品の画面を、<root> を保存先にしてウィンドウに出す (画面の自動操作の相手)
//
// 保存先は必ず引数で受け取る: ユーザーの実際のフォルダー (PresetManager::defaultRoot) を使う道はない。
// 保存・読み込み・一覧は、製品の PresetManager をそのまま通す (ここに保存の処理は書かない)。
// 結果は標準出力に 1 行ずつ: "PASS ..." / "FAIL ..." / "INFO ..."。FAIL が 1 つでもあれば、終了コードは 1。
#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "TestHelpers.h"
#include "TestOs.h"

#include <juce_cryptography/juce_cryptography.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <set>
#include <vector>

namespace
{
using polybrisk::test::TimedMidi;

int failures = 0;

juce::String text (const char* utf8)   { return juce::String::fromUTF8 (utf8); }

void say (const char* kind, const juce::String& line)
{
    std::printf ("%s %s\n", kind, line.toRawUTF8());
    std::fflush (stdout);
}

void check (bool ok, const juce::String& what)
{
    say (ok ? "PASS" : "FAIL", what);
    if (! ok)
        ++failures;
}

std::uint64_t hashOf (const juce::AudioBuffer<float>& buffer)
{
    std::uint64_t h = 1469598103934665603ull;   // FNV-1a 64

    for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
    {
        const auto* bytes = reinterpret_cast<const unsigned char*> (buffer.getReadPointer (ch));

        for (size_t i = 0; i < sizeof (float) * static_cast<size_t> (buffer.getNumSamples()); ++i)
            h = (h ^ bytes[i]) * 1099511628211ull;
    }

    return h;
}

juce::String hex (std::uint64_t value)   { return juce::String::toHexString (static_cast<juce::int64> (value)).paddedLeft ('0', 16); }

double db (double linear)   { return linear > 1.0e-12 ? 20.0 * std::log10 (linear) : -240.0; }

struct Window
{
    double peak = 0.0, rmsLeft = 0.0, rmsRight = 0.0;
};

Window measure (const juce::AudioBuffer<float>& buffer, int start, int length)
{
    Window w;
    start = juce::jlimit (0, buffer.getNumSamples(), start);
    length = juce::jlimit (0, buffer.getNumSamples() - start, length);

    if (length <= 0)
        return w;

    w.peak = static_cast<double> (polybrisk::test::peakLevel (buffer, start, length));
    w.rmsLeft = polybrisk::test::rms (buffer.getReadPointer (0) + start, length);
    w.rmsRight = polybrisk::test::rms (buffer.getReadPointer (buffer.getNumChannels() > 1 ? 1 : 0) + start, length);
    return w;
}

constexpr double rate = 48000.0;
constexpr double bpm = 128.0;
int at (double seconds)   { return static_cast<int> (seconds * rate); }

std::vector<TimedMidi> notes (const std::vector<int>& numbers, float velocity, double on, double off)
{
    std::vector<TimedMidi> events;

    for (const int n : numbers)
        events.push_back ({ at (on), juce::MidiMessage::noteOn (1, n, velocity) });
    for (const int n : numbers)
        events.push_back ({ at (off), juce::MidiMessage::noteOff (1, n) });

    return events;
}

juce::AudioBuffer<float> render (PolyBriskAudioProcessor& processor, const std::vector<TimedMidi>& events, double seconds, int block = 128)
{
    return polybrisk::test::renderProcessor (processor, rate, { block }, at (seconds), events, bpm);
}

int indexOfName (polybrisk::PresetManager& presets, const juce::String& name)
{
    for (int i = 0; i < presets.getNumPresets(); ++i)
        if (presets.getEntry (i).info.name == name)
            return i;

    return -1;
}

void setParameter (PolyBriskAudioProcessor& processor, const juce::String& id, float normalised)
{
    if (auto* p = processor.getValueTreeState().getParameter (id))
        p->setValueNotifyingHost (normalised);
}

/** すべてのパラメーターの値 (正規化した値を、そのままの桁で)。保存の前後を比べる。 */
juce::StringPairArray parameterValues (PolyBriskAudioProcessor& processor)
{
    juce::StringPairArray values;

    for (auto* p : processor.getParameters())
        if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*> (p))
            values.set (ranged->getParameterID(), juce::String::formatted ("%.9g", static_cast<double> (ranged->getValue())));

    return values;
}

struct Scratch
{
    Scratch() : folder (juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("polybrisk_verify_" + juce::Uuid().toString())) {}
    ~Scratch() { folder.deleteRecursively(); }
    juce::File folder;
};

//==============================================================================
// audio: 音の検証 (オーディオ装置もホストも使わない)
int verifyAudio()
{
    Scratch scratch;
    const std::vector<int> chord { 48, 60, 64, 67 };
    const double held = 2.0, total = 12.0;
    int count = 0;
    {
        PolyBriskAudioProcessor probe (scratch.folder);
        count = probe.getPresetManager().getNumFactoryPresets();
    }

    say ("INFO", "factory presets: " + juce::String (count) + "  phrase: chord C2 C3 E3 G3 velocity 0.8, held 2 s, rendered 12 s, 48 kHz, block 128, host 128 BPM");
    std::printf ("TABLE index\tname\tcategory\tfinite\tpeakDb\theldRmsLDb\theldRmsRDb\tafterOffDb\tendDb\thash\n");

    std::set<std::uint64_t> distinct;
    int silent = 0, notFinite = 0, tooLoud = 0, overFullScale = 0, oneSided = 0, stillSounding = 0;
    double loudest = 0.0;
    juce::String loudestName;

    for (int i = 0; i < count; ++i)
    {
        PolyBriskAudioProcessor processor (scratch.folder);
        auto& presets = processor.getPresetManager();
        const auto info = presets.getEntry (i).info;

        if (presets.load (i).failed())
        {
            check (false, "factory preset " + juce::String (i + 1) + " loads");
            continue;
        }

        const auto buffer = render (processor, notes (chord, 0.8f, 0.0, held), total);
        const bool finite = polybrisk::test::allFinite (buffer);
        const auto whole = measure (buffer, 0, buffer.getNumSamples());
        const auto during = measure (buffer, 0, at (held));
        const auto after = measure (buffer, at (held + 0.5), at (0.5));
        const auto end = measure (buffer, at (total - 0.5), at (0.5));
        const auto h = hashOf (buffer);
        distinct.insert (h);

        std::printf ("TABLE %03d\t%s\t%s\t%d\t%.2f\t%.2f\t%.2f\t%.2f\t%.2f\t%s\n", i + 1, info.name.toRawUTF8(), info.category.toRawUTF8(), finite ? 1 : 0,
                     db (whole.peak), db (during.rmsLeft), db (during.rmsRight), db (after.peak), db (end.peak), hex (h).toRawUTF8());

        const auto label = juce::String (i + 1).paddedLeft ('0', 3) + " " + info.name;

        if (! finite)                                   { ++notFinite;      say ("FAIL", label + ": NaN or Inf in the output"); ++failures; }
        if (whole.peak < 1.0e-4)                        { ++silent;         say ("FAIL", label + ": silent (peak " + juce::String (db (whole.peak), 1) + " dBFS)"); ++failures; }
        if (whole.peak > 2.0)                           { ++tooLoud;        say ("FAIL", label + ": peak above +6 dBFS (" + juce::String (db (whole.peak), 1) + ")"); ++failures; }
        else if (whole.peak > 1.0)                      { ++overFullScale;  say ("INFO", label + ": peak above 0 dBFS (" + juce::String (db (whole.peak), 2) + ")"); }

        const double l = during.rmsLeft, r = during.rmsRight;
        if (whole.peak >= 1.0e-4 && (l < 1.0e-6 || r < 1.0e-6))
        {
            const auto wholeL = polybrisk::test::rms (buffer.getReadPointer (0), buffer.getNumSamples());
            const auto wholeR = polybrisk::test::rms (buffer.getReadPointer (1), buffer.getNumSamples());

            if (wholeL < 1.0e-6 || wholeR < 1.0e-6)     { ++oneSided;       say ("FAIL", label + ": one channel is silent"); ++failures; }
        }

        // 鍵を離してから 10 秒後にまだ、押していたあいだのピークの半分以上で鳴っていれば、音が止まっていない
        if (during.peak > 1.0e-4 && end.peak > during.peak * 0.5)   { ++stillSounding;  say ("FAIL", label + ": still sounding 10 s after note off"); ++failures; }

        if (whole.peak > loudest)                       { loudest = whole.peak; loudestName = info.name; }
    }

    check (notFinite == 0, "all " + juce::String (count) + " factory presets: no NaN or Inf");
    check (silent == 0, "all factory presets: not silent");
    check (tooLoud == 0, "all factory presets: no peak above +6 dBFS (loudest: " + loudestName + " " + juce::String (db (loudest), 2) + " dBFS; above 0 dBFS: " + juce::String (overFullScale) + ")");
    check (oneSided == 0, "all factory presets: both channels carry sound");
    check (stillSounding == 0, "all factory presets: the sound falls after note off");
    check (static_cast<int> (distinct.size()) == count, "every factory preset gives a different output (" + juce::String (static_cast<int> (distinct.size())) + " different of " + juce::String (count) + ")");

    // ---- 代表の音色: 単音と和音、ベロシティ、マクロ、再現性
    for (const auto* name : { "Anthem Saw", "Tight Saw Chords", "Arena Brass", "Bell Poly", "Boom Sub Bass", "Breath Pad" })
    {
        const auto label = juce::String (name);
        const auto fresh = [&] (PolyBriskAudioProcessor& p) { const int i = indexOfName (p.getPresetManager(), label); return i >= 0 && p.getPresetManager().load (i).wasOk(); };

        PolyBriskAudioProcessor a (scratch.folder), b (scratch.folder), single (scratch.folder);
        if (! fresh (a) || ! fresh (b) || ! fresh (single))
        {
            check (false, label + ": loads");
            continue;
        }

        const auto chordA = render (a, notes (chord, 0.8f, 0.0, held), 4.0);
        const auto chordB = render (b, notes (chord, 0.8f, 0.0, held), 4.0);
        check (hashOf (chordA) == hashOf (chordB), label + ": the same input twice gives the same samples (" + hex (hashOf (chordA)) + ")");

        const auto one = render (single, notes ({ 60 }, 0.8f, 0.0, held), 4.0);
        const auto oneHeld = measure (one, 0, at (held)), chordHeld = measure (chordA, 0, at (held));
        check (oneHeld.peak > 1.0e-4 && hashOf (one) != hashOf (chordA), label + ": a single note sounds and differs from the chord (single "
                   + juce::String (db (oneHeld.rmsLeft), 1) + " dB, chord " + juce::String (db (chordHeld.rmsLeft), 1) + " dB RMS)");

        juce::String levels;
        std::set<std::uint64_t> byVelocity;
        bool allSound = true;

        for (const float velocity : { 0.2f, 0.6f, 1.0f })
        {
            PolyBriskAudioProcessor p (scratch.folder);
            fresh (p);
            const auto out = render (p, notes ({ 60 }, velocity, 0.0, held), 4.0);
            const auto m = measure (out, 0, at (held));
            allSound = allSound && polybrisk::test::allFinite (out) && m.peak > 1.0e-4;
            byVelocity.insert (hashOf (out));
            levels << " v" << juce::String (velocity, 1) << "=" << juce::String (db (m.rmsLeft), 1);
        }

        check (allSound, label + ": sounds at velocity 0.2, 0.6 and 1.0 (RMS dB:" + levels + ")");
        say ("INFO", label + ": different outputs for the 3 velocities: " + juce::String (static_cast<int> (byVelocity.size())));

        int macrosThatChange = 0;
        juce::String which;

        for (int macro = 1; macro <= 4; ++macro)
        {
            PolyBriskAudioProcessor p (scratch.folder);
            fresh (p);
            setParameter (p, "macro." + juce::String (macro), 1.0f);
            const auto out = render (p, notes (chord, 0.8f, 0.0, held), 4.0);

            if (! polybrisk::test::allFinite (out))
                check (false, label + ": macro " + juce::String (macro) + " at 100 % gives NaN or Inf");

            if (hashOf (out) != hashOf (chordA))
            {
                ++macrosThatChange;
                which << " " << macro;
            }
        }

        check (macrosThatChange > 0, label + ": moving a macro changes the sound (macros that change it:" + which + ")");
    }

    return failures == 0 ? 0 : 1;
}

//==============================================================================
// save / load: プロセスをまたぐ永続化
const char* const japaneseName = "\xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e \xe3\x83\x86\xe3\x82\xb9\xe3\x83\x88 \xe9\x9f\xb3\xe8\x89\xb2 \xef\xbc\x91";   // 「日本語 テスト 音色 １」
const std::vector<TimedMidi> recordPhrase() { return notes ({ 48, 60, 64, 67 }, 0.8f, 0.0, 1.5); }

juce::var toVar (const juce::StringPairArray& pairs)
{
    auto* object = new juce::DynamicObject();

    for (const auto& key : pairs.getAllKeys())
        object->setProperty (key, pairs[key]);

    return juce::var (object);
}

int verifySave (const juce::File& root, const juce::File& recordFile)
{
    check (! root.exists() || root.getNumberOfChildFiles (juce::File::findFilesAndDirectories) == 0, "the folder for this run is new or empty: " + root.getFileName());

    auto* record = new juce::DynamicObject();
    juce::var recordVar (record);
    {
        PolyBriskAudioProcessor processor (root);
        auto& presets = processor.getPresetManager();

        const int source = indexOfName (presets, "Anthem Saw");
        check (source >= 0 && presets.load (source).wasOk(), "factory preset Anthem Saw loads");
        const auto factoryId = presets.getEntry (source).info.id;

        setParameter (processor, "macro.1", 0.83f);
        setParameter (processor, "macro.2", 0.17f);

        const auto saved = presets.saveUser (text (japaneseName), "Lead / Hook", { "verify", text ("\xe3\x82\xbf\xe3\x82\xb0") }, "M11.1-4c");
        check (saved.wasOk(), "Save As with a Japanese name: " + saved.message);

        // 上書き: もう 1 つのマクロを動かして、同じ音色へ保存する
        setParameter (processor, "macro.3", 0.91f);
        const auto again = presets.saveCurrent();
        check (again.wasOk(), "Save (overwrite) of the same preset: " + again.message);

        const int mine = indexOfName (presets, text (japaneseName));
        check (mine >= 0, "the list shows the saved preset");

        if (mine >= 0)
        {
            const auto file = presets.getEntry (mine).file;
            check (file.existsAsFile() && file.getParentDirectory() == root.getChildFile ("Presets").getChildFile ("User"), "its file is in Presets/User: " + file.getFileName());
            check (file.getFileNameWithoutExtension() == text (japaneseName), "the file name is the preset name");
            record->setProperty ("file", file.getFileName());
            record->setProperty ("id", presets.getEntry (mine).info.id);
            record->setProperty ("fileSha256", juce::SHA256 (file).toHexString());
        }

        record->setProperty ("parameters", toVar (parameterValues (processor)));

        // 予約の名前、同じ名前
        const auto reserved = presets.saveUser ("CON", "Lead / Hook", {}, {});
        check (reserved.wasOk(), "Save As with the name CON: " + reserved.message);
        const int con = indexOfName (presets, "CON");
        record->setProperty ("reservedFile", con >= 0 ? presets.getEntry (con).file.getFileName() : juce::String());

        // 設定
        check (presets.setFavourite (factoryId, true).wasOk(), "a factory preset is marked as favourite");
        check (mine >= 0 && presets.setFavourite (presets.getEntry (indexOfName (presets, text (japaneseName))).info.id, true).wasOk(), "the saved preset is marked as favourite");
        check (presets.setPerformanceLock (true).wasOk(), "Performance Lock is switched on");
        record->setProperty ("favouriteFactoryId", factoryId);

        // Export (保存先のフォルダーの外へ)。いまの音色は CON なので、日本語の音色を読み直してから書き出す
        check (presets.load (indexOfName (presets, text (japaneseName))).wasOk(), "the saved preset loads again in the same process");
        const auto exported = root.getSiblingFile (root.getFileName() + "-export").getChildFile (text ("\xe6\x9b\xb8\xe3\x81\x8d\xe5\x87\xba\xe3\x81\x97 1.json"));   // 「書き出し 1.json」
        check (exported.getParentDirectory().createDirectory().wasOk() && presets.exportCurrent (exported).wasOk(), "Export to a Japanese file name outside the preset folder");
        record->setProperty ("exported", exported.getFullPathName());
    }

    // 別のインスタンス (同じプロセス) が、同じ名前で保存しようとすると、確認を求める (置き換えない)
    {
        PolyBriskAudioProcessor other (root);
        const auto clash = other.getPresetManager().saveUser (text (japaneseName), "Lead / Hook", {}, {});
        check (clash.needsConfirmation(), "another instance saving under the same name is asked to confirm (nothing is replaced)");
    }

    // 音: 保存した音色を、新しいインスタンスで読んでレンダリングする (load の側が、別のプロセスで同じことをして比べる)
    {
        PolyBriskAudioProcessor fresh (root);
        auto& presets = fresh.getPresetManager();
        check (presets.setPerformanceLock (false).wasOk() && presets.load (indexOfName (presets, text (japaneseName))).wasOk(), "a new instance loads the saved preset");
        const auto same = parameterValues (fresh);
        const auto& before = *record->getProperty ("parameters").getDynamicObject();
        int different = 0;

        for (const auto& key : same.getAllKeys())
            if (before.getProperty (key).toString() != same[key])
                ++different;

        check (different == 0, "a new instance in the same process: all " + juce::String (same.size()) + " parameters equal the saved ones");
        record->setProperty ("audioHash", hex (hashOf (render (fresh, recordPhrase(), 3.0))));
        check (presets.setPerformanceLock (true).wasOk(), "Performance Lock is switched on again");
    }

    check (recordFile.replaceWithText (juce::JSON::toString (recordVar)), "the record for the second process is written");
    return failures == 0 ? 0 : 1;
}

int verifyLoad (const juce::File& root, const juce::File& recordFile)
{
    const auto record = juce::JSON::parse (recordFile);
    check (record.isObject(), "the record of the first process is read");

    if (! record.isObject())
        return 1;

    check (root.getChildFile ("settings.json").existsAsFile(), "settings.json is in the folder");
    check (root.getChildFile ("Presets").getChildFile ("User").getChildFile (record["file"].toString()).existsAsFile(), "the preset file is in Presets/User: " + record["file"].toString());
    check (record["reservedFile"].toString() == "_CON.json" || ! juce::SystemStats::getOperatingSystemName().startsWithIgnoreCase ("Windows"),
           "the preset named CON is in the file " + record["reservedFile"].toString());

    PolyBriskAudioProcessor processor (root);
    auto& presets = processor.getPresetManager();
    const int mine = indexOfName (presets, text (japaneseName));
    check (mine >= 0, "a new process lists the saved preset by its Japanese name");
    check (indexOfName (presets, "CON") >= 0, "a new process lists the preset named CON");
    check (presets.getNumPresets() == presets.getNumFactoryPresets() + 2, "the list is the factory presets and the 2 saved ones (" + juce::String (presets.getNumPresets()) + ")");

    if (mine < 0)
        return 1;

    check (presets.getEntry (mine).info.id == record["id"].toString(), "its ID is the same");
    check (juce::SHA256 (presets.getEntry (mine).file).toHexString() == record["fileSha256"].toString(), "its file has the same bytes as when the first process ended");
    check (presets.isFavourite (record["favouriteFactoryId"].toString()) && presets.isFavourite (record["id"].toString()), "both favourites are remembered");
    check (presets.getPerformanceLock(), "Performance Lock is remembered");
    check (presets.setPerformanceLock (false).wasOk(), "Performance Lock is switched off");

    const auto compare = [&] (const juce::String& what)
    {
        const auto now = parameterValues (processor);
        const auto* before = record["parameters"].getDynamicObject();
        int different = 0;
        juce::String first;

        for (const auto& key : now.getAllKeys())
            if (before == nullptr || before->getProperty (key).toString() != now[key])
            {
                if (different++ == 0)
                    first = key + " " + (before != nullptr ? before->getProperty (key).toString() : juce::String ("?")) + " -> " + now[key];
            }

        check (different == 0 && now.size() > 0, what + ": all " + juce::String (now.size()) + " parameters equal the saved ones" + (different > 0 ? " (first difference: " + first + ")" : juce::String()));
    };

    // 別の音色を選んでから、保存した音色を読む
    check (presets.load (indexOfName (presets, "Bell Poly")).wasOk(), "another preset is selected first");
    check (presets.load (mine).wasOk(), "the saved preset loads");
    compare ("after a restart");
    check (std::abs (processor.getValueTreeState().getParameter ("macro.3")->getValue() - 0.91f) < 1.0e-6f, "the macro moved before the overwrite has the overwritten value");

    {
        PolyBriskAudioProcessor fresh (root);
        check (fresh.getPresetManager().load (indexOfName (fresh.getPresetManager(), text (japaneseName))).wasOk(), "a second instance loads it");
        const auto h = hex (hashOf (render (fresh, recordPhrase(), 3.0)));
        check (h == record["audioHash"].toString(), "the rendered sound has the same samples as in the first process (" + h + ")");
    }

    // Import: 書き出したファイルを読み込む (名前が重なるので、別のファイルになる)
    const juce::File exported (record["exported"].toString());
    check (exported.existsAsFile(), "the exported file is still there");
    const int before = presets.getNumPresets();
    check (presets.importFile (exported).wasOk(), "Import of the exported file");
    presets.refresh();
    check (presets.getNumPresets() == before + 1, "the list has one more preset after the import");

    int imported = -1;
    for (int i = 0; i < presets.getNumPresets(); ++i)
        if (! presets.getEntry (i).info.factory && i != indexOfName (presets, "CON") && presets.getEntry (i).file != presets.getEntry (indexOfName (presets, text (japaneseName))).file
            && presets.getEntry (i).info.name.startsWith (text (japaneseName).upToFirstOccurrenceOf (" ", false, false)))
            imported = i;

    check (imported >= 0, "the imported preset is in the list" + (imported >= 0 ? " (" + presets.getEntry (imported).info.name + ", " + presets.getEntry (imported).file.getFileName() + ")" : juce::String()));

    if (imported >= 0)
    {
        check (presets.load (indexOfName (presets, "Bell Poly")).wasOk() && presets.load (imported).wasOk(), "the imported preset loads");
        compare ("after Export and Import");
    }

    return failures == 0 ? 0 : 1;
}

//==============================================================================
// ui: 製品の画面をウィンドウに出す。オーディオ装置は開かない (別のスレッドが、音を捨てながらプロセッサーを動かす)
class Pump final : public juce::Thread
{
public:
    explicit Pump (PolyBriskAudioProcessor& p) : juce::Thread ("verify audio pump"), processor (p) {}

    void run() override
    {
        constexpr int block = 480;
        processor.setRateAndBufferSizeDetails (rate, block);
        processor.prepareToPlay (rate, block);
        juce::AudioBuffer<float> buffer (2, block);
        juce::MidiBuffer midi;

        while (! threadShouldExit())
        {
            buffer.clear();
            midi.clear();
            processor.processBlock (buffer, midi);
            wait (10);
        }

        processor.releaseResources();
    }

private:
    PolyBriskAudioProcessor& processor;
};

class HostWindow final : public juce::DocumentWindow, private juce::Timer
{
public:
    HostWindow (PolyBriskAudioProcessor& p, const juce::File& layoutFileToWrite)
        : juce::DocumentWindow ("POLYBRISK Verify Host", juce::Colours::black, juce::DocumentWindow::closeButton), layoutFile (layoutFileToWrite)
    {
        setUsingNativeTitleBar (true);
        setContentOwned (p.createEditor(), true);
        setResizable (false, false);
        centreWithSize (getWidth(), getHeight());
        setVisible (true);
        startTimer (500);
    }

    ~HostWindow() override { stopTimer(); clearContentComponent(); }

    void closeButtonPressed() override { juce::MessageManager::getInstance()->stopDispatchLoop(); }

private:
    // 画面の部品の位置 (ウィンドウの中の、物理ピクセル) を書き出す: 自動操作が、座標を推測しないで済むように
    void timerCallback() override
    {
        auto* content = getContentComponent();
        auto* peer = getPeer();

        if (content == nullptr || peer == nullptr)
            return;

        const double scale = peer->getPlatformScaleFactor();
        juce::String out;
        out << "scale " << scale << "\n";
        describe (*content, *content, scale, 0, out);

        // モーダルの部品 (メニュー、ダイアログ) がデスクトップにあれば、それも
        for (int i = 0; i < juce::Desktop::getInstance().getNumComponents(); ++i)
            if (auto* top = juce::Desktop::getInstance().getComponent (i); top != nullptr && top != this)
            {
                out << "desktop " << juce::String (typeid (*top).name()) << " " << (top->getScreenBounds() * static_cast<float> (scale)).toString() << "\n";
                describe (*top, *top, scale, 1, out);
            }

        if (out != lastLayout)
        {
            lastLayout = out;
            layoutFile.replaceWithText (out);
        }
    }

    static void describe (juce::Component& rootComponent, juce::Component& c, double scale, int depth, juce::String& out)
    {
        if (! c.isVisible() || depth > 12)
            return;

        juce::String label = c.getName();
        if (auto* button = dynamic_cast<juce::Button*> (&c))       label = "button:" + button->getButtonText() + "|" + c.getName();
        else if (dynamic_cast<juce::TextEditor*> (&c) != nullptr)   label = "editor:" + c.getName();
        else if (auto* l = dynamic_cast<juce::Label*> (&c))         label = "label:" + l->getText();
        else if (dynamic_cast<juce::ListBox*> (&c) != nullptr)      label = "list:" + c.getName();

        if (label.isNotEmpty() || c.getTitle().isNotEmpty() || c.getComponentID().isNotEmpty())
        {
            const auto area = (rootComponent.getLocalArea (&c, c.getLocalBounds()).toDouble() * scale).toNearestInt();
            out << juce::String::repeatedString (" ", depth) << area.getCentreX() << "," << area.getCentreY() << " " << area.getWidth() << "x" << area.getHeight()
                << " [" << label << "] title=[" << c.getTitle() << "] id=[" << c.getComponentID() << "]\n";
        }

        for (auto* child : c.getChildren())
            describe (rootComponent, *child, scale, depth + 1, out);
    }

    juce::File layoutFile;
    juce::String lastLayout;
};

int runUi (const juce::File& root, double seconds)
{
    juce::ScopedJuceInitialiser_GUI gui;
    {
        // Standalone と同じ画面 (画面内鍵盤とホイール) にする。ラッパーの種類は、生成のときに決まる
        juce::AudioProcessor::setTypeOfNextNewPlugin (juce::AudioProcessor::wrapperType_Standalone);
        PolyBriskAudioProcessor processor (root);
        juce::AudioProcessor::setTypeOfNextNewPlugin (juce::AudioProcessor::wrapperType_Undefined);
        Pump pump (processor);
        pump.startThread();
        {
            HostWindow window (processor, root.getSiblingFile (root.getFileName() + "-layout.txt"));

            // 置き去りにしない: 決めた時間が過ぎたら、自分で終わる
            juce::Timer::callAfterDelay (static_cast<int> (seconds * 1000.0), [] { juce::MessageManager::getInstance()->stopDispatchLoop(); });
            juce::MessageManager::getInstance()->runDispatchLoop();
        }
        pump.stopThread (2000);
    }

    say ("INFO", "ui host ended");
    return 0;
}
}

//==============================================================================
int main (int argc, char** argv)
{
    const auto arguments = polybrisk::test::os::commandLineArguments (argc, argv);
    const auto mode = arguments[0];
    const auto fileAt = [&] (int index) { return juce::File::getCurrentWorkingDirectory().getChildFile (arguments[index]); };

    // 保存先は、明示したフォルダーだけ。省略したコードが実際のフォルダーを読むこともないようにする
    if (mode == "save" || mode == "load" || mode == "ui")
    {
        if (arguments.size() < 2 || arguments[1].isEmpty())
        {
            std::fprintf (stderr, "polybrisk_verify: the preset folder for this run is required\n");
            return 2;
        }

        const auto root = fileAt (1);

        if (root == polybrisk::PresetManager::defaultRoot() || root.isAChildOf (polybrisk::PresetManager::defaultRoot())
            || polybrisk::PresetManager::defaultRoot().isAChildOf (root))
        {
            std::fprintf (stderr, "polybrisk_verify: refusing to use the user's real preset folder\n");
            return 2;
        }

        polybrisk::PresetManager::setDefaultRootForTests (root);

        if (mode == "ui")
            return runUi (root, arguments.size() > 2 ? juce::jlimit (5.0, 900.0, arguments[2].getDoubleValue()) : 120.0);

        if (arguments.size() < 3)
        {
            std::fprintf (stderr, "polybrisk_verify: the record file is required\n");
            return 2;
        }

        juce::ScopedJuceInitialiser_GUI gui;
        return mode == "save" ? verifySave (root, fileAt (2)) : verifyLoad (root, fileAt (2));
    }

    if (mode == "audio")
    {
        juce::ScopedJuceInitialiser_GUI gui;
        return verifyAudio();
    }

    std::fprintf (stderr, "usage: polybrisk_verify audio | save <root> <record.json> | load <root> <record.json> | ui <root> [seconds]\n");
    return 2;
}
