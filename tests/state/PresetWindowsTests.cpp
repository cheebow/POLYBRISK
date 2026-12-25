#include "PluginProcessor.h"
#include "TestHelpers.h"
#include "TestOs.h"
#include "state/Parameters.h"
#include "state/PresetManager.h"
#include "state/SafeFile.h"

/** ユーザープリセットのファイルの扱いのうち、Windows で確かめておくこと (M11.1-4b)。
    前半 (Unicode の名前とパス) はどの OS でも実行する。後半 (#if JUCE_WINDOWS) は Windows だけにあるもの:
    既定の保存先、使えない名前、読み取り専用の属性、ほかのソフトが開いているファイル。
    どれも一時フォルダーの中で行う (利用者の実際のプリセットは読みも書きもしない)。 */
namespace
{
namespace ids = polybrisk::params::id;
namespace files = polybrisk::files;
namespace os = polybrisk::test::os;
using polybrisk::PresetManager;
using polybrisk::test::TempFolder;

juce::String text (const char* utf8)    { return juce::String::fromUTF8 (utf8); }

void setParam (PolyBriskAudioProcessor& processor, const char* parameterId, float realValue)
{
    auto* param = processor.getValueTreeState().getParameter (parameterId);
    param->setValueNotifyingHost (param->convertTo0to1 (realValue));
}

float getParam (PolyBriskAudioProcessor& processor, const char* parameterId)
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

/** フォルダーにあるファイルの名前 (綴りのまま。大文字小文字を区別して比べるため)。 */
juce::StringArray namesIn (const juce::File& folder, const juce::String& pattern = "*")
{
    juce::StringArray names;

    for (const auto& f : folder.findChildFiles (juce::File::findFiles, false, pattern))
        names.add (f.getFileName());

    names.sort (false);
    return names;
}

bool hasTemporaryFiles (const juce::File& folder)
{
    return ! folder.findChildFiles (juce::File::findFiles, true, ".polybrisk-*").isEmpty();
}

class PresetWindowsTests final : public juce::UnitTest
{
public:
    PresetWindowsTests() : juce::UnitTest ("User presets: Unicode names and Windows files", "files") {}

    void runTest() override
    {
        beginTest ("Japanese, spaces and other Unicode in the folder and in the names: save, list, reload, overwrite, rename, export, import");
        {
            const TempFolder temp;
            const auto root = temp.folder.getChildFile (text ("プリセット 置き場 ♪ é"));
            expect (root.createDirectory().wasOk());
            const auto name = text ("明るい パッド ♪ Ünï");
            const auto renamed = text ("改名した 音色 （全角）");

            {
                PolyBriskAudioProcessor processor (root);
                auto& manager = processor.getPresetManager();
                const int factory = manager.getNumFactoryPresets();

                expect (manager.load (0).wasOk());
                setParam (processor, ids::filterCutoff, 2345.0f);
                const auto saved = manager.saveUser (name, "Pad / Strings", { text ("和風") }, text ("説明の文"));
                expect (saved.wasOk(), saved.message);
                expectEquals (manager.getNumPresets(), factory + 1);
                expect (manager.getUserPresetFolder().getChildFile (name + ".json").existsAsFile());
                expect (indexOfPreset (manager, name) >= 0);

                // 別の音色にしてから読み直すと、保存した内容に戻る
                expect (manager.load (3).wasOk());
                expect (manager.load (indexOfPreset (manager, name)).wasOk());
                expectWithinAbsoluteError (getParam (processor, ids::filterCutoff), 2345.0f, 0.5f);
                expectEquals (processor.getMetaState().getPresetInfo().name, name);
                expectEquals (processor.getMetaState().getPresetInfo().description, text ("説明の文"));
                expect (processor.getMetaState().getPresetInfo().tags.contains (text ("和風")));

                // 上書き (Save)。件数は増えない
                setParam (processor, ids::filterCutoff, 3456.0f);
                const auto again = manager.saveCurrent();
                expect (again.wasOk(), again.message);
                expectEquals (manager.getNumPresets(), factory + 1);

                // 書き出しと取り込み (Unicode の名前のファイル)
                const auto exported = root.getChildFile (text ("書き出し 先 ✓.json"));
                expect (manager.exportCurrent (exported).wasOk());
                expect (exported.existsAsFile());
                expect (manager.importFile (exported).wasOk());
                expectEquals (manager.getNumPresets(), factory + 2);

                // 名前の変更
                const auto renaming = manager.renameUser (manager.getCurrentIndex(), renamed);
                expect (renaming.wasOk(), renaming.getErrorMessage());
                expect (manager.getUserPresetFolder().getChildFile (renamed + ".json").existsAsFile());
                expect (indexOfPreset (manager, renamed) >= 0);
                expect (! hasTemporaryFiles (root));
            }

            // 新しいインスタンス (プラグインを開き直したとき) からも、同じ内容で読める
            PolyBriskAudioProcessor other (root);
            auto& manager = other.getPresetManager();
            expectEquals (manager.getNumPresets(), manager.getNumFactoryPresets() + 2);
            const int index = indexOfPreset (manager, renamed);
            expect (index >= 0);

            if (index >= 0)
            {
                expect (manager.load (index).wasOk());
                expectWithinAbsoluteError (getParam (other, ids::filterCutoff), 3456.0f, 0.5f);
            }

            expect (root.getChildFile (".lock").existsAsFile());
        }

       #if JUCE_WINDOWS
        beginTest ("Windows: the default folder is %APPDATA%\\CHEEBOW\\POLYBRISK (no 'Application Support'); only the path is looked at");
        {
            // テストのプログラムは、既定の場所を一時フォルダーに差し替えてある (TestMain)。本来の値を見るあいだだけ外す。
            // ここではパスを作るだけで、そのフォルダーを読みも書きもしない
            const auto overridden = PresetManager::defaultRoot();
            PresetManager::setDefaultRootForTests ({});
            const auto real = PresetManager::defaultRoot();
            PresetManager::setDefaultRootForTests (overridden);
            expectEquals (PresetManager::defaultRoot().getFullPathName(), overridden.getFullPathName());

            const auto appData = juce::SystemStats::getEnvironmentVariable ("APPDATA", {});
            expect (appData.isNotEmpty());
            expectEquals (real.getFullPathName(), juce::File (appData).getChildFile ("CHEEBOW").getChildFile ("POLYBRISK").getFullPathName());
            expect (! real.getFullPathName().containsIgnoreCase ("Application Support"));
            expectEquals (real.getParentDirectory().getParentDirectory().getFullPathName(),
                          juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getFullPathName());
        }

        beginTest ("Windows: names Windows cannot use for a file (CON, NUL, COM1..., forbidden and control characters) are saved under a usable file name");
        {
            const TempFolder temp;
            PolyBriskAudioProcessor processor (temp.folder);
            auto& manager = processor.getPresetManager();
            const int factory = manager.getNumFactoryPresets();
            const auto folder = manager.getUserPresetFolder();
            expect (manager.load (0).wasOk());

            int count = 0;

            for (const auto* reserved : { "CON", "nul", "COM1", "LPT9", "Aux", "PRN" })
            {
                const juce::String name (reserved);
                const auto saved = manager.saveUser (name, "SuperSAW", {}, {});
                expect (saved.wasOk(), name + ": " + saved.message);
                expectEquals (manager.getNumPresets(), factory + ++count);
                expect (namesIn (folder).contains ("_" + name + ".json"), name + ": " + namesIn (folder).joinIntoString (", "));
                expect (! namesIn (folder).contains (name + ".json"));
                expect (indexOfPreset (manager, name) >= 0, name);      // 音色の名前は、そのまま
            }

            // 同じ名前でもう一度: 自分で保存した版なので、同じファイルを置き換える (番号つきのファイルは増えない)
            setParam (processor, ids::filterCutoff, 1234.0f);
            expect (manager.saveUser ("PRN", "SuperSAW", {}, {}).wasOk());
            expectEquals (manager.getNumPresets(), factory + count);
            expect (manager.load (3).wasOk());
            expect (manager.load (indexOfPreset (manager, "PRN")).wasOk());
            expectWithinAbsoluteError (getParam (processor, ids::filterCutoff), 1234.0f, 0.5f);

            // 名前の変更でも同じ
            const auto renaming = manager.renameUser (manager.getCurrentIndex(), "COM2");
            expect (renaming.wasOk(), renaming.getErrorMessage());
            expect (namesIn (folder).contains ("_COM2.json") && ! namesIn (folder).contains ("_PRN.json"));

            // 禁止の文字は落とす。音色の名前には残る
            const juce::String odd ("A<B>:C\"D|E?F*G");
            expect (manager.saveUser (odd, "SuperSAW", {}, {}).wasOk());
            expect (namesIn (folder).contains ("ABCDEFG.json"), namesIn (folder).joinIntoString (", "));
            expect (indexOfPreset (manager, odd) >= 0);

            // ファイル名にできる文字が残らない名前、制御文字を含む名前
            expect (manager.saveUser ("???", "SuperSAW", {}, {}).wasOk());
            expect (namesIn (folder).contains ("Untitled.json"));
            const juce::String withTab ("Tab\there");
            expect (manager.saveUser (withTab, "SuperSAW", {}, {}).wasOk());
            expect (indexOfPreset (manager, withTab) >= 0);

            // 終わりのピリオドと空白 (拡張子が付くので、ファイル名の終わりにはならない)
            expect (manager.saveUser ("Ends with a dot.", "SuperSAW", {}, {}).wasOk());
            expect (indexOfPreset (manager, "Ends with a dot.") >= 0);

            // 取り込み: 中の名前が予約の名前
            const auto source = temp.folder.getChildFile ("to-import.json");
            expect (manager.load (indexOfPreset (manager, "CON")).wasOk());
            expect (manager.exportCurrent (source).wasOk());
            const int before = manager.getNumPresets();
            expect (manager.importFile (source).wasOk());
            expectEquals (manager.getNumPresets(), before + 1);

            // どのファイルも、Windows で使える名前。読み直しても全部ある
            for (const auto& fileName : namesIn (folder))
                expect (cheebow::audio::files::fileNameIsUsableOnWindows (fileName.toStdString()), fileName);

            PolyBriskAudioProcessor other (temp.folder);
            expectEquals (other.getPresetManager().getNumPresets(), manager.getNumPresets());
            expect (! hasTemporaryFiles (temp.folder));
        }

        beginTest ("Windows: a name that differs only in case is another preset, and a rename to another spelling keeps one file");
        {
            const TempFolder temp;
            const auto root = temp.folder.getChildFile (text ("大文字 小文字"));
            expect (root.createDirectory().wasOk());
            PolyBriskAudioProcessor processor (root);
            auto& manager = processor.getPresetManager();
            const int factory = manager.getNumFactoryPresets();
            const auto folder = manager.getUserPresetFolder();
            expect (manager.load (0).wasOk());

            setParam (processor, ids::filterCutoff, 1111.0f);
            expect (manager.saveUser ("Lead", "SuperSAW", {}, {}).wasOk());
            const auto original = folder.getChildFile ("Lead.json").loadFileAsString();

            // "LEAD" は別の音色: "Lead.json" を置き換えず、別のファイルになる
            setParam (processor, ids::filterCutoff, 2222.0f);
            const auto second = manager.saveUser ("LEAD", "SuperSAW", {}, {});
            expect (second.wasOk(), second.message);
            expectEquals (manager.getNumPresets(), factory + 2);
            expectEquals (folder.getChildFile ("Lead.json").loadFileAsString(), original);
            expectEquals (namesIn (folder, "*.json").joinIntoString ("|"), juce::String ("LEAD (2).json|Lead.json"));

            // "Lead" を "lead" に: 同じファイルの綴りだけが変わる (ファイルは増えず、ほかの音色に触れない)
            const auto other = folder.getChildFile ("LEAD (2).json").loadFileAsString();
            const auto renaming = manager.renameUser (indexOfPreset (manager, "Lead"), "lead");
            expect (renaming.wasOk(), renaming.getErrorMessage());
            expectEquals (namesIn (folder, "*.json").joinIntoString ("|"), juce::String ("LEAD (2).json|lead.json"));
            expectEquals (folder.getChildFile ("LEAD (2).json").loadFileAsString(), other);
            expectEquals (manager.getNumPresets(), factory + 2);
            expect (indexOfPreset (manager, "lead") >= 0 && indexOfPreset (manager, "Lead") < 0);
            expect (manager.load (indexOfPreset (manager, "lead")).wasOk());
            expectWithinAbsoluteError (getParam (processor, ids::filterCutoff), 1111.0f, 0.5f);

            // 書き出し: ダイアログが返した "x.JSON" と、拡張子を補った "x.json" は、このディスクでは同じファイル
            const auto chosen = root.getChildFile (text ("書き出し.JSON"));
            chosen.replaceWithText ("the file the dialog asked about");
            expect (files::sameFile (chosen, chosen.withFileExtension ("json")));
            expect (! files::sameFile (chosen, root.getChildFile ("missing.json")));
            expect (! files::sameFile (chosen, folder.getChildFile ("lead.json")));
            expect (manager.exportToChosenFile (chosen).wasOk());
            expect (juce::JSON::parse (chosen.loadFileAsString()).isObject());
            expect (! hasTemporaryFiles (root));
        }

        beginTest ("Windows: a read-only preset file is not replaced, renamed away or deleted, and stays as it was");
        {
            const TempFolder temp;
            PolyBriskAudioProcessor processor (temp.folder);
            auto& manager = processor.getPresetManager();
            const int factory = manager.getNumFactoryPresets();
            expect (manager.load (0).wasOk());
            setParam (processor, ids::filterCutoff, 1500.0f);
            expect (manager.saveUser ("Kept", "SuperSAW", {}, {}).wasOk());
            const auto file = manager.getUserPresetFolder().getChildFile ("Kept.json");
            const auto original = file.loadFileAsString();
            expect (file.setReadOnly (true));
            expect (! file.hasWriteAccess());

            setParam (processor, ids::filterCutoff, 2500.0f);
            const auto save = manager.saveCurrent();
            expect (save.failed() && ! save.needsConfirmation(), "a read-only file was replaced");
            expect (save.message.contains ("Nothing was changed"), save.message);
            expectEquals (file.loadFileAsString(), original);

            const auto saveAs = manager.saveUser ("Kept", "SuperSAW", {}, {});
            expect (saveAs.failed() && ! saveAs.needsConfirmation());
            expectEquals (file.loadFileAsString(), original);

            expect (manager.renameUser (indexOfPreset (manager, "Kept"), "Moved").failed());
            expect (manager.deleteUser (indexOfPreset (manager, "Kept")).failed());
            manager.rescan();
            expectEquals (manager.getNumPresets(), factory + 1);
            expect (indexOfPreset (manager, "Kept") >= 0);
            expectEquals (namesIn (manager.getUserPresetFolder(), "*.json").joinIntoString ("|"), juce::String ("Kept.json"));
            expectEquals (file.loadFileAsString(), original);
            expect (! file.hasWriteAccess());
            expect (! hasTemporaryFiles (temp.folder));

            // 属性を外せば、保存できる
            expect (file.setReadOnly (false));
            const auto afterwards = manager.saveCurrent();
            expect (afterwards.wasOk(), afterwards.message);
            expect (file.loadFileAsString() != original);
        }

        beginTest ("Windows: a preset file that another program holds open without sharing is not replaced; once it is closed, saving works");
        {
            const TempFolder temp;
            PolyBriskAudioProcessor processor (temp.folder);
            auto& manager = processor.getPresetManager();
            expect (manager.load (0).wasOk());
            setParam (processor, ids::filterCutoff, 1500.0f);
            expect (manager.saveUser ("Busy", "SuperSAW", {}, {}).wasOk());
            const auto file = manager.getUserPresetFolder().getChildFile ("Busy.json");
            const auto original = file.loadFileAsString();

            {
                // 名前の変更・削除を許さない開き方 (エディターやウイルス対策のソフトが、短いあいだ行う)
                os::OpenedElsewhere elsewhere (file, false);
                setParam (processor, ids::filterCutoff, 2500.0f);
                const auto start = juce::Time::getMillisecondCounterHiRes();
                const auto save = manager.saveCurrent();
                const auto waited = juce::Time::getMillisecondCounterHiRes() - start;
                expect (save.failed() && ! save.needsConfirmation(), "a file in use was replaced");
                expect (waited < 5000.0, "waited " + juce::String (waited) + " ms");     // 試し直しは、限られた回数だけ
                expectEquals (file.loadFileAsString(), original);
                expect (manager.deleteUser (manager.getCurrentIndex()).failed());
                expect (file.existsAsFile());
                expect (! hasTemporaryFiles (temp.folder));
            }

            const auto afterwards = manager.saveCurrent();
            expect (afterwards.wasOk(), afterwards.message);
            expect (file.loadFileAsString() != original);

            // 共有をすべて許して開いているファイル (読むだけのソフト) は、置き換えられる。読み手は、開いたときの中身を読み続ける
            {
                const auto before = file.loadFileAsString();
                os::OpenedElsewhere reader (file, true);
                setParam (processor, ids::filterCutoff, 3500.0f);
                const auto save = manager.saveCurrent();
                expect (save.wasOk(), save.message);
                expect (file.loadFileAsString() != before);
            }

            expect (manager.load (3).wasOk());
            expect (manager.load (manager.getNumPresets() - 1).wasOk());
            expectWithinAbsoluteError (getParam (processor, ids::filterCutoff), 3500.0f, 0.5f);
            expect (! hasTemporaryFiles (temp.folder));
        }

        beginTest ("Windows: while another holder has the folder lock, nothing is saved; a preset file changed by someone else is not overwritten without asking");
        {
            const TempFolder temp;
            PolyBriskAudioProcessor processor (temp.folder);
            auto& manager = processor.getPresetManager();
            expect (manager.load (0).wasOk());
            expect (manager.saveUser ("Shared", "SuperSAW", {}, {}).wasOk());
            const auto file = manager.getUserPresetFolder().getChildFile ("Shared.json");
            const auto original = file.loadFileAsString();

            {
                // 別の POLYBRISK がロックを持っているのと同じ状態 (.lock の先頭の 1 バイトを、別のハンドルでロックする)
                const os::RawFileLock other (temp.folder.getChildFile (".lock"));
                expect (other.held());
                setParam (processor, ids::filterCutoff, 2500.0f);
                const auto start = juce::Time::getMillisecondCounterHiRes();
                const auto save = manager.saveCurrent();
                const auto waited = juce::Time::getMillisecondCounterHiRes() - start;
                expect (save.failed());
                expectEquals (save.message, juce::String ("The preset folder is in use by another POLYBRISK; nothing was changed. Please try again."));
                expect (waited >= 2900.0 && waited < 10000.0, "waited " + juce::String (waited) + " ms");
                expectEquals (file.loadFileAsString(), original);
                expect (! hasTemporaryFiles (temp.folder));
            }

            // ほかのもの (別のインスタンス、手での編集) がファイルを書き換えた: Save は、確認なしでは置き換えない
            PolyBriskAudioProcessor second (temp.folder);
            expect (second.getPresetManager().load (second.getPresetManager().getNumPresets() - 1).wasOk());
            setParam (second, ids::filterCutoff, 4000.0f);
            expect (second.getPresetManager().saveCurrent().wasOk());
            const auto changedElsewhere = file.loadFileAsString();
            expect (changedElsewhere != original);

            const auto save = manager.saveCurrent();
            expect (save.needsConfirmation(), save.message);
            expectEquals (file.loadFileAsString(), changedElsewhere);
        }
       #endif
    }
};

PresetWindowsTests presetWindowsTests;
} // namespace
