#include "TestHelpers.h"
#include "TestOs.h"
#include "state/SafeFileFaults.h"

#include <cerrno>

namespace
{
namespace files = polybrisk::files;
namespace os = polybrisk::test::os;
using polybrisk::test::TempFolder;
using polybrisk::test::folderFingerprint;

/** テストの終わりに、失敗の注入を必ず元に戻す。 */
struct FaultScope
{
    FaultScope()  { files::fileFaults().reset(); }
    ~FaultScope() { files::fileFaults().reset(); }
};

bool hasTemporaryFiles (const juce::File& folder)
{
    return ! folder.findChildFiles (juce::File::findFiles, true, ".polybrisk-*").isEmpty();
}

files::PublishResult write (const juce::File& file, const juce::String& text, files::PublishMode mode)
{
    return files::writeFile (file, text.toRawUTF8(), text.getNumBytesAsUTF8(), mode);
}

/** 安全な書き込みとフォルダーのロック (LEGACY-005 / LEGACY-012)。 */
class SafeFileTests final : public juce::UnitTest
{
public:
    SafeFileTests() : juce::UnitTest ("Safe files", "files") {}

    void runTest() override
    {
        using Status = files::PublishResult::Status;

        beginTest ("A new file is created only where nothing has the name");
        {
            const FaultScope faults;
            const TempFolder temp;
            const auto file = temp.folder.getChildFile ("a.json");

            expect (write (file, "first", files::PublishMode::asNew).wasOk());
            expectEquals (file.loadFileAsString(), juce::String ("first"));

            const auto second = write (file, "second", files::PublishMode::asNew);
            expect (second.status == Status::targetExists);
            expectEquals (file.loadFileAsString(), juce::String ("first"));
            expect (! hasTemporaryFiles (temp.folder));

            // ロックの中で確かめたうえでの置き換え
            expect (write (file, "third", files::PublishMode::overUnderLock).wasOk());
            expectEquals (file.loadFileAsString(), juce::String ("third"));
            expect (! hasTemporaryFiles (temp.folder));
        }

        beginTest ("The temporary file never takes a name that is in use");
        {
            const FaultScope faults;
            const TempFolder temp;
            const auto bystander = temp.folder.getChildFile (files::FileFaults::collisionName);
            bystander.replaceWithText ("someone else's file");

            files::fileFaults().temporaryNameCollisions = 3;
            expect (write (temp.folder.getChildFile ("a.json"), "data", files::PublishMode::asNew).wasOk());
            expectEquals (bystander.loadFileAsString(), juce::String ("someone else's file"));
            expectEquals (temp.folder.getChildFile ("a.json").loadFileAsString(), juce::String ("data"));

            // 16 回試しても空かなければ、何も書かずに失敗する
            files::fileFaults().temporaryNameCollisions = 100;
            expect (! write (temp.folder.getChildFile ("b.json"), "data", files::PublishMode::asNew).wasOk());
            expect (! temp.folder.getChildFile ("b.json").exists());
            expectEquals (bystander.loadFileAsString(), juce::String ("someone else's file"));
        }

        beginTest ("A failed write, flush, close or rename leaves the existing file as it was, and no temporary file");
        {
            const TempFolder temp;
            const auto file = temp.folder.getChildFile ("preset.json");
            const juce::String original = "the original contents, which must survive";
            const juce::String replacement = juce::String::repeatedString ("new contents ", 400);

            for (int fault = 0; fault < 5; ++fault)
            {
                const FaultScope faults;
                file.replaceWithText (original);
                const auto before = folderFingerprint (temp.folder);

                if (fault == 0) files::fileFaults().failWriteAfterBytes = 0;
                if (fault == 1) files::fileFaults().failWriteAfterBytes = 100;     // 途中まで書けて、そこで失敗する
                if (fault == 2) files::fileFaults().failSync = true;
                if (fault == 3) files::fileFaults().failClose = true;
                if (fault == 4) files::fileFaults().failRename = true;

                for (const auto mode : { files::PublishMode::overUnderLock, files::PublishMode::asNew })
                {
                    expect (! write (file, replacement, mode).wasOk(), "fault " + juce::String (fault));
                    expectEquals (folderFingerprint (temp.folder), before, "fault " + juce::String (fault));
                    expectEquals (file.loadFileAsString(), original);
                }

                // 新しい名前でも同じ: 失敗したら、ファイルはできない
                expect (! write (temp.folder.getChildFile ("new.json"), replacement, files::PublishMode::asNew).wasOk());
                expectEquals (folderFingerprint (temp.folder), before);

                // 確認済みの置き換えでも同じ
                files::SafeFileWriter writer (file);
                writer.write (replacement.toRawUTF8(), replacement.getNumBytesAsUTF8());
                const bool finished = writer.finish().wasOk();
                expect (! (finished && writer.publishReplacing (files::stampOf (file)).wasOk()));
                expectEquals (file.loadFileAsString(), original);
            }

            const FaultScope faults;
            expect (write (file, replacement, files::PublishMode::overUnderLock).wasOk());      // 注入をやめれば書ける
            expectEquals (file.loadFileAsString(), replacement);
            expect (! hasTemporaryFiles (temp.folder));
        }

        beginTest ("A confirmed replacement only replaces the very file that was agreed on");
        {
            const FaultScope faults;
            const TempFolder temp;
            const auto file = temp.folder.getChildFile ("export.json");
            file.replaceWithText ("version 1");

            const auto publish = [&file] (const files::FileStamp& agreed, const juce::String& text)
            {
                files::SafeFileWriter writer (file);
                writer.write (text.toRawUTF8(), text.getNumBytesAsUTF8());
                writer.finish();
                return writer.publishReplacing (agreed);
            };

            const auto agreed = files::stampOf (file);
            expect (agreed.exists);

            // 確認のあとで、だれかが中身を変えた (長さも変わる)
            file.replaceWithText ("version 2, written by someone else");
            expect (publish (agreed, "mine").status == Status::targetChanged);
            expectEquals (file.loadFileAsString(), juce::String ("version 2, written by someone else"));

            // 確認のあとで消えた
            const auto agreedAgain = files::stampOf (file);
            file.deleteFile();
            expect (publish (agreedAgain, "mine").status == Status::targetChanged);
            expect (! file.exists());

            // 何もなかったときの「確認」は、置き換えの確認にならない
            expect (publish (files::FileStamp(), "mine").status == Status::targetChanged);
            expect (! file.exists());

            // 確認したままのファイルなら置き換える
            file.replaceWithText ("version 3");
            expect (publish (files::stampOf (file), "mine").wasOk());
            expectEquals (file.loadFileAsString(), juce::String ("mine"));
            expect (! hasTemporaryFiles (temp.folder));
        }

        beginTest ("Moving a file to a new name replaces nothing, on disks with and without exclusive rename and hard links");
        {
            for (int disk = 0; disk < 3; ++disk)
            {
                const FaultScope faults;
                files::fileFaults().noExclusiveRename = disk >= 1;
                files::fileFaults().noHardLinks = disk >= 2;

                const TempFolder temp;
                const auto from = temp.folder.getChildFile ("from.tmp"), to = temp.folder.getChildFile ("to.json");

                // 協調的な方式 (disk 2) は、フォルダーのロックの中でだけ使える (ほかのディスクでは、ロックは要らない)
                const files::FolderLock lock (temp.folder, "The test folder");
                expect (lock.held);

                from.replaceWithText ("payload");
                expect (files::moveFileAsNew (from, to).wasOk(), "disk " + juce::String (disk));
                expect (! from.exists());
                expectEquals (to.loadFileAsString(), juce::String ("payload"));

                from.replaceWithText ("second payload");
                expect (files::moveFileAsNew (from, to).status == Status::targetExists, "disk " + juce::String (disk));
                expectEquals (to.loadFileAsString(), juce::String ("payload"));
                expectEquals (from.loadFileAsString(), juce::String ("second payload"));
            }
        }

        beginTest ("Disks with neither: a file that takes the reserved name in the meantime is not replaced");
        {
            const FaultScope faults;
            files::fileFaults().noExclusiveRename = true;
            files::fileFaults().noHardLinks = true;

            const TempFolder temp;
            const auto from = temp.folder.getChildFile ("from.tmp"), to = temp.folder.getChildFile ("to.json");
            from.replaceWithText ("payload");

            const files::FolderLock lock (temp.folder, "The test folder");    // 協調的な方式の前提
            expect (lock.held);

            // 名前を確保してから移すまでのあいだに、ロックを取らないプログラムが、確保したファイルを自分のファイルに差し替える
            files::fileFaults().beforeFinalRename = [&to]
            {
                to.deleteFile();
                to.replaceWithText ("someone else's file");
            };

            expect (! files::moveFileAsNew (from, to).wasOk());
            expectEquals (to.loadFileAsString(), juce::String ("someone else's file"));
            expectEquals (from.loadFileAsString(), juce::String ("payload"));

            // 確保した空のファイルに書き込まれた場合も、置き換えず、消さない
            const auto other = temp.folder.getChildFile ("other.json");
            bool written = false;
            files::fileFaults().beforeFinalRename = [&other, &written] { written = other.appendText ("written into the placeholder"); };
            const auto afterWrite = files::moveFileAsNew (from, other);

            if (written)
            {
                expect (! afterWrite.wasOk());
                expectEquals (other.loadFileAsString(), juce::String ("written into the placeholder"));
            }
            else
            {
                // Windows: 確保したファイルの先頭は Kit がロックしていて (LockFileEx は強制のロック)、ほかの書き手の書き込みを
                // システムが断る。書き込まれていないので、守るものはなく、ファイルは移る。macOS では書き込めるので、ここへは来ない
               #if ! JUCE_WINDOWS
                expect (false, "the write into the reserved file did not happen");
               #endif
                logMessage ("the system refused the write into the reserved file (it is locked): nothing to protect, the move completes");
                expect (afterWrite.wasOk());
                expectEquals (other.loadFileAsString(), juce::String ("payload"));
                expect (! from.exists());
                from.replaceWithText ("payload");
            }

            // 何も起きなければ、確保した名前は残らない (失敗時) / ファイルが移る (成功時)
            files::fileFaults().beforeFinalRename = nullptr;
            expect (files::moveFileAsNew (from, temp.folder.getChildFile ("fine.json")).wasOk());
            expectEquals (temp.folder.getChildFile ("fine.json").loadFileAsString(), juce::String ("payload"));
        }

        beginTest ("Hard-link path: if the old name cannot be removed, the new name is taken back and failure is reported");
        {
            const FaultScope faults;
            files::fileFaults().noExclusiveRename = true;
            files::fileFaults().failUnlinkAfterLink = true;

            const TempFolder temp;
            const auto from = temp.folder.getChildFile ("from.tmp"), to = temp.folder.getChildFile ("to.json");
            from.replaceWithText ("payload");
            const files::FolderLock lock (temp.folder, "The test folder");    // 実際のディスクにハードリンクがない場合の 3 つめの方式の前提
            expect (lock.held);

            // ハードリンクのないディスク (exFAT、FAT32) と Windows (Kit の Windows の実装にこの段はない) では、この経路そのものを通らない
            const bool hasHardLinks = os::kitUsesHardLinksIn (temp.folder);

            if (hasHardLinks)
            {
                expect (! files::moveFileAsNew (from, to).wasOk());
                expect (! to.exists());
                expectEquals (from.loadFileAsString(), juce::String ("payload"));
            }
            else
            {
                logMessage ("no hard-link path here (a disk without hard links, or Windows): the hard-link path is not checked");
                expect (files::moveFileAsNew (from, to).wasOk());      // 3 つめの方式で移る
                expectEquals (to.loadFileAsString(), juce::String ("payload"));
            }
        }

        beginTest ("The folder lock: one holder at a time, also inside one process; without the lock nothing may be changed");
        {
            const FaultScope faults;
            const TempFolder temp;
            files::fileFaults().lockWaitMilliseconds = 50;

            {
                const files::FolderLock first (temp.folder, "The folder");
                expect (first.held);
                expect (first.reason.isEmpty());

                const files::FolderLock second (temp.folder, "The folder");     // 別のインスタンスに当たる (同じプロセス、別の記述子)
                expect (! second.held);
                expect (second.reason.contains ("in use"));
                expect (second.reason.contains ("nothing was changed"));
            }

            const files::FolderLock afterwards (temp.folder, "The folder");
            expect (afterwards.held);
            expect (temp.folder.getChildFile (".lock").existsAsFile());
        }

        beginTest ("The folder lock: every way of not getting it is reported as not held");
        {
            const TempFolder temp;

            for (const int error : { ENOTSUP, EOPNOTSUPP, ENOLCK, EWOULDBLOCK, EIO, EBADF })
            {
                const FaultScope faults;
                files::fileFaults().lockWaitMilliseconds = 10;
                files::fileFaults().lockError = os::nativeError (error);
                expect (files::fileFaults().lockError.load() != 0, "errno " + juce::String (error) + " has no value on this system");

                const files::FolderLock lock (temp.folder, "The folder");
                expect (! lock.held, "errno " + juce::String (error));
                expect (lock.reason.contains ("nothing was changed"), "errno " + juce::String (error));
            }

            // フォルダーを作れない場所
            const FaultScope faults;
            const auto blocker = temp.folder.getChildFile ("a-file");
            blocker.replaceWithText ("x");
            const files::FolderLock lock (blocker.getChildFile ("sub"), "The folder");
            expect (! lock.held);
            expectEquals (blocker.loadFileAsString(), juce::String ("x"));
        }

        beginTest ("The folder lock excludes another process, and is free again when that process is gone");
        {
            const FaultScope faults;
            const TempFolder temp;
            juce::ChildProcess worker;

            const TempFolder signals;
            const auto marker = signals.folder.getChildFile ("locked");

            if (! polybrisk::test::startPresetWorker (worker, { "hold-lock", temp.folder.getFullPathName(), "2500", marker.getFullPathName() }))
            {
                expect (false, "could not start the worker process");
                return;
            }

            // ワーカーは、ロックを取ったら印のファイルを作る
            const auto deadline = juce::Time::getMillisecondCounter() + 20000;

            while (! marker.exists() && juce::Time::getMillisecondCounter() < deadline)
                juce::Thread::sleep (5);

            expect (marker.exists(), "the worker did not take the lock");

            {
                files::fileFaults().lockWaitMilliseconds = 100;
                const files::FolderLock lock (temp.folder, "The folder");
                expect (! lock.held);
                expect (lock.reason.contains ("in use by another POLYBRISK"));
            }

            expect (worker.waitForProcessToFinish (10000));

            files::fileFaults().lockWaitMilliseconds = 3000;
            const files::FolderLock lock (temp.folder, "The folder");
            expect (lock.held);
        }
    }
};

SafeFileTests safeFileTests;
} // namespace
