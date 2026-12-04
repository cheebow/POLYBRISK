#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "TestHelpers.h"
#include "state/Parameters.h"
#include "state/PresetSerializer.h"
#include "state/SafeFileFaults.h"

#include <cerrno>
#include <iostream>

namespace
{
namespace ids = polybrisk::params::id;
namespace files = polybrisk::files;
using polybrisk::PresetManager;
using polybrisk::PresetSaveIntent;
using polybrisk::PresetSaveResult;
using polybrisk::test::TempFolder;
using polybrisk::test::folderFingerprint;
using polybrisk::test::stateAsXml;

struct FaultScope
{
    FaultScope()  { files::fileFaults().reset(); }
    ~FaultScope() { files::fileFaults().reset(); }
};

void setValue (PolyBriskAudioProcessor& processor, const char* parameterId, float realValue)
{
    auto* param = processor.getValueTreeState().getParameter (parameterId);
    param->setValueNotifyingHost (param->convertTo0to1 (realValue));
}

float raw (PolyBriskAudioProcessor& processor, const char* parameterId)
{
    return processor.getValueTreeState().getRawParameterValue (parameterId)->load();
}

int indexOfPreset (PresetManager& manager, const juce::String& name)
{
    for (int i = 0; i < manager.getNumPresets(); ++i)
        if (! manager.getEntry (i).info.factory && manager.getEntry (i).info.name == name)
            return i;

    return -1;
}

juce::File userFolder (const TempFolder& root)      { return root.folder.getChildFile ("Presets").getChildFile ("User"); }
juce::File userFile (const TempFolder& root, const juce::String& fileName)      { return userFolder (root).getChildFile (fileName); }

/** ファイルにある音色の Attack (どのインスタンスが書いた版かを見分けるための印)。 */
double attackInFile (const juce::File& file)
{
    juce::var json;
    return juce::JSON::parse (file.loadFileAsString(), json).wasOk() ? static_cast<double> (json["parameters"]["amp.attack"]) : -1.0;
}

juce::String idInFile (const juce::File& file)
{
    juce::var json;
    return juce::JSON::parse (file.loadFileAsString(), json).wasOk() ? json["id"].toString() : juce::String();
}

bool hasTemporaryFiles (const juce::File& folder)
{
    return ! folder.findChildFiles (juce::File::findFiles, true, ".polybrisk-*").isEmpty();
}

PresetSaveResult saveAs (PolyBriskAudioProcessor& processor, const juce::String& name, const PresetSaveIntent& intent = {})
{
    return processor.getPresetManager().saveUser (name, "Test", { "tag" }, "description", intent);
}

/** フォルダーのロックを待ちきれなかった (ほかのプロセスが 3 秒以上持っていた) ときは、利用者と同じように、やり直す。
    サニタイザーの下など、すべてが遅い環境で、複数のプロセスが同時に保存するテストのため。それ以外の失敗は、そのまま返す。 */
template <typename Operation>
auto retryWhileBusy (Operation&& operation)
{
    for (int attempt = 0;; ++attempt)
    {
        auto result = operation();

        if (result.wasOk() || attempt >= 40 || ! result.getErrorMessage().contains ("in use by another POLYBRISK"))
            return result;
    }
}

/** ユーザープリセットの保護: 意図しない上書き・古い一覧からの操作・複数インスタンスの競合 (LEGACY-005)。 */
class PresetGuardTests final : public juce::UnitTest
{
public:
    PresetGuardTests() : juce::UnitTest ("Preset guard", "presetguard") {}

    void runTest() override
    {
        using Status = PresetSaveResult::Status;
        using Why = PresetSaveResult::Why;

        beginTest ("Save As: a new name is saved; the instance's own preset is saved again without a question");
        {
            const FaultScope faults;
            const TempFolder root;
            PolyBriskAudioProcessor a (root.folder);
            setValue (a, ids::ampAttack, 11.0f);

            const auto first = saveAs (a, "Lead");
            expect (first.wasOk());
            expectEquals (first.name, juce::String ("Lead"));
            expect (first.revision.isNotEmpty());
            expectEquals (a.getPresetManager().getLoadedRevision(), first.revision);
            expectWithinAbsoluteError (attackInFile (userFile (root, "Lead.json")), 11.0, 1.0e-6);
            const auto id = idInFile (userFile (root, "Lead.json"));

            setValue (a, ids::ampAttack, 12.0f);
            const auto second = saveAs (a, "Lead");
            expect (second.wasOk());                                // 自分で保存した版の上書き: 確認は要らない
            expect (second.revision != first.revision);
            expectWithinAbsoluteError (attackInFile (userFile (root, "Lead.json")), 12.0, 1.0e-6);
            expectEquals (idInFile (userFile (root, "Lead.json")), id);     // ID は引き継ぐ (お気に入りが外れない)
            expectEquals (userFolder (root).getNumberOfChildFiles (juce::File::findFiles, "*.json"), 1);
            expect (! hasTemporaryFiles (root.folder));
        }

        beginTest ("Save As: a preset this instance has not loaded is replaced only after the user said so, and only in the version shown");
        {
            const FaultScope faults;
            const TempFolder root;
            PolyBriskAudioProcessor a (root.folder), b (root.folder);

            setValue (b, ids::ampAttack, 20.0f);
            expect (saveAs (b, "Lead").wasOk());
            const auto file = userFile (root, "Lead.json");
            const auto id = idInFile (file);
            const auto before = folderFingerprint (root.folder);

            // A は一覧が古いまま (B の保存を知らない) で、同じ名前で保存しようとする
            setValue (a, ids::ampAttack, 30.0f);
            const auto asked = saveAs (a, "Lead");
            expect (asked.status == Status::needsConfirmation);
            expect (asked.why == Why::nameTaken);
            expectEquals (asked.name, juce::String ("Lead"));
            expect (asked.revision.isNotEmpty() && asked.message.contains ("already exists"));
            expectEquals (folderFingerprint (root.folder), before);             // まだ何も書いていない
            expectEquals (a.getMetaState().getPresetInfo().name, juce::String ("Init"));   // いまの音色の名前も変えていない

            // 確認なしで何度押しても同じ
            expect (saveAs (a, "Lead").status == Status::needsConfirmation);
            expectEquals (folderFingerprint (root.folder), before);

            // 確認を取った: その版を置き換える
            const auto confirmed = saveAs (a, "Lead", { asked.revision, true });
            expect (confirmed.wasOk());
            expectWithinAbsoluteError (attackInFile (file), 30.0, 1.0e-6);
            expectEquals (idInFile (file), id);
            expectEquals (a.getMetaState().getPresetInfo().name, juce::String ("Lead"));

            // 以後は自分の版: 確認なしで保存できる
            setValue (a, ids::ampAttack, 31.0f);
            expect (saveAs (a, "Lead").wasOk());
        }

        beginTest ("While the question is open: the preset is changed elsewhere -> the answer no longer applies, nothing is written");
        {
            const FaultScope faults;
            const TempFolder root;
            PolyBriskAudioProcessor a (root.folder), b (root.folder);
            setValue (b, ids::ampAttack, 20.0f);
            expect (saveAs (b, "Lead").wasOk());

            setValue (a, ids::ampAttack, 30.0f);
            const auto asked = saveAs (a, "Lead");
            expect (asked.status == Status::needsConfirmation);

            // A が確認を出しているあいだに、B が同じプリセットを保存し直す
            setValue (b, ids::ampAttack, 21.0f);
            expect (b.getPresetManager().saveCurrent().wasOk());
            const auto before = folderFingerprint (root.folder);

            const auto confirmed = saveAs (a, "Lead", { asked.revision, true });
            expect (confirmed.status == Status::failed);
            expect (confirmed.message.contains ("changed in another POLYBRISK"));
            expectEquals (folderFingerprint (root.folder), before);
            expectWithinAbsoluteError (attackInFile (userFile (root, "Lead.json")), 21.0, 1.0e-6);

            // もう一度保存しようとすると、新しい版についての確認になる
            const auto askedAgain = saveAs (a, "Lead");
            expect (askedAgain.status == Status::needsConfirmation && askedAgain.revision != asked.revision);
        }

        beginTest ("While the question is open: the preset is deleted or renamed elsewhere -> it is not quietly made again");
        {
            const FaultScope faults;
            const TempFolder root;
            PolyBriskAudioProcessor a (root.folder), b (root.folder);
            expect (saveAs (b, "Lead").wasOk());
            expect (saveAs (b, "Other").wasOk());

            const auto asked = saveAs (a, "Lead");
            expect (asked.status == Status::needsConfirmation);

            b.getPresetManager().refresh();
            expect (b.getPresetManager().deleteUser (indexOfPreset (b.getPresetManager(), "Lead")).wasOk());
            const auto before = folderFingerprint (root.folder);

            const auto confirmed = saveAs (a, "Lead", { asked.revision, true });
            expect (confirmed.status == Status::failed);
            expect (confirmed.message.contains ("deleted or renamed"));
            expectEquals (folderFingerprint (root.folder), before);
            expect (! userFile (root, "Lead.json").exists());

            // 改名された場合も同じ
            const auto askedOther = saveAs (a, "Other");
            expect (askedOther.status == Status::needsConfirmation);
            b.getPresetManager().refresh();
            expect (b.getPresetManager().renameUser (indexOfPreset (b.getPresetManager(), "Other"), "Renamed").wasOk());
            const auto afterRename = folderFingerprint (root.folder);
            expect (saveAs (a, "Other", { askedOther.revision, true }).status == Status::failed);
            expectEquals (folderFingerprint (root.folder), afterRename);

            // あらためて保存すれば、新しいプリセットとして保存できる
            expect (saveAs (a, "Lead").wasOk());
            expect (userFile (root, "Lead.json").existsAsFile());
        }

        beginTest ("Save (header): the loaded preset is overwritten without a question; one changed elsewhere is not");
        {
            const FaultScope faults;
            const TempFolder root;
            PolyBriskAudioProcessor a (root.folder), b (root.folder);
            setValue (a, ids::ampAttack, 10.0f);
            expect (saveAs (a, "Pad").wasOk());
            const auto file = userFile (root, "Pad.json");

            // A: 自分の版をそのまま上書き
            setValue (a, ids::ampAttack, 11.0f);
            expect (a.getPresetManager().saveCurrent().wasOk());
            expectWithinAbsoluteError (attackInFile (file), 11.0, 1.0e-6);

            // B が読み込み、A が保存し直し、そのあと B が Save を押す
            b.getPresetManager().refresh();
            expect (b.getPresetManager().load (indexOfPreset (b.getPresetManager(), "Pad")).wasOk());
            setValue (a, ids::ampAttack, 12.0f);
            expect (a.getPresetManager().saveCurrent().wasOk());
            const auto before = folderFingerprint (root.folder);

            setValue (b, ids::ampAttack, 99.0f);
            const auto asked = b.getPresetManager().saveCurrent();
            expect (asked.status == Status::needsConfirmation);
            expect (asked.why == Why::changedElsewhere);
            expectEquals (folderFingerprint (root.folder), before);
            expectWithinAbsoluteError (attackInFile (file), 12.0, 1.0e-6);     // A の版が残っている

            // 確認のあいだに A がさらに保存 -> B の確認は当てはまらない
            setValue (a, ids::ampAttack, 13.0f);
            expect (a.getPresetManager().saveCurrent().wasOk());
            expect (b.getPresetManager().saveCurrent ({ asked.revision, true }).status == Status::failed);
            expectWithinAbsoluteError (attackInFile (file), 13.0, 1.0e-6);

            // 最新の版について確認を取れば、置き換える
            const auto askedAgain = b.getPresetManager().saveCurrent();
            expect (askedAgain.status == Status::needsConfirmation);
            expect (b.getPresetManager().saveCurrent ({ askedAgain.revision, true }).wasOk());
            expectWithinAbsoluteError (attackInFile (file), 99.0, 1.0e-6);

            // Factory と未保存の音色は、これまでどおり上書きできない (Save As を開く)
            PolyBriskAudioProcessor c (root.folder);
            expect (c.getPresetManager().saveCurrent().notAUserPreset);
            c.getPresetManager().load (0);
            expect (c.getPresetManager().saveCurrent().notAUserPreset);
        }

        beginTest ("A sound that came with the project is not the version on disk: Save asks first");
        {
            const FaultScope faults;
            const TempFolder root;
            juce::MemoryBlock project;
            {
                PolyBriskAudioProcessor a (root.folder);
                setValue (a, ids::ampAttack, 10.0f);
                expect (saveAs (a, "Pad").wasOk());
                a.getStateInformation (project);            // プロジェクトを保存

                setValue (a, ids::ampAttack, 50.0f);        // そのあとで、プリセットを作り込んで保存し直す
                expect (a.getPresetManager().saveCurrent().wasOk());
            }

            const auto file = userFile (root, "Pad.json");
            const auto before = folderFingerprint (root.folder);

            // 古いプロジェクトを開く: 音色は Attack 10 の版。ファイルは 50 の版
            PolyBriskAudioProcessor c (root.folder);
            c.setStateInformation (project.getData(), static_cast<int> (project.getSize()));
            expectWithinAbsoluteError (raw (c, ids::ampAttack), 10.0f, 1.0e-4f);
            expect (c.getPresetManager().getLoadedRevision().isEmpty());

            const auto asked = c.getPresetManager().saveCurrent();
            expect (asked.status == Status::needsConfirmation);
            expect (asked.why == Why::cameWithProject);
            expect (asked.message.contains ("came with the project"));
            expectEquals (folderFingerprint (root.folder), before);
            expectWithinAbsoluteError (attackInFile (file), 50.0, 1.0e-6);

            // Save As で同じ名前を選んだ場合も、確認が要る
            expect (saveAs (c, "Pad").status == Status::needsConfirmation);
            expectEquals (folderFingerprint (root.folder), before);

            // 確認して保存したあとは、自分の版になる
            expect (c.getPresetManager().saveCurrent ({ asked.revision, true }).wasOk());
            expectWithinAbsoluteError (attackInFile (file), 10.0, 1.0e-6);
            setValue (c, ids::ampAttack, 15.0f);
            expect (c.getPresetManager().saveCurrent().wasOk());

            // 自分で読み込んだ音色でも、ホストが状態を復元したら、プロジェクト由来として扱う
            PolyBriskAudioProcessor d (root.folder);
            expect (d.getPresetManager().load (indexOfPreset (d.getPresetManager(), "Pad")).wasOk());
            expect (d.getPresetManager().getLoadedRevision().isNotEmpty());
            d.setStateInformation (project.getData(), static_cast<int> (project.getSize()));
            expect (d.getPresetManager().saveCurrent().status == Status::needsConfirmation);

            // 壊れた状態は何も変えない: 読み込んだ版の記録も残る
            PolyBriskAudioProcessor e (root.folder);
            expect (e.getPresetManager().load (indexOfPreset (e.getPresetManager(), "Pad")).wasOk());
            const char garbage[] = "not a state";
            e.setStateInformation (garbage, static_cast<int> (sizeof (garbage)));
            expect (e.getPresetManager().saveCurrent().wasOk());
        }

        beginTest ("Delete acts on the version the user saw: a preset changed or removed since is left alone");
        {
            const FaultScope faults;
            const TempFolder root;
            PolyBriskAudioProcessor a (root.folder), b (root.folder);
            setValue (b, ids::ampAttack, 20.0f);
            expect (saveAs (b, "Lead").wasOk());
            a.getPresetManager().refresh();
            const int index = indexOfPreset (a.getPresetManager(), "Lead");
            const auto shown = a.getPresetManager().getEntry (index).revision;      // 画面が確認を求めたときの版
            expect (index >= 0 && shown.isNotEmpty());

            // A の一覧が古いあいだに、B が保存し直す
            setValue (b, ids::ampAttack, 21.0f);
            expect (b.getPresetManager().saveCurrent().wasOk());
            const auto before = folderFingerprint (root.folder);

            const auto refused = a.getPresetManager().deleteUser (index);
            expect (refused.failed() && refused.getErrorMessage().contains ("changed in another POLYBRISK"));
            expectEquals (folderFingerprint (root.folder), before);

            // 一覧は最新になった。それでも、確認のときに見せた版を渡せば、消さない
            const int refreshed = indexOfPreset (a.getPresetManager(), "Lead");

            if (refreshed < 0)
            {
                expect (false, "the preset is gone although the delete was refused");
                return;
            }

            expect (a.getPresetManager().getEntry (refreshed).revision != shown);
            expect (a.getPresetManager().deleteUser (refreshed, shown).failed());
            expectEquals (folderFingerprint (root.folder), before);

            // いまの版を見たうえでなら、消せる
            expect (a.getPresetManager().deleteUser (refreshed).wasOk());
            expect (! userFile (root, "Lead.json").exists());

            // B の一覧にはまだある: 既に消えている
            const int stale = indexOfPreset (b.getPresetManager(), "Lead");
            expect (stale >= 0);
            const auto gone = b.getPresetManager().deleteUser (stale);
            expect (gone.failed() && gone.getErrorMessage().contains ("already deleted or renamed"));
            expect (indexOfPreset (b.getPresetManager(), "Lead") < 0);      // 一覧は最新になっている
        }

        beginTest ("Deleting a preset removes it from the favourites; other favourites stay");
        {
            const FaultScope faults;
            const TempFolder root;
            PolyBriskAudioProcessor a (root.folder);
            auto& manager = a.getPresetManager();
            expect (saveAs (a, "One").wasOk());
            expect (saveAs (a, "Two").wasOk());
            const auto one = manager.getEntry (indexOfPreset (manager, "One")).info.id;
            const auto two = manager.getEntry (indexOfPreset (manager, "Two")).info.id;
            expect (manager.setFavourite (one, true).wasOk());
            expect (manager.setFavourite (two, true).wasOk());

            expect (manager.deleteUser (indexOfPreset (manager, "One")).wasOk());

            PolyBriskAudioProcessor fresh (root.folder);
            expect (! fresh.getPresetManager().isFavourite (one));
            expect (fresh.getPresetManager().isFavourite (two));
        }

        beginTest ("Rename acts on the version the user saw, and never replaces another preset");
        {
            const FaultScope faults;
            const TempFolder root;
            PolyBriskAudioProcessor a (root.folder), b (root.folder);
            setValue (a, ids::ampAttack, 10.0f);
            expect (saveAs (a, "Lead").wasOk());
            setValue (a, ids::ampAttack, 40.0f);
            expect (saveAs (a, "Bass").wasOk());
            const auto leadId = idInFile (userFile (root, "Lead.json"));

            // 既にある名前へは改名しない
            auto& manager = a.getPresetManager();
            const auto before = folderFingerprint (root.folder);
            expect (manager.renameUser (indexOfPreset (manager, "Lead"), "Bass").failed());
            expectEquals (folderFingerprint (root.folder), before);

            // 古い一覧からは改名しない
            b.getPresetManager().refresh();
            const int staleIndex = indexOfPreset (b.getPresetManager(), "Lead");
            expect (manager.load (indexOfPreset (manager, "Lead")).wasOk());
            setValue (a, ids::ampAttack, 11.0f);
            expect (manager.saveCurrent().wasOk());
            const auto changed = folderFingerprint (root.folder);
            expect (b.getPresetManager().renameUser (staleIndex, "Solo").failed());
            expectEquals (folderFingerprint (root.folder), changed);

            // いまの版を見たうえでの改名: ファイル名が変わり、ID と中身は同じ。読み込んでいるインスタンスは、そのまま保存できる
            expect (manager.renameUser (indexOfPreset (manager, "Lead"), "Solo").wasOk());
            expect (! userFile (root, "Lead.json").exists());
            expectEquals (idInFile (userFile (root, "Solo.json")), leadId);
            expectWithinAbsoluteError (attackInFile (userFile (root, "Solo.json")), 11.0, 1.0e-6);
            expectEquals (a.getMetaState().getPresetInfo().name, juce::String ("Solo"));
            setValue (a, ids::ampAttack, 12.0f);
            expect (manager.saveCurrent().wasOk());
            expectWithinAbsoluteError (attackInFile (userFile (root, "Solo.json")), 12.0, 1.0e-6);
            expectWithinAbsoluteError (attackInFile (userFile (root, "Bass.json")), 40.0, 1.0e-6);
            expect (! hasTemporaryFiles (root.folder));

            // 綴りだけの変更 (大文字小文字を区別しないディスクでは同じファイル): 中身を失わない
            expect (manager.renameUser (indexOfPreset (manager, "Solo"), "SOLO").wasOk());
            expectEquals (userFolder (root).getNumberOfChildFiles (juce::File::findFiles, "*.json"), 2);
            const int renamed = indexOfPreset (manager, "SOLO");
            expect (renamed >= 0);
            expectWithinAbsoluteError (attackInFile (manager.getEntry (renamed).file), 12.0, 1.0e-6);
        }

        beginTest ("Import never replaces a preset: names and ids that are taken get new ones");
        {
            const FaultScope faults;
            const TempFolder root, elsewhere;
            PolyBriskAudioProcessor a (root.folder);
            auto& manager = a.getPresetManager();
            setValue (a, ids::ampAttack, 10.0f);
            expect (saveAs (a, "Lead").wasOk());
            const auto existing = userFile (root, "Lead.json").loadFileAsString();

            // 同じ名前・同じ ID のファイルを、中身を変えて取り込む
            const auto source = elsewhere.folder.getChildFile ("Lead.json");
            source.replaceWithText (existing.replace ("\"amp.attack\": 10.0", "\"amp.attack\": 77.0"));
            expectWithinAbsoluteError (attackInFile (source), 77.0, 1.0e-6);

            expect (manager.importFile (source).wasOk());
            expect (manager.importFile (source).wasOk());       // 二度目も、何も置き換えない

            expectEquals (userFile (root, "Lead.json").loadFileAsString(), existing);
            expectEquals (userFolder (root).getNumberOfChildFiles (juce::File::findFiles, "*.json"), 3);

            juce::StringArray seenIds;
            for (int i = 0; i < manager.getNumPresets(); ++i)
                if (! manager.getEntry (i).info.factory)
                {
                    expect (! seenIds.contains (manager.getEntry (i).info.id));
                    seenIds.add (manager.getEntry (i).info.id);
                }

            expectEquals (seenIds.size(), 3);
            expect (source.loadFileAsString().contains ("77.0"));       // 取り込み元には触れない

            // 取り込みが名前を決めてから書き終えるまでのあいだに、ロックを取らないプログラムが同じ名前のファイルを作った場合:
            // それも置き換えず、次の名前にする
            int calls = 0;
            juce::File intruder;
            files::fileFaults().beforePublish = [&] (const juce::File& target)
            {
                if (++calls == 1)
                {
                    intruder = target;
                    target.replaceWithText ("{ \"not\": \"a preset\" }");
                }
            };
            expect (manager.importFile (source).wasOk());
            files::fileFaults().beforePublish = nullptr;
            expect (calls == 2 && intruder.existsAsFile());
            expectEquals (intruder.loadFileAsString(), juce::String ("{ \"not\": \"a preset\" }"));
            expectEquals (userFile (root, "Lead.json").loadFileAsString(), existing);
            expectEquals (userFolder (root).getNumberOfChildFiles (juce::File::findFiles, "*.json"), 5);
            expect (! hasTemporaryFiles (root.folder));
        }

        beginTest ("Size limit: what would not be read back is not written, and what is too large is not read");
        {
            const FaultScope faults;
            const TempFolder root, elsewhere;
            PolyBriskAudioProcessor a (root.folder);
            auto& manager = a.getPresetManager();
            expect (saveAs (a, "Small").wasOk());
            const auto json = userFile (root, "Small.json").loadFileAsString().replace ("\"name\": \"Small\"", "\"name\": \"Padded\"");
            const auto size = static_cast<int> (json.getNumBytesAsUTF8());
            const auto limit = static_cast<int> (polybrisk::preset::maxFileBytes);

            // ちょうど上限: 読める・取り込める・一覧に出る
            const auto atLimit = elsewhere.folder.getChildFile ("at-limit.json");
            atLimit.replaceWithText (json + juce::String::repeatedString (" ", limit - size));
            expectEquals (static_cast<int> (atLimit.getSize()), limit);
            expect (manager.importFile (atLimit).wasOk());
            expect (indexOfPreset (manager, "Padded") >= 0);

            // 1 バイト超過: 取り込まない。何も書かない
            const auto before = folderFingerprint (root.folder);
            const auto overLimit = elsewhere.folder.getChildFile ("over-limit.json");
            overLimit.replaceWithText (json + juce::String::repeatedString (" ", limit - size + 1));
            expect (manager.importFile (overLimit).failed());
            expectEquals (folderFingerprint (root.folder), before);

            // フォルダーに置かれた大きすぎるファイルは一覧に出ない。その名前で保存しても、置き換えずに別のファイルにする
            const auto huge = userFile (root, "Huge.json");
            huge.replaceWithText (json.replace ("\"name\": \"Padded\"", "\"name\": \"Huge\"") + juce::String::repeatedString (" ", limit));
            const auto hugeSize = huge.getSize();
            manager.refresh();
            expect (indexOfPreset (manager, "Huge") < 0);
            expect (saveAs (a, "Huge").wasOk());
            expectEquals (huge.getSize(), hugeSize);
            expect (userFile (root, "Huge (2).json").existsAsFile());
        }

        beginTest ("Without the folder lock nothing is changed: save, overwrite, delete, rename, import, favourites, Performance Lock");
        {
            const TempFolder root, elsewhere;
            PolyBriskAudioProcessor a (root.folder);
            auto& manager = a.getPresetManager();

            {
                const FaultScope faults;
                expect (saveAs (a, "Lead").wasOk());
                expect (manager.setFavourite (manager.getEntry (indexOfPreset (manager, "Lead")).info.id, true).wasOk());
            }

            const auto source = elsewhere.folder.getChildFile ("Import.json");
            source.replaceWithText (userFile (root, "Lead.json").loadFileAsString().replace ("\"name\": \"Lead\"", "\"name\": \"Import\""));
            const auto before = folderFingerprint (root.folder);
            const auto leadId = manager.getEntry (indexOfPreset (manager, "Lead")).info.id;

            for (const int error : { ENOTSUP, EOPNOTSUPP, ENOLCK, EWOULDBLOCK, EIO })
            {
                const FaultScope faults;
                files::fileFaults().lockWaitMilliseconds = 10;
                files::fileFaults().lockError = error;
                const auto label = "errno " + juce::String (error);
                setValue (a, ids::ampAttack, 55.0f);

                expect (saveAs (a, "New One").status == Status::failed, label);
                expect (saveAs (a, "Lead").status == Status::failed, label);
                expect (manager.saveCurrent().status == Status::failed, label);
                expect (manager.deleteUser (indexOfPreset (manager, "Lead")).failed(), label);
                expect (manager.renameUser (indexOfPreset (manager, "Lead"), "Renamed").failed(), label);
                expect (manager.importFile (source).failed(), label);
                expect (manager.setFavourite (leadId, false).failed(), label);
                expect (manager.setFavourite ("some-other-id", true).failed(), label);
                expect (manager.setPerformanceLock (true).failed(), label);

                expectEquals (folderFingerprint (root.folder), before, label);
                expect (manager.isFavourite (leadId), label);                   // 画面の表示も、ディスクにある設定のまま
                expect (! manager.getPerformanceLock(), label);
                expect (saveAs (a, "Lead").message.contains ("nothing was changed"), label);
            }

            const FaultScope faults;
            expect (manager.saveCurrent().wasOk());     // ロックが取れれば、保存できる
        }

        beginTest ("A write that fails half-way leaves the preset as it was");
        {
            const TempFolder root, elsewhere;
            PolyBriskAudioProcessor a (root.folder);
            auto& manager = a.getPresetManager();
            {
                const FaultScope faults;
                setValue (a, ids::ampAttack, 10.0f);
                expect (saveAs (a, "Lead").wasOk());
                expect (manager.setFavourite ("a-favourite", true).wasOk());
            }

            const auto source = elsewhere.folder.getChildFile ("Import.json");
            source.replaceWithText (userFile (root, "Lead.json").loadFileAsString().replace ("\"name\": \"Lead\"", "\"name\": \"Import\""));
            const auto before = folderFingerprint (root.folder);

            for (int fault = 0; fault < 4; ++fault)
            {
                const FaultScope faults;
                if (fault == 0) files::fileFaults().failWriteAfterBytes = 64;
                if (fault == 1) files::fileFaults().failSync = true;
                if (fault == 2) files::fileFaults().failClose = true;
                if (fault == 3) files::fileFaults().failRename = true;
                const auto label = "fault " + juce::String (fault);

                setValue (a, ids::ampAttack, 66.0f);
                a.getMetaState().setDirty (true);
                expect (manager.saveCurrent().status == Status::failed, label);
                expect (saveAs (a, "Lead").status == Status::failed, label);
                expect (saveAs (a, "Brand New").status == Status::failed, label);
                expect (manager.renameUser (indexOfPreset (manager, "Lead"), "Renamed").failed(), label);
                expect (manager.importFile (source).failed(), label);
                expect (manager.setFavourite ("another", true).failed(), label);
                expect (manager.exportCurrent (elsewhere.folder.getChildFile ("export.json")).failed(), label);

                expectEquals (folderFingerprint (root.folder), before, label);
                expect (! elsewhere.folder.getChildFile ("export.json").exists(), label);
                expect (a.getMetaState().isDirty(), label);                     // 保存できていないので、未保存の印は残る
                expect (manager.isFavourite ("a-favourite") && ! manager.isFavourite ("another"), label);
            }

            const FaultScope faults;
            expect (manager.saveCurrent().wasOk());
            expectWithinAbsoluteError (attackInFile (userFile (root, "Lead.json")), 66.0, 1.0e-6);
            expect (! hasTemporaryFiles (root.folder) && ! hasTemporaryFiles (elsewhere.folder));
        }

        beginTest ("An unreadable settings file is not overwritten (the favourites in it would be lost)");
        {
            const FaultScope faults;
            const TempFolder root;
            const auto settings = root.folder.getChildFile ("settings.json");
            settings.replaceWithText ("{ \"favourites\": [ \"a\", \"b\" ");      // 途中で切れている

            PolyBriskAudioProcessor a (root.folder);
            const auto before = settings.loadFileAsString();
            expect (a.getPresetManager().setFavourite ("c", true).failed());
            expect (a.getPresetManager().setPerformanceLock (true).failed());
            expectEquals (settings.loadFileAsString(), before);

            // 数値があふれる設定ファイルも、読まずに断る
            settings.replaceWithText ("{ \"favourites\": [], \"performanceLock\": false, \"x\": 1e99999999999 }");
            expect (a.getPresetManager().setFavourite ("c", true).failed());
        }

        beginTest ("Export replaces a file only when the dialog asked about that very file, and only if it is still that file");
        {
            const FaultScope faults;
            const TempFolder root, desktop;
            PolyBriskAudioProcessor a (root.folder);
            auto& manager = a.getPresetManager();
            manager.load (0);
            const auto target = desktop.folder.getChildFile ("Anthem Saw.json");

            expect (manager.exportCurrent (target).wasOk());
            polybrisk::PresetInfo info;
            expect (polybrisk::preset::parseInfo (target.loadFileAsString(), info).wasOk());
            expectEquals (info.name, juce::String ("Anthem Saw"));
            const auto exported = target.loadFileAsString();

            // 拡張子を補った結果、既にあるファイルの名前になった (ダイアログは、そのファイルについては確認していない)
            manager.load (1);
            const auto refused = manager.exportCurrent (target, false);
            expect (refused.failed() && refused.getErrorMessage().contains ("already exists"));
            expectEquals (target.loadFileAsString(), exported);

            // ダイアログが確認した、そのファイル: 置き換える
            expect (manager.exportCurrent (target, true).wasOk());
            expect (target.loadFileAsString() != exported);
            expect (polybrisk::preset::parseInfo (target.loadFileAsString(), info).wasOk() && info.name == manager.getEntry (1).info.name);
            expect (! hasTemporaryFiles (desktop.folder));

            // ユーザーのプリセットフォルダーには何も作らない (書き出しはフォルダーの外)
            expect (! userFolder (root).exists());
        }

        beginTest ("Export: the file the dialog asked about is decided by the exact spelling of its name (P-1)");
        {
            const FaultScope faults;
            const TempFolder root, desktop;
            PolyBriskAudioProcessor a (root.folder);
            auto& manager = a.getPresetManager();
            manager.load (0);
            const auto lower = desktop.folder.getChildFile ("foo.json");

            // ダイアログが返した名前のとおり (拡張子あり): 新しく作り、同じ名前をもう一度選べば置き換える
            expect (manager.exportToChosenFile (lower).wasOk());
            const auto first = lower.loadFileAsString();
            manager.load (1);
            expect (manager.exportToChosenFile (lower).wasOk());
            const auto second = lower.loadFileAsString();
            expect (second != first);

            // 拡張子を補って、既にあるファイルの名前になった: 置き換えない
            manager.load (2);
            const auto refused = manager.exportToChosenFile (desktop.folder.getChildFile ("foo"));
            expect (refused.failed() && refused.getErrorMessage().contains ("already exists"));
            expectEquals (lower.loadFileAsString(), second);

            // 拡張子の大文字小文字だけが違う名前
            const auto upper = desktop.folder.getChildFile ("foo.JSON");
            const bool caseSensitive = ! upper.existsAsFile();

            if (caseSensitive)
            {
                // 大文字小文字を区別するディスク: foo.JSON はない (ダイアログは何も尋ねていない)。foo.json は別のファイルなので、置き換えない
                const auto result = manager.exportToChosenFile (upper);
                expect (result.failed() && result.getErrorMessage().contains ("already exists"));
                expectEquals (lower.loadFileAsString(), second);
                expect (! upper.existsAsFile());

                // foo.JSON が別のファイルとしてある場合: ダイアログが尋ねたのは foo.JSON。foo.json も foo.JSON も変えない
                upper.replaceWithText ("another file");
                const auto other = manager.exportToChosenFile (upper);
                expect (other.failed());
                expectEquals (lower.loadFileAsString(), second);
                expectEquals (upper.loadFileAsString(), juce::String ("another file"));
            }
            else
            {
                // 区別しないディスク: foo.JSON と foo.json は同じ 1 つのファイル。ダイアログは、そのファイルについて尋ねている
                logMessage ("NOTE: this volume is not case-sensitive; the case-sensitive half of this test did not run here.");
                expect (manager.exportToChosenFile (upper).wasOk());
                expect (lower.loadFileAsString() != second);
            }

            expect (! hasTemporaryFiles (desktop.folder));
        }

        beginTest ("A sound that replaced the current one while a preset was being written is not taken for the saved preset (P-5)");
        {
            const FaultScope faults;
            const TempFolder root;
            PolyBriskAudioProcessor a (root.folder), source (root.folder);
            source.getPresetManager().load (40);
            juce::MemoryBlock project;
            source.getStateInformation (project);
            const auto projectName = source.getMetaState().getPresetInfo().name;

            setValue (a, ids::ampAttack, 33.0f);

            // ファイルを書き終えて名前を与える直前に、ホストが状態を復元する (実際には別スレッドから。ここでは同じスレッドで起こす)
            bool restored = false;
            files::fileFaults().beforePublish = [&] (const juce::File&)
            {
                if (! std::exchange (restored, true))
                    a.setStateInformation (project.getData(), static_cast<int> (project.getSize()));
            };

            const auto saved = saveAs (a, "Mine");
            files::fileFaults().beforePublish = nullptr;
            expect (restored && saved.wasOk());

            // 保存されたのは、保存を始めたときの音色
            expectWithinAbsoluteError (attackInFile (userFile (root, "Mine.json")), 33.0, 1.0e-6);

            // いまの音色は、プロジェクトの音色のまま: 名前も「読み込んだ版」も、保存したファイルのものにならない
            expectEquals (a.getMetaState().getPresetInfo().name, projectName);
            expect (a.getPresetManager().getLoadedRevision().isEmpty());

            // だから、同じ名前へもう一度保存するには確認が要る (確認なしで、プロジェクトの音色に置き換わらない)
            const auto again = saveAs (a, "Mine");
            expect (again.needsConfirmation());
            expectWithinAbsoluteError (attackInFile (userFile (root, "Mine.json")), 33.0, 1.0e-6);
        }

        beginTest ("Names that only look alike are different presets: nothing is overwritten (D-068 stays)");
        {
            const FaultScope faults;
            const TempFolder root;
            PolyBriskAudioProcessor a (root.folder), b (root.folder);
            setValue (b, ids::ampAttack, 20.0f);
            expect (saveAs (b, "Lead").wasOk());
            const auto original = userFile (root, "Lead.json").loadFileAsString();

            setValue (a, ids::ampAttack, 30.0f);
            expect (saveAs (a, "lead").wasOk());            // 大文字小文字だけが違う: 確認は要らず、別のファイルになる
            expect (saveAs (a, "Le/ad").wasOk());           // ファイル名にすると同じになる名前
            expectEquals (userFile (root, "Lead.json").loadFileAsString(), original);
            expectEquals (userFolder (root).getNumberOfChildFiles (juce::File::findFiles, "*.json"), 3);
        }

        beginTest ("Several processes saving at once: every preset arrives whole, none is lost, no temporary files stay");
        {
            const FaultScope faults;
            const TempFolder root;
            juce::ChildProcess one, two;
            const int count = 12;

            if (! polybrisk::test::startPresetWorker (one, { "save", root.folder.getFullPathName(), "One", juce::String (count) })
                || ! polybrisk::test::startPresetWorker (two, { "save", root.folder.getFullPathName(), "Two", juce::String (count) }))
            {
                expect (false, "could not start the worker processes");
                return;
            }

            // 同じプロセスの中の 2 つのインスタンスも、同時に保存する
            PolyBriskAudioProcessor a (root.folder), b (root.folder);
            for (int i = 0; i < count; ++i)
            {
                expect (retryWhileBusy ([&] { return saveAs (a, "Here A " + juce::String (i)); }).wasOk());
                expect (retryWhileBusy ([&] { return saveAs (b, "Here B " + juce::String (i)); }).wasOk());
                expect (retryWhileBusy ([&] { return a.getPresetManager().setFavourite ("fav-a-" + juce::String (i), true); }).wasOk());
            }

            expect (one.waitForProcessToFinish (120000) && two.waitForProcessToFinish (120000));
            expectEquals (static_cast<int> (one.getExitCode()), 0);
            expectEquals (static_cast<int> (two.getExitCode()), 0);

            PolyBriskAudioProcessor check (root.folder);
            auto& manager = check.getPresetManager();
            expectEquals (manager.getNumPresets() - manager.getNumFactoryPresets(), count * 4);
            expectEquals (userFolder (root).getNumberOfChildFiles (juce::File::findFiles, "*.json"), count * 4);

            for (const char* prefix : { "One ", "Two ", "Here A ", "Here B " })
                for (int i = 0; i < count; ++i)
                    expect (indexOfPreset (manager, juce::String (prefix) + juce::String (i)) >= 0, juce::String (prefix) + juce::String (i));

            // お気に入りは、どのプロセスが足したものも残っている
            for (int i = 0; i < count; ++i)
            {
                expect (manager.isFavourite ("fav-a-" + juce::String (i)));
                expect (manager.isFavourite ("fav-One-" + juce::String (i)));
                expect (manager.isFavourite ("fav-Two-" + juce::String (i)));
            }

            expect (! hasTemporaryFiles (root.folder));
        }

        beginTest ("Several processes overwriting one preset: each save is of a version the saver has seen");
        {
            const FaultScope faults;
            const TempFolder root;
            {
                PolyBriskAudioProcessor a (root.folder);
                setValue (a, ids::ampAttack, 1.0f);
                expect (saveAs (a, "Shared").wasOk());
            }

            juce::ChildProcess one, two;
            const int count = 15;

            if (! polybrisk::test::startPresetWorker (one, { "overwrite", root.folder.getFullPathName(), "Shared", juce::String (count) })
                || ! polybrisk::test::startPresetWorker (two, { "overwrite", root.folder.getFullPathName(), "Shared", juce::String (count) }))
            {
                expect (false, "could not start the worker processes");
                return;
            }

            expect (one.waitForProcessToFinish (120000) && two.waitForProcessToFinish (120000));

            // ワーカーは「読み込む → Attack を 1 増やす → 保存する」を count 回成功させる。保存が断られたら読み直してやり直す。
            // 見ていない版を置き換えた保存が 1 つもなければ、増分は 1 つも失われない
            expectEquals (static_cast<int> (one.getExitCode()), 0);
            expectEquals (static_cast<int> (two.getExitCode()), 0);
            expectWithinAbsoluteError (attackInFile (userFile (root, "Shared.json")), 1.0 + 2.0 * count, 1.0e-6);
            expectEquals (userFolder (root).getNumberOfChildFiles (juce::File::findFiles, "*.json"), 1);
            expect (! hasTemporaryFiles (root.folder));
        }
    }
};

PresetGuardTests presetGuardTests;

// ---------------------------------------------------------------------------
// 画面の操作として: 確認の 2 回押し (Save As の Replace、ヘッダーの Save、Delete)
// ---------------------------------------------------------------------------
template <typename ComponentType, typename Predicate>
ComponentType* findComponent (juce::Component& root, Predicate&& matches)
{
    for (auto* child : root.getChildren())
    {
        if (auto* typed = dynamic_cast<ComponentType*> (child); typed != nullptr && matches (*typed))
            return typed;

        if (auto* found = findComponent<ComponentType> (*child, matches))
            return found;
    }

    return nullptr;
}

juce::TextButton* findButton (juce::Component& root, const juce::String& text)
{
    return findComponent<juce::TextButton> (root, [&text] (const juce::TextButton& b) { return b.getButtonText() == text; });
}

bool labelShows (juce::Component& root, const juce::String& fragment)
{
    return findComponent<juce::Label> (root, [&fragment] (const juce::Label& l) { return l.getText().contains (fragment); }) != nullptr;
}

void press (juce::TextButton* button)
{
    if (button != nullptr && button->onClick != nullptr)
        button->onClick();
}

/** 入力欄に文字を入れる。変更の通知は、メッセージループが配るのと同じものを、ここで直接呼ぶ (テストはループを回さない)。 */
void typeText (juce::TextEditor& editor, const juce::String& text)
{
    editor.setText (text, false);

    if (editor.onTextChange != nullptr)
        editor.onTextChange();
}

bool hasDirectChildButton (juce::Component& parent, const juce::String& text)
{
    for (auto* child : parent.getChildren())
        if (auto* button = dynamic_cast<juce::TextButton*> (child); button != nullptr && button->getButtonText() == text)
            return true;

    return false;
}

class PresetConfirmUiTests final : public juce::UnitTest
{
public:
    PresetConfirmUiTests() : juce::UnitTest ("Preset confirmation UI", "presetguard") {}

    void runTest() override
    {
        beginTest ("Save As: the first press on a taken name only arms Replace; the second replaces; a new name or Cancel disarms");
        {
            const FaultScope faults;
            const TempFolder root;
            PolyBriskAudioProcessor a (root.folder), b (root.folder);
            setValue (b, ids::ampAttack, 20.0f);
            expect (saveAs (b, "Lead").wasOk());
            const auto file = userFile (root, "Lead.json");
            const auto original = file.loadFileAsString();

            setValue (a, ids::ampAttack, 30.0f);
            PolyBriskAudioProcessorEditor editor (a);
            editor.showBrowser (true);
            press (findButton (editor, "Save As..."));

            auto* cancel = findButton (editor, "Cancel");
            expect (cancel != nullptr);

            if (cancel == nullptr)
                return;

            // Save As のパネル: 最初の入力欄が名前、"Save" が確定のボタン
            auto& panel = *cancel->getParentComponent();
            auto* name = findComponent<juce::TextEditor> (panel, [] (const juce::TextEditor&) { return true; });
            auto* confirm = findButton (panel, "Save");
            expect (name != nullptr && confirm != nullptr);

            if (name == nullptr || confirm == nullptr)
                return;

            expect (name->onTextChange != nullptr);                                 // 名前を変えたら確認を取り消す配線がある
            typeText (*name, "Lead");
            press (confirm);
            expectEquals (confirm->getButtonText(), juce::String ("Replace"));     // 確認待ち
            expect (labelShows (editor, "already exists"));
            expectEquals (file.loadFileAsString(), original);                       // まだ何も書いていない

            // 名前を変えると、確認は取り消される。元の名前に戻しても、もう一度確認からになる
            typeText (*name, "Lead 2");
            expectEquals (confirm->getButtonText(), juce::String ("Save"));
            typeText (*name, "Lead");
            press (confirm);
            expectEquals (confirm->getButtonText(), juce::String ("Replace"));
            expectEquals (file.loadFileAsString(), original);

            // Cancel でも取り消される
            press (cancel);
            press (findButton (editor, "Save As..."));
            expectEquals (confirm->getButtonText(), juce::String ("Save"));
            typeText (*name, "Lead");
            press (confirm);
            expectEquals (confirm->getButtonText(), juce::String ("Replace"));
            expectEquals (file.loadFileAsString(), original);

            // 確認のあいだに、別のインスタンスが保存し直した: Replace を押しても置き換えない
            setValue (b, ids::ampAttack, 21.0f);
            expect (b.getPresetManager().saveCurrent().wasOk());
            const auto changed = file.loadFileAsString();
            press (confirm);
            expectEquals (file.loadFileAsString(), changed);
            expect (labelShows (editor, "changed in another POLYBRISK"));
            expectEquals (confirm->getButtonText(), juce::String ("Save"));

            // あらためて 2 回押すと、置き換える
            press (confirm);
            expectEquals (confirm->getButtonText(), juce::String ("Replace"));
            press (confirm);
            expectWithinAbsoluteError (attackInFile (file), 30.0, 1.0e-6);
            expect (labelShows (editor, "Saved to User presets."));
        }

        beginTest ("Header Save on a sound that came with the project: the first press only asks; the second saves");
        {
            const FaultScope faults;
            const TempFolder root;
            juce::MemoryBlock project;
            {
                PolyBriskAudioProcessor b (root.folder);
                setValue (b, ids::ampAttack, 10.0f);
                expect (saveAs (b, "Pad").wasOk());
                b.getStateInformation (project);
                setValue (b, ids::ampAttack, 50.0f);
                expect (b.getPresetManager().saveCurrent().wasOk());
            }

            const auto file = userFile (root, "Pad.json");
            PolyBriskAudioProcessor a (root.folder);
            a.setStateInformation (project.getData(), static_cast<int> (project.getSize()));
            PolyBriskAudioProcessorEditor editor (a);

            // ヘッダーの Save (Save As のパネルの外にある "Save")
            auto* headerSave = findComponent<juce::TextButton> (editor, [] (const juce::TextButton& b)
            {
                return b.getButtonText() == "Save" && ! hasDirectChildButton (*b.getParentComponent(), "Cancel");
            });

            expect (headerSave != nullptr);
            press (headerSave);
            expectWithinAbsoluteError (attackInFile (file), 50.0, 1.0e-6);      // 保存していない
            expect (labelShows (editor, "came with the project"));

            press (headerSave);
            expectWithinAbsoluteError (attackInFile (file), 10.0, 1.0e-6);      // 2 回目で保存

            // 以後は自分の版: 1 回で保存できる
            setValue (a, ids::ampAttack, 12.0f);
            press (headerSave);
            expectWithinAbsoluteError (attackInFile (file), 12.0, 1.0e-6);

            // 確認待ちのあいだに音色を切り替えたら、確認は引き継がれない
            a.setStateInformation (project.getData(), static_cast<int> (project.getSize()));
            press (headerSave);
            expectWithinAbsoluteError (attackInFile (file), 12.0, 1.0e-6);
            a.getPresetManager().load (0);
            press (headerSave);                                                  // Factory: Save As が開くだけ
            expectWithinAbsoluteError (attackInFile (file), 12.0, 1.0e-6);
        }

        beginTest ("Delete: the second press deletes only the version that was shown at the first");
        {
            const FaultScope faults;
            const TempFolder root;
            PolyBriskAudioProcessor a (root.folder), b (root.folder);
            setValue (b, ids::ampAttack, 20.0f);
            expect (saveAs (b, "Lead").wasOk());
            const auto file = userFile (root, "Lead.json");

            a.getPresetManager().refresh();
            expect (a.getPresetManager().load (indexOfPreset (a.getPresetManager(), "Lead")).wasOk());
            PolyBriskAudioProcessorEditor editor (a);
            editor.showBrowser (true);

            auto* remove = findButton (editor, "Delete");
            expect (remove != nullptr);
            press (remove);
            expectEquals (remove->getButtonText(), juce::String ("Click again to delete"));
            expect (file.existsAsFile());

            // 確認のあいだに、別のインスタンスが保存し直す。こちらの一覧も、その版に更新される (確認待ちは続く)
            setValue (b, ids::ampAttack, 21.0f);
            expect (b.getPresetManager().saveCurrent().wasOk());
            a.getPresetManager().refresh();
            expectEquals (remove->getButtonText(), juce::String ("Click again to delete"));
            press (remove);
            expect (file.existsAsFile());                                       // 確認のときに見せた版ではないので、消さない
            expectWithinAbsoluteError (attackInFile (file), 21.0, 1.0e-6);
            expect (labelShows (editor, "was not deleted"));

            // いまの版を見たうえで、もう一度 2 回押せば消える
            press (remove);
            expect (file.existsAsFile());
            press (remove);
            expect (! file.exists());
        }
    }
};

PresetConfirmUiTests presetConfirmUiTests;
} // namespace

// ---------------------------------------------------------------------------
// 別プロセスとして起動されたときの処理 (TestMain の --preset-worker)
// ---------------------------------------------------------------------------
int polybrisk::test::runPresetWorker (const juce::StringArray& arguments)
{
    const auto mode = arguments[0];
    const juce::File root (arguments[1]);

    if (mode == "hold-lock")
    {
        const files::FolderLock lock (root, "The folder");

        if (! lock.held)
            return 1;

        juce::File (arguments[3]).create();       // ロックを取った印
        juce::Thread::sleep (arguments[2].getIntValue());
        return 0;
    }

    if (mode == "save")
    {
        PolyBriskAudioProcessor processor (root);
        const auto prefix = arguments[2];

        for (int i = 0; i < arguments[3].getIntValue(); ++i)
        {
            if (! retryWhileBusy ([&] { return saveAs (processor, prefix + " " + juce::String (i)); }).wasOk())
                return 2;

            if (retryWhileBusy ([&] { return processor.getPresetManager().setFavourite ("fav-" + prefix + "-" + juce::String (i), true); }).failed())
                return 3;
        }

        return 0;
    }

    if (mode == "overwrite")
    {
        PolyBriskAudioProcessor processor (root);
        auto& manager = processor.getPresetManager();
        int done = 0;

        for (int attempt = 0; attempt < 5000 && done < arguments[3].getIntValue(); ++attempt)
        {
            manager.refresh();
            const int index = indexOfPreset (manager, arguments[2]);

            if (index < 0 || manager.load (index).failed())
                return 2;

            setValue (processor, ids::ampAttack, raw (processor, ids::ampAttack) + 1.0f);

            // 読み込んだあとに相手が保存していたら、確認が要ると言われる (保存されない)。そのときは読み直す
            const auto result = manager.saveCurrent();

            if (result.wasOk())
                ++done;
            else if (! result.needsConfirmation() && ! result.getErrorMessage().contains ("in use by another POLYBRISK"))
                return 3;
        }

        return done == arguments[3].getIntValue() ? 0 : 4;
    }

    return 64;
}
