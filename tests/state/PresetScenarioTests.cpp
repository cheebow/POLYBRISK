#include "PluginProcessor.h"
#include "TestHelpers.h"
#include "TestOs.h"
#include "state/Parameters.h"
#include "state/SafeFileFaults.h"

#include <cerrno>
#include <cmath>
#include <limits>
#include <map>

/** プリセットの管理の「同じ操作 → 同じ結果」の記録 (互換性の基準)。

    決まった順に操作を行い、操作ごとに、結果 (成否と文面)、一覧、いまの音色、User フォルダーと settings.json の
    ファイル名と中身を 1 つの文字列に書き出す。それを tests/fixtures/preset-scenario-0.1.2.txt と比べる。fixture は、
    0.1.2 の実装の出力。プリセットの管理 (PresetManager、SafeFile、設定ファイル) に手を入れたときに、同じ操作の結果が
    1 バイトも違わないことを、このテストが確かめる。fixture を新しい出力に合わせて書き換えない (違いは、挙動の変化)。

    実行のたびに変わる値は、比べる前に置き換える (ほかは、そのまま比べる):
      - 新しく作る ID (juce::Uuid)                -> 出てきた順に <uuid-1>、<uuid-2>…
      - 一時フォルダーの場所                       -> <root>、<elsewhere>
    ファイルの中身は、前の書き出しから変わったときだけ書き出す (変わっていなければ "(as before)")。
    版 (内容の SHA-256 とファイル名) は、ID を含む内容から決まるので書き出さない (内容そのものを書き出している)。

    環境変数 POLYBRISK_WRITE_PRESET_SCENARIO にファイル名を入れて実行すると、比べる代わりに、出力をそこへ書く。 */
namespace
{
namespace ids = polybrisk::params::id;
namespace files = polybrisk::files;
using polybrisk::PresetManager;
using polybrisk::PresetSaveIntent;
using polybrisk::PresetSaveResult;
using polybrisk::test::TempFolder;

/** x86_64 で、0.1.2 の基準 (arm64 で採ったもの) と最後の桁が違い得るパラメーター (D-084 と同じ種類の違い)。
    arm64 のコンパイラーは範囲の変換 (start + (end - start) * p) に積和演算 (FMA) を使い、x86_64 は使わないため。
    Rosetta 2 でこの記録に実際に出たものだけ (fx.drive.output: 基準 7.15256e-7、x86_64 は 0.0。D-096 (19))。 */
bool isKnownX86RoundingId (const juce::String& parameterId) { return parameterId == ids::driveOutput; }

/** 書き出した音色のファイルの 1 行 (    "id": 値,<CR>) を、ID と値に分ける。その形でなければ false。 */
bool splitParameterLine (const juce::String& line, juce::String& parameterId, juce::String& value)
{
    const auto text = line.trimStart();
    if (! text.startsWithChar ('"'))
        return false;
    const int close = text.indexOf (1, "\": ");
    if (close < 0)
        return false;
    parameterId = text.substring (1, close);
    value = text.substring (close + 3).upToFirstOccurrenceOf ("<CR>", false, false).trimEnd();
    if (value.endsWithChar (','))
        value = value.dropLastCharacters (1);
    return value.isNotEmpty() && value.containsOnly ("0123456789+-.eE") && value.containsAnyOf ("0123456789");
}

/** 基準の行と今の行の違いが、丸めの差として許せるか: 同じ行の形・同じ ID で、ID が上の一覧にあり、値の差が、
    そのパラメーターの範囲の端の大きいほうでの float の 1 ULP 以内 (観測した差は 0.4 ULP)。行のほかの部分は同じであること。 */
bool differsOnlyByKnownRounding (const juce::String& want, const juce::String& got)
{
    juce::String wantId, wantValue, gotId, gotValue;
    if (! splitParameterLine (want, wantId, wantValue) || ! splitParameterLine (got, gotId, gotValue))
        return false;
    if (wantId != gotId || ! isKnownX86RoundingId (wantId))
        return false;
    if (want.replace (wantValue, "#") != got.replace (gotValue, "#"))
        return false;
    const auto* definition = polybrisk::params::find (wantId);
    if (definition == nullptr)
        return false;
    const float magnitude = std::max (std::abs (definition->min), std::abs (definition->max));
    const double tolerance = static_cast<double> (std::nextafter (magnitude, std::numeric_limits<float>::infinity()) - magnitude);
    return std::abs (wantValue.getDoubleValue() - gotValue.getDoubleValue()) <= tolerance;
}

class Recorder
{
public:
    Recorder (const juce::File& rootFolder, const juce::File& elsewhereFolder) : root (rootFolder), elsewhere (elsewhereFolder) {}

    void line (const juce::String& text) { out << tidy (rewrite.first.isNotEmpty() ? text.replace (rewrite.first, rewrite.second) : text) << "\n"; }

    /** 空でなければ、記録する行の中の first を second に読み替える (Windows で、システムのエラーの番号を基準の番号にそろえる)。 */
    std::pair<juce::String, juce::String> rewrite;

    void step (const juce::String& title, PolyBriskAudioProcessor& p)
    {
        line ("");
        line ("== " + title);
        snapshot (p);
    }

    void result (const juce::String& what, const PresetSaveResult& r)
    {
        const char* status = r.status == PresetSaveResult::Status::saved ? "saved" : r.status == PresetSaveResult::Status::needsConfirmation ? "needsConfirmation" : "failed";
        line (what + " -> " + status + " why=" + juce::String (static_cast<int> (r.why)) + " name=[" + r.name + "] notAUserPreset=" + juce::String (r.notAUserPreset ? 1 : 0)
              + " revisionFile=[" + r.revision.fromFirstOccurrenceOf (":", false, false) + "] message=[" + r.message + "]");
    }

    void result (const juce::String& what, const juce::Result& r) { line (what + " -> " + (r.wasOk() ? juce::String ("ok") : "failed [" + r.getErrorMessage() + "]")); }

    juce::String text() const { return out; }

private:
    juce::String tidy (juce::String text)
    {
        text = text.replace (root.getFullPathName(), "<root>").replace (elsewhere.getFullPathName(), "<elsewhere>");

       #if JUCE_WINDOWS
        // 文面の中のパス (<root>・<elsewhere> の続き) の区切りを、基準 (macOS で採った) と同じ "/" にそろえる。
        // そろえるのはパスの終わり ("]"、引用符、行の終わり) まで: JSON の中の "\" には触れない
        for (const auto* token : { "<root>", "<elsewhere>" })
            for (int at = text.indexOf (token); at >= 0; at = text.indexOf (at + 1, token))
                for (int i = at; i < text.length() && text[i] != ']' && text[i] != '"' && text[i] != '\n'; ++i)
                    if (text[i] == '\\')
                        text = text.replaceSection (i, 1, "/");
       #endif

        // 新しく作られた ID: 8-4-4-4-12 桁の 16 進
        for (int i = 0; i + 36 <= text.length(); ++i)
        {
            const auto candidate = text.substring (i, i + 36);
            bool isUuid = true;

            for (int c = 0; c < 36 && isUuid; ++c)
                isUuid = (c == 8 || c == 13 || c == 18 || c == 23) ? candidate[c] == '-' : juce::CharacterFunctions::getHexDigitValue (candidate[c]) >= 0;

            if (! isUuid)
                continue;

            if (uuids.find (candidate) == uuids.end())
                uuids[candidate] = "<uuid-" + juce::String (static_cast<int> (uuids.size()) + 1) + ">";

            const auto name = uuids[candidate];
            text = text.substring (0, i) + name + text.substring (i + 36);
            i += name.length() - 1;
        }

        return text;
    }

    void snapshot (PolyBriskAudioProcessor& p)
    {
        auto& manager = p.getPresetManager();
        const auto info = p.getMetaState().getPresetInfo();
        line ("current: id=[" + info.id + "] name=[" + info.name + "] category=[" + info.category + "] author=[" + info.author + "] tags=[" + info.tags.joinIntoString ("|")
              + "] factory=" + juce::String (info.factory ? 1 : 0) + " dirty=" + juce::String (p.getMetaState().isDirty() ? 1 : 0)
              + " index=" + juce::String (manager.getCurrentIndex()) + " loadedFile=[" + manager.getLoadedRevision().fromFirstOccurrenceOf (":", false, false) + "]"
              + " performanceLock=" + juce::String (manager.getPerformanceLock() ? 1 : 0));

        for (int i = 0; i < manager.getNumPresets(); ++i)
        {
            const auto& e = manager.getEntry (i);

            if (! e.info.factory)
                line ("  user " + juce::String (i - manager.getNumFactoryPresets()) + ": id=[" + e.info.id + "] idInFile=[" + e.idInFile + "] name=[" + e.info.name + "] category=[" + e.info.category
                      + "] file=[" + e.file.getFileName() + "] favourite=" + juce::String (manager.isFavourite (e.info.id) ? 1 : 0));
        }

        juce::StringArray favouriteFactory;
        for (int i = 0; i < manager.getNumFactoryPresets(); ++i)
            if (manager.isFavourite (manager.getEntry (i).info.id))
                favouriteFactory.add (manager.getEntry (i).info.id);

        line ("  factory: " + juce::String (manager.getNumFactoryPresets()) + " favourites=[" + favouriteFactory.joinIntoString (",") + "]");

        auto found = root.findChildFiles (juce::File::findFilesAndDirectories, true);
        juce::StringArray paths;
        for (const auto& f : found)
        {
            auto relative = f.getRelativePathFrom (root);
           #if JUCE_WINDOWS
            relative = relative.replaceCharacter ('\\', '/');    // 記録は "/" 区切り (基準は macOS で採った)。並べる前にそろえる
           #endif
            paths.add (relative + (f.isDirectory() ? "/" : ""));
        }
        paths.sort (false);

        for (const auto& path : paths)
        {
            line ("  file " + path);
            const auto f = root.getChildFile (path);

            if (! f.existsAsFile() || f.getSize() == 0)
                continue;

            // 中身は、前に書き出したときから変わったときだけ書き出す (ID を置き換えた後の形で比べる)
            const auto content = tidy (f.loadFileAsString().replace ("\r", "<CR>"));

            if (lastContent[path] == content)
                out << "    (as before)\n";
            else
                out << "<<<\n" << content << "\n>>>\n";

            lastContent[path] = content;
        }
    }

    juce::File root, elsewhere;
    juce::String out;
    std::map<juce::String, juce::String> uuids, lastContent;
};

void setValue (PolyBriskAudioProcessor& processor, const char* parameterId, float realValue)
{
    auto* param = processor.getValueTreeState().getParameter (parameterId);
    param->setValueNotifyingHost (param->convertTo0to1 (realValue));
}

int indexOfFile (PresetManager& manager, const juce::String& fileName)
{
    for (int i = 0; i < manager.getNumPresets(); ++i)
        if (! manager.getEntry (i).info.factory && manager.getEntry (i).file.getFileName() == fileName)
            return i;

    return -1;
}

class PresetScenarioTests final : public juce::UnitTest
{
public:
    PresetScenarioTests() : juce::UnitTest ("Preset scenario (bytes and messages as in 0.1.2)", "presetscenario") {}

    void runTest() override
    {
        beginTest ("The same operations give the same files, settings, list and messages as before the move to the shared preset library");

        files::fileFaults().reset();
        const TempFolder rootHolder ("scenario"), elsewhereHolder ("scenario_elsewhere");
        const auto root = rootHolder.folder, elsewhere = elsewhereHolder.folder;
        const auto user = root.getChildFile ("Presets").getChildFile ("User");
        Recorder rec (root, elsewhere);

        {
            PolyBriskAudioProcessor a (root), b (root);
            auto& m = a.getPresetManager();
            const auto saveAs = [&] (PolyBriskAudioProcessor& p, const juce::String& name, const PresetSaveIntent& intent = {})
            {
                return p.getPresetManager().saveUser (name, "Lead / Hook", { "bright", " wide ", "a|b", "bright" }, "  a description  ", intent);
            };

            rec.step ("start: nothing on disk", a);

            // ---- お気に入り・Performance Lock: 何も変わらない操作は、設定ファイルを作らない
            rec.result ("unfavourite something that is not a favourite", m.setFavourite ("no-such-id", false));
            rec.result ("performance lock off (already off)", m.setPerformanceLock (false));
            rec.step ("after no-op settings changes", a);
            const auto factoryId = m.getEntry (3).info.id;
            rec.result ("favourite a factory preset", m.setFavourite (factoryId, true));
            rec.step ("after the first favourite", a);
            rec.result ("performance lock on", m.setPerformanceLock (true));
            rec.result ("favourite the same again", m.setFavourite (factoryId, true));
            rec.step ("after performance lock on", a);
            rec.result ("performance lock off", m.setPerformanceLock (false));

            // ---- Save As
            setValue (a, ids::ampAttack, 11.0f);
            rec.result ("save as Lead", saveAs (a, "Lead"));
            rec.step ("after save as Lead", a);
            setValue (a, ids::ampAttack, 12.0f);
            rec.result ("save as Lead again (own preset: no question)", saveAs (a, "Lead"));
            rec.result ("save as A/B", saveAs (a, "A/B"));
            rec.result ("save as AB (another sound with the same file name)", saveAs (a, "AB"));
            rec.result ("save as ab", saveAs (a, "ab"));
            rec.result ("save as ~.hidden name", saveAs (a, " ~.hidden name "));
            rec.result ("save as ...", saveAs (a, "..."));
            rec.result ("save as (empty)", saveAs (a, "   "));
            rec.result ("save as a long name", saveAs (a, juce::String::repeatedString ("Long name ", 9)));
            rec.result ("save as a factory name", saveAs (a, m.getEntry (0).info.name));
            rec.step ("after several Save As", a);

            // ---- 別のインスタンスが持つ名前: 確認、取り消し、同意
            setValue (b, ids::ampAttack, 21.0f);
            auto asked = saveAs (b, "Lead");
            rec.result ("b: save as Lead (not b's own)", asked);
            rec.step ("b asked, nothing written", b);
            rec.result ("b: save as Lead, confirmed", saveAs (b, "Lead", { asked.revision, true }));
            rec.result ("b: save as Lead, the same confirmation again (stale)", saveAs (b, "Lead", { asked.revision, true }));
            rec.step ("b replaced Lead", b);

            // ---- Save (ヘッダー): 自分の版、ほかで変えられた版、Factory、未保存
            m.refresh();
            rec.result ("a: load Lead", m.load (indexOfFile (m, "Lead.json")));
            setValue (a, ids::ampAttack, 13.0f);
            rec.result ("a: save current", m.saveCurrent());
            setValue (b, ids::ampAttack, 22.0f);
            asked = b.getPresetManager().saveCurrent();
            rec.result ("b: save current (a changed the file since)", asked);
            rec.result ("b: save current, confirmed", b.getPresetManager().saveCurrent ({ asked.revision, true }));
            rec.step ("after Save from both", b);
            rec.result ("a: load factory 5", m.load (5));
            rec.result ("a: save current on a factory preset", m.saveCurrent());
            rec.result ("a: load init", m.loadInit());
            rec.result ("a: save current on init", m.saveCurrent());
            rec.result ("a: load adjacent -1", m.loadAdjacent (-1));
            rec.step ("a after factory, init and previous", a);

            // ---- プロジェクトから戻った音色
            m.refresh();
            rec.result ("a: load AB", m.load (indexOfFile (m, "AB.json")));
            juce::MemoryBlock project;
            a.getStateInformation (project);
            rec.result ("a: load factory 7", m.load (7));
            a.setStateInformation (project.getData(), static_cast<int> (project.getSize()));
            rec.step ("a restored the project that held AB", a);
            asked = m.saveCurrent();
            rec.result ("a: save current (came with the project)", asked);
            rec.result ("a: save current, confirmed", m.saveCurrent ({ asked.revision, true }));
            rec.step ("a saved the project's sound", a);

            // ---- 改名
            m.refresh();
            rec.result ("rename Lead -> Lead Two", m.renameUser (indexOfFile (m, "Lead.json"), "Lead Two"));
            rec.result ("rename Lead Two -> lead two (spelling only)", m.renameUser (indexOfFile (m, "Lead Two.json"), "lead two"));
            rec.step ("after renames", a);
            rec.result ("rename ab -> A/B (the file name is taken by another preset)", m.renameUser (indexOfFile (m, "ab (3).json"), "A/B"));
            rec.result ("rename to (empty)", m.renameUser (indexOfFile (m, "AB.json"), "  "));
            rec.result ("rename a factory preset", m.renameUser (0, "Mine"));
            rec.result ("a: load AB", m.load (indexOfFile (m, "AB.json")));
            rec.result ("rename the current preset AB -> Current", m.renameUser (indexOfFile (m, "AB.json"), "Current"));
            rec.step ("after renaming the current preset", a);
            const int stale = indexOfFile (m, "Current.json");
            setValue (b, ids::ampAttack, 23.0f);
            b.getPresetManager().refresh();
            rec.result ("b: load Current", b.getPresetManager().load (indexOfFile (b.getPresetManager(), "Current.json")));
            setValue (b, ids::ampAttack, 24.0f);
            rec.result ("b: save current", b.getPresetManager().saveCurrent());
            rec.result ("a: rename Current with a stale list", m.renameUser (stale, "Stale"));
            rec.result ("a: delete Current with a stale version", m.deleteUser (indexOfFile (m, "Current.json"), "0000:Current.json"));

            // ---- ID のないファイル、複製
            user.getChildFile ("Hand Made.json").replaceWithText (R"({ "schemaVersion": 1, "name": "Hand Made", "parameters": { "amp.attack": 31.0 } })");
            user.getChildFile ("Current.json").copyFileTo (user.getChildFile ("Current copy.json"));
            m.refresh();
            rec.step ("a file without an id, and a copy made in the Finder", a);
            rec.result ("favourite the copy's list id", m.setFavourite (m.getEntry (indexOfFile (m, "Current copy.json")).info.id, true));
            rec.result ("favourite the original's list id", m.setFavourite (m.getEntry (indexOfFile (m, "Current.json")).info.id, true));
            rec.result ("a: load Hand Made", m.load (indexOfFile (m, "Hand Made.json")));
            setValue (a, ids::ampAttack, 32.0f);
            rec.result ("a: save current (the file had no id)", m.saveCurrent());
            rec.step ("after saving the file without an id", a);
            rec.result ("a: load the original Current", m.load (indexOfFile (m, "Current.json")));
            setValue (a, ids::ampAttack, 33.0f);
            rec.result ("a: save current (a copy shares its id)", m.saveCurrent());
            rec.result ("rename the original Current -> Original", m.renameUser (indexOfFile (m, "Current.json"), "Original"));
            rec.step ("after saving and renaming the original", a);
            rec.result ("delete the copy", m.deleteUser (indexOfFile (m, "Current copy.json")));
            rec.step ("after deleting the copy (the favourite of the id stays)", a);
            rec.result ("delete Original", m.deleteUser (indexOfFile (m, "Original.json")));
            rec.result ("delete a factory preset", m.deleteUser (0));
            rec.step ("after deleting the original (the favourite goes)", a);

            // ---- 取り込み
            const auto source = elsewhere.getChildFile ("Lead Two.json");
            user.getChildFile ("lead two.json").copyFileTo (source);
            rec.result ("import a file whose id and name are taken", m.importFile (source));
            rec.result ("import it again", m.importFile (source));
            const auto noId = elsewhere.getChildFile ("no id.json");
            noId.replaceWithText (R"({ "schemaVersion": 1, "name": "No Id / here", "category": "Bass", "parameters": { "amp.attack": 41.0 } })");
            rec.result ("import a file without an id", m.importFile (noId));
            const auto broken = elsewhere.getChildFile ("broken.json");
            broken.replaceWithText ("{ \"schemaVersion\": 1, \"name\": \"Broken\" ");
            rec.result ("import a broken file", m.importFile (broken));
            const auto wrongVersion = elsewhere.getChildFile ("future.json");
            wrongVersion.replaceWithText (R"({ "schemaVersion": 99, "name": "Future", "parameters": {} })");
            rec.result ("import an unsupported version", m.importFile (wrongVersion));
            rec.result ("import a missing file", m.importFile (elsewhere.getChildFile ("missing.json")));
            rec.step ("after imports", a);

            // ---- 書き出し
            rec.result ("a: load factory 9", m.load (9));
            const auto exported = elsewhere.getChildFile ("Exported.json");
            rec.result ("export a factory sound to a new file", m.exportCurrent (exported));
            rec.line ("exported <<<\n" + exported.loadFileAsString().replace ("\r", "<CR>") + "\n>>>");
            rec.result ("export onto it without a confirmation", m.exportCurrent (exported));
            rec.result ("export onto it, the dialog asked", m.exportCurrent (exported, true));
            rec.result ("export to the chosen file (extension added)", m.exportToChosenFile (elsewhere.getChildFile ("Chosen")));
            rec.result ("export to the chosen file again (the dialog asked about Chosen, not Chosen.json)", m.exportToChosenFile (elsewhere.getChildFile ("Chosen")));
            rec.result ("export to the chosen existing file", m.exportToChosenFile (elsewhere.getChildFile ("Chosen.json")));
            m.refresh();
            rec.result ("a: load lead two", m.load (indexOfFile (m, "lead two.json")));
            const auto exportedUser = elsewhere.getChildFile ("User sound.json");
            rec.result ("export a user sound", m.exportCurrent (exportedUser));
            rec.line ("exported <<<\n" + exportedUser.loadFileAsString().replace ("\r", "<CR>") + "\n>>>");
            rec.result ("export into a folder that does not exist", m.exportCurrent (elsewhere.getChildFile ("nowhere").getChildFile ("x.json")));

            // ---- 読めない設定ファイル、読めないプリセット
            user.getChildFile ("Garbage.json").replaceWithText ("not json at all");
            user.getChildFile ("Too new.json").replaceWithText (R"({ "schemaVersion": 99, "name": "Too new", "parameters": {} })");
            m.refresh();
            rec.step ("files that are not presets are not listed", a);
            rec.result ("save as Garbage (a file that is not a preset has the name)", saveAs (a, "Garbage"));
            const auto settings = root.getChildFile ("settings.json");
            const auto goodSettings = settings.loadFileAsString();
            settings.replaceWithText ("[ 1, 2 ");
            rec.result ("favourite with unreadable settings", m.setFavourite (factoryId, false));
            rec.result ("performance lock with unreadable settings", m.setPerformanceLock (true));
            rec.step ("unreadable settings are left alone", a);
            settings.replaceWithText (goodSettings);
            m.refresh();

            // ---- フォルダーのロックが取れないとき (注入)
            for (const int error : { ENOTSUP, ENOLCK, EWOULDBLOCK, EIO, EACCES })
            {
                files::fileFaults().reset();
                files::fileFaults().lockWaitMilliseconds = 10;
               #if JUCE_WINDOWS
                // 基準は macOS で採った: 行の見出しと文面の「(error N)」は、macOS の errno の番号。Windows では、意味が同じ
                // システムの値を注入し (TestOs)、記録の中のその番号だけを macOS の番号に読み替える (ほかの文字は、そのまま比べる)
                const auto macErrno = [] (int e) { return e == ENOTSUP ? 45 : e == ENOLCK ? 77 : e == EWOULDBLOCK ? 35 : e == EIO ? 5 : e == EACCES ? 13 : -1; };
                const int native = polybrisk::test::os::nativeError (error);
                expect (native != 0 && macErrno (error) > 0, "errno " + juce::String (error) + " has no value on this system");
                files::fileFaults().lockError = native;
                rec.rewrite = { "(error " + juce::String (native) + ")", "(error " + juce::String (macErrno (error)) + ")" };
                const auto label = "lock errno " + juce::String (macErrno (error)) + ": ";
               #else
                files::fileFaults().lockError = error;
                const auto label = "lock errno " + juce::String (error) + ": ";
               #endif
                rec.result (label + "save as New", saveAs (a, "New"));
                rec.result (label + "save as lead two", saveAs (a, "lead two"));
                rec.result (label + "save current", m.saveCurrent());
                rec.result (label + "rename", m.renameUser (indexOfFile (m, "lead two.json"), "Other"));
                rec.result (label + "delete", m.deleteUser (indexOfFile (m, "lead two.json")));
                rec.result (label + "import", m.importFile (source));
                rec.result (label + "favourite", m.setFavourite (factoryId, false));
                rec.result (label + "performance lock", m.setPerformanceLock (true));
            }

            rec.rewrite = {};
            files::fileFaults().reset();

            // ---- 書き込みの途中の失敗 (注入)
            for (int fault = 0; fault < 4; ++fault)
            {
                files::fileFaults().reset();
                if (fault == 0) files::fileFaults().failWriteAfterBytes = 64;
                if (fault == 1) files::fileFaults().failSync = true;
                if (fault == 2) files::fileFaults().failClose = true;
                if (fault == 3) files::fileFaults().failRename = true;
                const auto label = "write fault " + juce::String (fault) + ": ";
                rec.result (label + "save as New", saveAs (a, "New"));
                rec.result (label + "save current", m.saveCurrent());
                rec.result (label + "rename", m.renameUser (indexOfFile (m, "lead two.json"), "Other"));
                rec.result (label + "import", m.importFile (source));
                rec.result (label + "export", m.exportCurrent (elsewhere.getChildFile ("fault.json")));
                rec.result (label + "favourite", m.setFavourite ("another-id", true));
            }

            files::fileFaults().reset();
            m.refresh();
            rec.step ("the end", a);
        }

        const auto recorded = rec.text();
        const auto writeTo = juce::SystemStats::getEnvironmentVariable ("POLYBRISK_WRITE_PRESET_SCENARIO", {});

        if (writeTo.isNotEmpty())
        {
            expect (juce::File (writeTo).replaceWithText (recorded, false, false, "\n"));
            logMessage ("wrote " + writeTo);
            return;
        }

        const auto expected = polybrisk::test::readFixture ("preset-scenario-0.1.2.txt");
        auto want = juce::StringArray::fromLines (expected);
        const auto got = juce::StringArray::fromLines (recorded);

        // 意図した違いは 1 つだけ: Factory の音色の数 (0.1.2 は 128、0.2.0 で 24 を足して 152。D-098)。
        // User の音色は Factory の後ろに並ぶので、一覧での位置 (index=) も 24 だけ後ろへずれる。
        // 0.1.2 から採った基準のファイルは書き換えず、比べるときにこの 2 つだけを読み替える。
        for (auto& line : want)
        {
            line = line.replace ("  factory: 128 favourites=", "  factory: 152 favourites=");

            const int at = line.indexOf (" index=");
            if (at >= 0)
            {
                const auto rest = line.substring (at + 7);
                const auto digits = rest.initialSectionContainingOnly ("0123456789");
                if (digits.isNotEmpty() && digits.getIntValue() >= 128)
                    line = line.substring (0, at + 7) + juce::String (digits.getIntValue() + 24) + rest.substring (digits.length());
            }
        }

        // x86_64 だけ: 丸めの差として知られている行 (上の differsOnlyByKnownRounding) は、同じとして扱う。
        // arm64 (基準を採ったアーキテクチャー) では、これまでどおり 1 バイトの違いも違い。基準は書き換えない。
        for (int i = 0; i < juce::jmax (want.size(), got.size()); ++i)
            if (want[i] != got[i])
            {
               #if defined (__x86_64__) || defined (_M_X64)     // MSVC の x64 は _M_X64 (同じ理由の、同じ丸めの差)
                if (differsOnlyByKnownRounding (want[i], got[i]))
                    continue;
               #endif
                expect (false, "line " + juce::String (i + 1) + "\n  0.1.2: " + want[i] + "\n  now:   " + got[i]);
                break;
            }

        expectEquals (got.size(), want.size());

        beginTest ("The x86_64 rounding allowance accepts only the known parameter, within one ULP, on a line that is otherwise the same");
        {
            const juce::String base ("    \"fx.drive.output\": 7.15256e-7,<CR>");
            expect (differsOnlyByKnownRounding (base, "    \"fx.drive.output\": 0.0,<CR>"), "the observed difference");
            expect (differsOnlyByKnownRounding (base, "    \"fx.drive.output\": 0.0000019,<CR>"), "inside one ULP (1.9e-6 at 24 dB)");
            expect (! differsOnlyByKnownRounding (base, "    \"fx.drive.output\": 0.00001,<CR>"), "outside one ULP");
            expect (! differsOnlyByKnownRounding (base, "    \"fx.drive.output\": 1.0,<CR>"), "a different value");
            expect (! differsOnlyByKnownRounding (base, "    \"fx.drive.output\": abc,<CR>"), "not a number");
            expect (! differsOnlyByKnownRounding (base, "    \"fx.drive.tone\": 0.0,<CR>"), "another parameter in the place of this one");
            expect (! differsOnlyByKnownRounding ("    \"output.gain\": 7.15256e-7,<CR>", "    \"output.gain\": 0.0,<CR>"), "a parameter that is not in the list");
            expect (! differsOnlyByKnownRounding (base, "    \"fx.drive.output\": 0.0<CR>"), "the comma is missing");
            expect (! differsOnlyByKnownRounding (base, "  \"fx.drive.output\": 0.0,<CR>"), "the indentation differs");
            expect (! differsOnlyByKnownRounding ("current: id=[a]", "current: id=[b]"), "a line of another kind");
        }
    }
};

PresetScenarioTests presetScenarioTests;
} // namespace
