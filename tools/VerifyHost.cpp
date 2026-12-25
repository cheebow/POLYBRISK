// Windows の追加自動検証のための、検証専用のプログラム (M11.1-4c)。製品のバイナリーには入らない (テストと同じ扱い)。
//   polybrisk_verify audio                       Factory の全音色と代表の音色のレンダリングを測る (無音、異常値、左右、再現性など)
//   polybrisk_verify blocks                      ブロック長による出力の差を測る (調査用の表。M11.1-4d)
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

//==============================================================================
// blocks: ブロック長による出力の差を測る (調査用。合否は NaN/Inf の有無だけで、差の大きさには期待値を置かない)
// polybrisk_qa audio と同じフレーズ・長さ・テンポ・初期状態で、ブロックの切り方だけを変える。
struct Difference
{
    double maxAbs = 0.0, rms = 0.0;
    int first = -1, differing = 0, maxAt = -1;
};

Difference differenceOf (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b, int lag = 0, int from = 0, int to = -1)
{
    Difference d;
    const int end = to < 0 ? a.getNumSamples() : to;
    double sum = 0.0;
    juce::int64 n = 0;

    for (int ch = 0; ch < a.getNumChannels(); ++ch)
        for (int i = from; i < end; ++i)
        {
            const int j = i + lag;

            if (j < 0 || j >= b.getNumSamples())
                continue;

            const double e = static_cast<double> (a.getSample (ch, i)) - static_cast<double> (b.getSample (ch, j));

            if (! juce::exactlyEqual (e, 0.0))
            {
                ++d.differing;
                if (d.first < 0 || i < d.first)
                    d.first = i;
            }

            if (std::abs (e) > d.maxAbs) { d.maxAbs = std::abs (e); d.maxAt = i; }
            sum += e * e;
            ++n;
        }

    d.rms = n > 0 ? std::sqrt (sum / static_cast<double> (n)) : 0.0;
    return d;
}

std::vector<TimedMidi> qaPhrase()
{
    std::vector<TimedMidi> events;

    for (const int note : { 45, 57, 60, 64 })
    {
        events.push_back ({ at (0.0) + 7, juce::MidiMessage::noteOn (1, note, 0.8f) });
        events.push_back ({ at (0.9), juce::MidiMessage::noteOff (1, note) });
    }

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

bool allFinite (const juce::AudioBuffer<float>& buffer)
{
    for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
        for (int i = 0; i < buffer.getNumSamples(); ++i)
            if (! std::isfinite (buffer.getSample (ch, i)))
                return false;

    return true;
}

/** そのサンプルを含むブロックの先頭 (ブロックの並びを繰り返したとき)。 */
int blockStartOf (const std::vector<int>& blocks, int sample)
{
    int position = 0;

    for (size_t i = 0;; ++i)
    {
        const int n = blocks[i % blocks.size()];

        if (sample < position + n)
            return position;

        position += n;
    }
}

int verifyBlocks()
{
    Scratch scratch;
    const std::vector<int> variable { 1, 37, 512, 3, 64, 2048, 129 };   // polybrisk_qa audio の "var" と同じ
    const double seconds = 3.0;
    const auto phrase = qaPhrase();
    int count = 0;
    {
        PolyBriskAudioProcessor probe (scratch.folder);
        count = probe.getPresetManager().getNumFactoryPresets();
    }

    const auto renderWith = [&] (int index, const std::vector<int>& blocks, const std::vector<TimedMidi>& events)
    {
        PolyBriskAudioProcessor processor (scratch.folder);
        processor.getPresetManager().load (index);
        return polybrisk::test::renderProcessor (processor, rate, blocks, at (seconds), events, bpm);
    };

    say ("INFO", "phrase of polybrisk_qa audio, 3 s, 48 kHz, host 128 BPM; fixed = blocks of 128, variable = blocks of 1 37 512 3 64 2048 129 repeated");
    std::printf ("TABLE index\tname\tcategory\tpeakDb\tmaxAbsDiff\tmaxAbsDiffDb\trmsDiffDb\tfirstDiffSample\tdifferingSamples\tclass\n");

    int identical = 0, small = 0, large = 0, notFinite = 0;
    double worst = 0.0;
    juce::String worstName;
    juce::StringArray identicalNames, toDetail { "Anthem Saw", "Tight Saw Chords", "Arena Brass", "Bell Poly", "Boom Sub Bass", "Breath Pad" };

    for (int i = 0; i < count; ++i)
    {
        juce::String name, category;
        {
            PolyBriskAudioProcessor processor (scratch.folder);
            name = processor.getPresetManager().getEntry (i).info.name;
            category = processor.getPresetManager().getEntry (i).info.category;
        }

        const auto fixed = renderWith (i, { 128 }, phrase);
        const auto varied = renderWith (i, variable, phrase);

        if (! allFinite (fixed) || ! allFinite (varied))
            ++notFinite;

        const auto d = differenceOf (fixed, varied);
        const double peak = static_cast<double> (polybrisk::test::peakLevel (fixed));
        const char* kind = d.differing == 0 ? "identical" : (d.maxAbs <= 1.0e-5 ? "within-1e-5" : "larger");

        if (d.differing == 0) { ++identical; identicalNames.add (name); }
        else if (d.maxAbs <= 1.0e-5) ++small;
        else { ++large; toDetail.addIfNotAlreadyThere (name); }

        if (d.maxAbs > worst) { worst = d.maxAbs; worstName = name; }

        std::printf ("TABLE %d\t%s\t%s\t%.2f\t%.3e\t%.1f\t%.1f\t%d\t%d\t%s\n", i, name.toRawUTF8(), category.toRawUTF8(), db (peak),
                     d.maxAbs, db (d.maxAbs), db (d.rms), d.first, d.differing, kind);
    }

    check (notFinite == 0, "no NaN or Inf with fixed or variable blocks (" + juce::String (count) + " presets)");
    say ("INFO", "fixed 128 against variable blocks: identical " + juce::String (identical) + ", differing within 1e-5 " + juce::String (small)
                 + ", differing more " + juce::String (large) + "; largest difference " + juce::String (worst, 6) + " (" + juce::String (db (worst), 1) + " dBFS, " + worstName + ")");
    say ("INFO", "identical presets: " + identicalNames.joinIntoString (", "));

    // 代表の音色と、差が 1e-5 を超えた音色: 何が差を生むかを切り分ける
    std::printf ("TABLE2 name\tcomparison\tmaxAbsDiff\tmaxAbsDiffDb\trmsDiffDb\tfirstDiffSample\tblockStartFixed\tblockStartOther\tlastEventBefore\tbestLag\trmsAtBestLagDb\tmaxDiffSample\tlastEventBeforeMax\tlagAroundMax\trmsAroundMaxDb\trmsAroundMaxAtLagDb\n");

    for (const auto& wantedName : toDetail)
    {
        const char* wanted = wantedName.toRawUTF8();
        PolyBriskAudioProcessor probe (scratch.folder);
        const int index = indexOfName (probe.getPresetManager(), wanted);

        if (index < 0)
        {
            check (false, juce::String ("representative preset exists: ") + wanted);
            continue;
        }

        const auto reference = renderWith (index, { 128 }, phrase);

        const auto report = [&] (const char* label, const std::vector<int>& blocks, const std::vector<TimedMidi>& events, const juce::AudioBuffer<float>& base)
        {
            const auto other = renderWith (index, blocks, events);
            const auto d = differenceOf (base, other);
            int lastEvent = -1;

            for (const auto& e : events)
                if (d.first >= 0 && e.samplePosition <= d.first)
                    lastEvent = e.samplePosition;

            // 時間のずれか: 左右をまとめて、0.2〜0.8 秒の区間で、ずらしたときの残差が最小になる位置を探す
            int bestLag = 0;
            double bestRms = differenceOf (base, other, 0, at (0.2), at (0.8)).rms;

            if (d.differing > 0)
                for (int lag = -256; lag <= 256; ++lag)
                {
                    const double r = differenceOf (base, other, lag, at (0.2), at (0.8)).rms;
                    if (r < bestRms) { bestRms = r; bestLag = lag; }
                }

            // 最大の差の前後 0.05 秒で、同じことを調べる (差が後半のイベントのあとに出る場合)
            juce::String lastEventAtMax = "-";
            int lagAtMax = 0;
            double rmsAtMax = 0.0, rmsAtMaxLag = 0.0;

            if (d.maxAt >= 0)
            {
                for (const auto& e : events)
                    if (e.samplePosition <= d.maxAt)
                        lastEventAtMax = juce::String (e.samplePosition) + ":" + e.message.getDescription().replaceCharacter ('\t', ' ');

                const int from = std::max (0, d.maxAt - at (0.05)), to = std::min (base.getNumSamples(), d.maxAt + at (0.05));
                rmsAtMax = rmsAtMaxLag = differenceOf (base, other, 0, from, to).rms;

                for (int lag = -256; lag <= 256; ++lag)
                {
                    const double r = differenceOf (base, other, lag, from, to).rms;
                    if (r < rmsAtMaxLag) { rmsAtMaxLag = r; lagAtMax = lag; }
                }
            }

            std::printf ("TABLE2 %s\t%s\t%.3e\t%.1f\t%.1f\t%d\t%d\t%d\t%d\t%d\t%.1f\t%d\t%s\t%d\t%.1f\t%.1f\n", wanted, label, d.maxAbs, db (d.maxAbs), db (d.rms), d.first,
                         d.first >= 0 ? blockStartOf ({ 128 }, d.first) : -1, d.first >= 0 ? blockStartOf (blocks, d.first) : -1, lastEvent, bestLag, db (bestRms),
                         d.maxAt, lastEventAtMax.toRawUTF8(), lagAtMax, db (rmsAtMax), db (rmsAtMaxLag));
        };

        report ("128 vs variable", variable, phrase, reference);
        report ("128 vs 64", { 64 }, phrase, reference);
        report ("128 vs 256", { 256 }, phrase, reference);
        report ("128 vs 1024", { 1024 }, phrase, reference);
        report ("128 vs 128 again", { 128 }, phrase, reference);

        // 途中のイベントがない場合 (先頭のサンプルでノートオンだけ): 差が出れば、イベントの位置でなくブロックの長さそのものによる
        const std::vector<TimedMidi> heldOnly { { 0, juce::MidiMessage::noteOn (1, 57, 0.8f) } };
        const auto heldReference = renderWith (index, { 128 }, heldOnly);
        report ("held note from sample 0: 128 vs variable", variable, heldOnly, heldReference);
        report ("held note from sample 0: 128 vs 64", { 64 }, heldOnly, heldReference);
    }

    say ("INFO", juce::String (failures) + " failure(s)");
    return failures == 0 ? 0 : 1;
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

    if (mode == "blocks")
    {
        juce::ScopedJuceInitialiser_GUI gui;
        return verifyBlocks();
    }

    std::fprintf (stderr, "usage: polybrisk_verify audio | blocks | save <root> <record.json> | load <root> <record.json> | ui <root> [seconds]\n");
    return 2;
}
