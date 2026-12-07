#include "PluginProcessor.h"
#include "TestHelpers.h"
#include "state/SafeFileFaults.h"

#include <atomic>
#include <cerrno>
#include <memory>
#include <thread>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

/** CheebowAudioKit SDK の Core (SafeFile、FolderLock) に載せ替えたあとも、0.1.1 と同じであるべきこと (D-085):
    鍵ファイルと待ち時間 (旧版との排他)、一時ファイルの名前、利用者に見せる文面、確認をもらった時点の FileStamp。 */
namespace
{
namespace files = polybrisk::files;
using polybrisk::test::TempFolder;

struct FaultScope
{
    FaultScope()  { files::fileFaults().reset(); }
    ~FaultScope() { files::fileFaults().reset(); }
};

/** 0.1.0 / 0.1.1 のロックと同じもの: フォルダーの ".lock" を開いて flock (LOCK_EX)。別の開いたファイルなので、
    同じプロセスの中でも、別の版のプロセスと同じように競合する。 */
struct OldVersionLock
{
    explicit OldVersionLock (const juce::File& folder)
    {
        handle = ::open (folder.getChildFile (".lock").getFullPathName().toRawUTF8(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
        held = handle >= 0 && ::flock (handle, LOCK_EX | LOCK_NB) == 0;
    }

    ~OldVersionLock()
    {
        if (handle >= 0)
            ::close (handle);
    }

    int handle = -1;
    bool held = false;
};

juce::String publishText (const juce::String& text, const juce::File& file, const files::FileStamp& agreed)
{
    files::SafeFileWriter writer (file);
    writer.write (text.toRawUTF8(), text.getNumBytesAsUTF8());
    writer.finish();
    return writer.publishReplacing (agreed).message;
}

class KitFilesTests final : public juce::UnitTest
{
public:
    KitFilesTests() : juce::UnitTest ("Safe files on CheebowAudioKit (0.1.1 compatibility)", "files") {}

    void runTest() override
    {
        beginTest ("The folder lock is 0.1.1's: the file .lock, and a wait of 3 seconds for an older POLYBRISK that holds it");
        {
            const FaultScope faults;
            const TempFolder temp;
            expectEquals (files::fileFaults().lockWaitMilliseconds.load(), 3000);

            {
                const OldVersionLock old (temp.folder);
                expect (old.held);

                const auto start = juce::Time::getMillisecondCounterHiRes();
                const files::FolderLock lock (temp.folder, "The preset folder");
                const auto waited = juce::Time::getMillisecondCounterHiRes() - start;

                expect (! lock.held);
                expectEquals (lock.reason, juce::String ("The preset folder is in use by another POLYBRISK; nothing was changed. Please try again."));
                expect (waited >= 2900.0 && waited < 10000.0, "waited " + juce::String (waited) + " ms");
            }

            // 新しい版がロックを持つあいだ、旧版 (同じ鍵ファイルの flock) は取れない
            const files::FolderLock lock (temp.folder, "The preset folder");
            expect (lock.held);
            const OldVersionLock old (temp.folder);
            expect (old.handle >= 0 && ! old.held);
            expectEquals (temp.folder.findChildFiles (juce::File::findFiles, false, "*").size(), 1);      // .lock だけ
        }

        beginTest ("The temporary file is named as in 0.1.1 (.polybrisk-<hex>.tmp), next to the target, and is gone afterwards");
        {
            const FaultScope faults;
            const TempFolder temp;
            juce::StringArray seen;
            files::fileFaults().beforePublish = [&] (const juce::File& target)
            {
                for (const auto& f : target.getParentDirectory().findChildFiles (juce::File::findFiles, false, ".*.tmp"))
                    seen.add (f.getFileName());
            };

            const juce::String text ("data");
            expect (files::writeFile (temp.folder.getChildFile ("a.json"), text.toRawUTF8(), text.getNumBytesAsUTF8(), files::PublishMode::asNew).wasOk());
            expectEquals (seen.size(), 1);
            const auto name = seen[0];
            expect (name.startsWith (".polybrisk-") && name.endsWith (".tmp"), name);
            expect (name.fromFirstOccurrenceOf (".polybrisk-", false, false).upToLastOccurrenceOf (".tmp", false, false)
                        .containsOnly ("0123456789abcdef"), name);
            expect (temp.folder.findChildFiles (juce::File::findFiles, false, ".*.tmp").isEmpty());
        }

        beginTest ("A disk without exclusive rename and hard links (exFAT) gets new files by reserving the name only under the folder lock");
        {
            const FaultScope faults;
            files::fileFaults().noExclusiveRename = true;
            files::fileFaults().noHardLinks = true;
            const TempFolder temp;
            const auto inner = temp.folder.getChildFile ("Presets").getChildFile ("User");
            expect (inner.createDirectory().wasOk());
            const auto file = inner.getChildFile ("new.json");
            const juce::String text ("data"), other ("other");
            const auto write = [&file] (const juce::String& s)
            {
                return files::writeFile (file, s.toRawUTF8(), s.getNumBytesAsUTF8(), files::PublishMode::asNew);
            };
            const auto noTemporaryFiles = [&inner] { return inner.findChildFiles (juce::File::findFiles, false, ".polybrisk-*").isEmpty(); };

            // ロックの外 (Export、開発ツール): 協調的な方式の前提がないので作らない (0.1.1 は作っていた)
            {
                const auto r = write (text);
                expect (r.status == files::PublishResult::Status::unsupported);
                expectEquals (r.message, juce::String ("new.json was not created: this disk cannot create a new file without the risk of replacing another one. Nothing was written."));
                expect (! file.exists());
                expect (noTemporaryFiles());
            }

            // 別のスレッドが持っているロックは、このスレッドの許可にならない
            {
                std::unique_ptr<files::FolderLock> elsewhere;
                std::thread ([&] { elsewhere = std::make_unique<files::FolderLock> (temp.folder, "The preset folder"); }).join();
                expect (elsewhere != nullptr && elsewhere->held);
                expect (write (text).status == files::PublishResult::Status::unsupported);
                expect (! file.exists());

                // このスレッドが別のフォルダーのロックを持っていても同じ (許可は、そのフォルダーとスレッドの組だけ)
                const TempFolder unrelated;
                const files::FolderLock mine (unrelated.folder, "Another folder");
                expect (mine.held);
                expect (write (text).status == files::PublishResult::Status::unsupported);
                expect (! file.exists());
                elsewhere.reset();
            }

            // 上のフォルダー (POLYBRISK の root) のロックの中 (保存・名前の変更・取り込み): 0.1.1 と同じく名前を確保して作る
            {
                const files::FolderLock lock (temp.folder, "The preset folder");
                expect (lock.held);
                expect (write (text).wasOk());
                expectEquals (file.loadFileAsString(), text);
                expect (write (other).status == files::PublishResult::Status::targetExists);
                expectEquals (file.loadFileAsString(), text);
                expect (noTemporaryFiles());
            }

            // ロックを放したあとは、また作らない
            file.deleteFile();
            expect (write (text).status == files::PublishResult::Status::unsupported);
            expect (! file.exists());

            // ロックが要らないディスク (1 回の操作で「なければ作る」ができる) では、ロックの外でも作る (Export)
            files::fileFaults().noExclusiveRename = false;
            files::fileFaults().noHardLinks = false;
            expect (write (text).wasOk());
        }

        beginTest ("On such a disk, saving into the preset folder still works, and Export of a new file works under the destination folder's lock (D-095)");
        {
            const TempFolder temp;
            PolyBriskAudioProcessor processor (temp.folder);
            auto& manager = processor.getPresetManager();
            const FaultScope faults;
            files::fileFaults().noExclusiveRename = true;
            files::fileFaults().noHardLinks = true;
            files::fileFaults().lockWaitMilliseconds = 20;

            expect (manager.saveUser ("Kept on exFAT", "SuperSAW", {}, {}).wasOk());
            expect (manager.getUserPresetFolder().getChildFile ("Kept on exFAT.json").existsAsFile());

            const TempFolder disk;
            const auto noTemporaryFiles = [&disk] { return disk.folder.findChildFiles (juce::File::findFiles, false, ".polybrisk-*").isEmpty(); };

            // 新しいファイル: 0.1.1 と同じく書き出す。書き出し先のフォルダーに ".lock" が残る
            const auto destination = disk.folder.getChildFile ("exported.json");
            expect (manager.exportCurrent (destination, false).wasOk());
            expect (juce::JSON::parse (destination.loadFileAsString()).isObject());
            expect (disk.folder.getChildFile (".lock").existsAsFile());
            expect (noTemporaryFiles());

            // 既にあるファイルは、確認がなければ置き換えない
            const auto users = disk.folder.getChildFile ("users-own.json");
            expect (users.replaceWithText ("the user's own file"));
            expect (manager.exportCurrent (users, false).failed());
            expectEquals (users.loadFileAsString(), juce::String ("the user's own file"));

            // ダイアログの後、書き出す瞬間までにほかのものが同じ名前のファイルを作った: 置き換えない
            const auto raced = disk.folder.getChildFile ("raced.json");
            files::fileFaults().beforePublish = [&raced] (const juce::File& target)
            {
                if (target == raced && ! raced.exists())
                    raced.replaceWithText ("made by something else");
            };
            const auto lost = manager.exportCurrent (raced, false);
            files::fileFaults().beforePublish = nullptr;
            expect (lost.failed());
            expectEquals (lost.getErrorMessage(), juce::String ("raced.json was created by something else a moment ago, so it was not replaced. Please export again."));
            expectEquals (raced.loadFileAsString(), juce::String ("made by something else"));
            expect (noTemporaryFiles());

            // ほかの POLYBRISK (0.1.0 / 0.1.1 を含む) がそのフォルダーのロックを持っている: 何も書かない
            {
                const OldVersionLock other (disk.folder);
                expect (other.held);
                const auto busy = disk.folder.getChildFile ("busy.json");
                const auto refused = manager.exportCurrent (busy, false);
                expect (refused.failed());
                expectEquals (refused.getErrorMessage(), "The folder " + disk.folder.getFullPathName() + " is in use by another POLYBRISK; nothing was changed. Please try again.");
                expect (! busy.exists());
                expect (noTemporaryFiles());
            }

            // 確認をもらった置き換えは、今までどおり (置き換えにはロックの要らない rename を使う)
            const auto before = users.loadFileAsString();
            expect (manager.exportCurrent (users, true).wasOk());
            expect (users.loadFileAsString() != before);

            // 2 つのインスタンスが同じ新しい名前へ同時に書き出す: 1 つだけが作り、もう 1 つは置き換えずに断られる
            {
                PolyBriskAudioProcessor second (temp.folder);
                const auto both = disk.folder.getChildFile ("both.json");
                std::atomic<bool> go { false };
                std::atomic<int> succeeded { 0 }, refusedAsExisting { 0 };
                const auto run = [&] (polybrisk::PresetManager& m)
                {
                    while (! go.load())
                        std::this_thread::yield();

                    const auto r = m.exportCurrent (both, false);

                    if (r.wasOk())
                        ++succeeded;
                    else if (r.getErrorMessage().contains ("already exists") || r.getErrorMessage().contains ("was created by something else"))
                        ++refusedAsExisting;
                };
                files::fileFaults().lockWaitMilliseconds = 3000;
                std::thread t1 ([&] { run (manager); }), t2 ([&] { run (second.getPresetManager()); });
                go = true;
                t1.join();
                t2.join();
                expectEquals (succeeded.load(), 1);
                expectEquals (refusedAsExisting.load(), 1);
                expect (juce::JSON::parse (both.loadFileAsString()).isObject());
                expect (noTemporaryFiles());
            }
        }

        beginTest ("On an ordinary disk, Export takes no lock and leaves no .lock");
        {
            const TempFolder temp;
            PolyBriskAudioProcessor processor (temp.folder);
            const TempFolder disk;
            const auto destination = disk.folder.getChildFile ("exported.json");
            expect (processor.getPresetManager().exportCurrent (destination, false).wasOk());
            expect (destination.existsAsFile());
            expect (! disk.folder.getChildFile (".lock").exists());
        }

        beginTest ("The folder lock's messages are 0.1.1's");
        {
            const TempFolder temp;
            const auto reasonFor = [&temp] (int error)
            {
                const FaultScope faults;
                files::fileFaults().lockWaitMilliseconds = 20;
                files::fileFaults().lockError = error;
                const files::FolderLock lock (temp.folder, "The preset folder");
                return lock.held ? juce::String ("held") : lock.reason;
            };

            expectEquals (reasonFor (EWOULDBLOCK), juce::String ("The preset folder is in use by another POLYBRISK; nothing was changed. Please try again."));
            expectEquals (reasonFor (ENOTSUP), juce::String ("The preset folder is on a disk without file locks, so it cannot be changed safely; nothing was changed."));
            expectEquals (reasonFor (EOPNOTSUPP), juce::String ("The preset folder is on a disk without file locks, so it cannot be changed safely; nothing was changed."));
            expectEquals (reasonFor (ENOLCK), juce::String ("The system has no file lock to spare at the moment; nothing was changed. Please try again."));
            expectEquals (reasonFor (EIO), juce::String ("The preset folder could not be locked (error " + juce::String (EIO) + "); nothing was changed."));

            // 鍵ファイルを開けない (ここではフォルダーになっている)
            {
                const FaultScope faults;
                const TempFolder other;
                other.folder.getChildFile (".lock").createDirectory();
                const files::FolderLock lock (other.folder, "The preset folder");
                expect (! lock.held);
                expectEquals (lock.reason, juce::String ("The preset folder cannot be written to; nothing was changed."));
            }

            // フォルダーを作れない
            {
                const FaultScope faults;
                const auto blocker = temp.folder.getChildFile ("a-file");
                blocker.replaceWithText ("x");
                const files::FolderLock lock (blocker.getChildFile ("sub"), "The preset folder");
                expectEquals (lock.reason, juce::String ("The preset folder could not be created; nothing was changed."));
            }

            // 同じスレッドの 2 つ目: 0.1.1 と同じ文面 (0.1.1 は 3 秒待ってから。いまは待たない)
            {
                const FaultScope faults;
                const files::FolderLock first (temp.folder, "The preset folder");
                const auto start = juce::Time::getMillisecondCounterHiRes();
                const files::FolderLock second (temp.folder, "The preset folder");
                expect (first.held && ! second.held);
                expectEquals (second.reason, juce::String ("The preset folder is in use by another POLYBRISK; nothing was changed. Please try again."));
                expect (juce::Time::getMillisecondCounterHiRes() - start < 1000.0);
            }

            // ロックは、取ったのと別のスレッドで放してよい (Kit K-1): そのあと、同じスレッドでまた取れる
            {
                const FaultScope faults;
                auto lock = std::make_unique<files::FolderLock> (temp.folder, "The preset folder");
                expect (lock->held);
                std::thread ([&lock] { lock.reset(); }).join();
                const files::FolderLock again (temp.folder, "The preset folder");
                expect (again.held);
            }
        }

        beginTest ("The messages of writing and of a confirmed replacement are 0.1.1's");
        {
            const TempFolder temp;
            const auto file = temp.folder.getChildFile ("export.json");

            {
                const FaultScope faults;
                files::SafeFileWriter writer (temp.folder.getChildFile ("missing").getChildFile ("x.json"));
                writer.write ("x", 1);
                expectEquals (writer.finish().getErrorMessage(),
                              "The file could not be created in " + temp.folder.getChildFile ("missing").getFullPathName());
            }
            {
                const FaultScope faults;
                files::fileFaults().failWriteAfterBytes = 0;
                files::SafeFileWriter writer (file);
                writer.write ("x", 1);
                expectEquals (writer.finish().getErrorMessage(), juce::String ("The file could not be written (is the disk full?)."));
                expectEquals (writer.finish().getErrorMessage(), juce::String ("The file could not be written."));
                expectEquals (writer.publishAsNew().message, juce::String ("The file could not be written."));
            }
            {
                const FaultScope faults;
                files::fileFaults().failRename = true;
                const juce::String text ("x");
                const auto r = files::writeFile (file, text.toRawUTF8(), text.getNumBytesAsUTF8(), files::PublishMode::asNew);
                expectEquals (r.message, "The file could not be saved to " + file.getFullPathName());
            }
            {
                const FaultScope faults;
                file.replaceWithText ("one");
                const juce::String text ("x");
                const auto r = files::writeFile (file, text.toRawUTF8(), text.getNumBytesAsUTF8(), files::PublishMode::asNew);
                expect (r.status == files::PublishResult::Status::targetExists);
                expectEquals (r.message, "A file with this name already exists: " + file.getFullPathName());
            }

            const FaultScope faults;
            file.replaceWithText ("one");
            const auto agreed = files::stampOf (file);
            file.replaceWithText ("two, by someone else");
            expectEquals (publishText ("mine", file, agreed),
                          juce::String ("export.json was changed or removed by something else in the meantime, so it was not replaced. Nothing was written."));

            const auto now = files::stampOf (file);
            files::fileFaults().lockWaitMilliseconds = 20;
            files::fileFaults().lockError = ENOTSUP;
            expectEquals (publishText ("mine", file, now),
                          juce::String ("export.json is on a disk without file locks, so it cannot be replaced safely. Nothing was changed; save under a new name instead."));
            files::fileFaults().lockError = EWOULDBLOCK;
            expectEquals (publishText ("mine", file, now), juce::String ("export.json is in use, so it was not replaced. Nothing was changed."));
            files::fileFaults().lockError = 0;

            // 開けないファイル (読み取りの権限がない)
            ::chmod (file.getFullPathName().toRawUTF8(), 0);
            const auto locked = files::stampOf (file);

            if (const int probe = ::open (file.getFullPathName().toRawUTF8(), O_RDONLY); probe < 0)
            {
                expectEquals (publishText ("mine", file, locked), juce::String ("export.json could not be opened, so it was not replaced."));
            }
            else
            {
                ::close (probe);
                logMessage ("NOTE: this user can open a file without read permission; the 'could not be opened' message was not checked");
            }

            ::chmod (file.getFullPathName().toRawUTF8(), 0644);
            expectEquals (file.loadFileAsString(), juce::String ("two, by someone else"));
        }

        beginTest ("Export replaces only the file as it was when the replacement was confirmed (not one looked at again later)");
        {
            const FaultScope faults;
            const TempFolder root, desktop;
            PolyBriskAudioProcessor processor (root.folder);
            auto& manager = processor.getPresetManager();
            manager.load (0);
            const auto target = desktop.folder.getChildFile ("Export.json");
            target.replaceWithText ("the file the user agreed to replace");

            // 確認をもらった時点のファイル。そのあとで、ほかのプログラムが書き換えた
            const auto agreed = files::stampOf (target);
            target.replaceWithText ("changed after the confirmation");
            const auto refused = manager.exportCurrent (target, true, agreed);
            expect (refused.failed() && refused.getErrorMessage().contains ("was changed or removed by something else"), refused.getErrorMessage());
            expectEquals (target.loadFileAsString(), juce::String ("changed after the confirmation"));

            // 確認のあと、書き出しの途中 (名前を与える直前) に書き換えられた場合も置き換えない
            files::fileFaults().beforePublish = [] (const juce::File& f) { f.replaceWithText ("changed while exporting"); };
            const auto refusedLate = manager.exportCurrent (target, true);
            files::fileFaults().beforePublish = nullptr;
            expect (refusedLate.failed() && refusedLate.getErrorMessage().contains ("was changed or removed by something else"));
            expectEquals (target.loadFileAsString(), juce::String ("changed while exporting"));

            // 確認した時点のままなら置き換える
            expect (manager.exportCurrent (target, true, files::stampOf (target)).wasOk());
            juce::var json;
            expect (juce::JSON::parse (target.loadFileAsString(), json).wasOk() && json["name"].toString().isNotEmpty());
            expect (desktop.folder.findChildFiles (juce::File::findFiles, false, ".polybrisk-*").isEmpty());
        }
    }
};

KitFilesTests kitFilesTests;
} // namespace
