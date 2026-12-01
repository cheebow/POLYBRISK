#include "state/SafeFile.h"

#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace polybrisk::files
{

namespace
{
const char* pathOf (const juce::File& file)     { return file.getFullPathName().toRawUTF8(); }

bool sameFile (const struct stat& a, const struct stat& b) noexcept
{
    return a.st_dev == b.st_dev && a.st_ino == b.st_ino;
}

FileStamp stampOf (const struct stat& info) noexcept
{
    FileStamp stamp;
    stamp.exists = true;
    stamp.device = static_cast<juce::uint64> (info.st_dev);
    stamp.inode = static_cast<juce::uint64> (info.st_ino);
    stamp.size = static_cast<juce::int64> (info.st_size);
   #if JUCE_MAC || JUCE_IOS || JUCE_BSD
    stamp.modifiedSeconds = static_cast<juce::int64> (info.st_mtimespec.tv_sec);
    stamp.modifiedNanoseconds = static_cast<juce::int64> (info.st_mtimespec.tv_nsec);
   #else
    stamp.modifiedSeconds = static_cast<juce::int64> (info.st_mtim.tv_sec);
    stamp.modifiedNanoseconds = static_cast<juce::int64> (info.st_mtim.tv_nsec);
   #endif
    return stamp;
}

/** 排他の flock を、いつまでも待たずに取る。0、または取れなかった理由の errno を返す
    (EWOULDBLOCK: 待っているあいだ、ほかの書き手が持ち続けた)。 */
int lockExclusively (int handle, int waitMilliseconds)
{
    const auto deadline = juce::Time::getMillisecondCounter() + static_cast<juce::uint32> (juce::jmax (0, waitMilliseconds));

    for (;;)
    {
        int error = fileFaults().lockError.load();

        if (error == 0)
        {
            if (::flock (handle, LOCK_EX | LOCK_NB) == 0)
                return 0;

            error = errno;
        }

        if (error == EINTR)
            continue;

        if (error != EWOULDBLOCK || juce::Time::getMillisecondCounter() >= deadline)
            return error;

        juce::Thread::sleep (5);
    }
}

bool lockIsUnsupported (int error) noexcept
{
    return error == ENOTSUP || error == EOPNOTSUPP;
}
} // namespace

FileFaults& fileFaults()
{
    static FileFaults faults;
    return faults;
}

void FileFaults::reset()
{
    failWriteAfterBytes = -1;
    failSync = false;
    failClose = false;
    failRename = false;
    temporaryNameCollisions = 0;
    lockError = 0;
    lockWaitMilliseconds = 3000;
    noExclusiveRename = false;
    noHardLinks = false;
    failUnlinkAfterLink = false;
    beforeFinalRename = nullptr;
    whileFolderLocked = nullptr;
    beforePublish = nullptr;
}

FileStamp FileStamp::of (const juce::File& file)
{
    struct stat info;

    if (::lstat (pathOf (file), &info) != 0)
        return {};

    return stampOf (info);
}

//==============================================================================
SafeFileWriter::SafeFileWriter (const juce::File& targetToUse) : target (targetToUse)
{
    const auto folder = target.getParentDirectory();
    auto& faults = fileFaults();

    // O_EXCL: 使われている名前 (ほかの書き手のものでも、何であっても) は、開かず、切り詰めず、消さない。別の名前を試す
    for (int attempt = 0; attempt < 16 && handle < 0; ++attempt)
    {
        const auto name = attempt < faults.temporaryNameCollisions.load()
                              ? juce::String (".polybrisk-collision.tmp")
                              : ".polybrisk-" + juce::String::toHexString (juce::Random::getSystemRandom().nextInt64()) + ".tmp";

        temporary = folder.getChildFile (name);
        handle = ::open (pathOf (temporary), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);

        if (handle < 0 && errno != EEXIST)
            break;
    }

    if (handle < 0)
        temporary = juce::File();
}

SafeFileWriter::~SafeFileWriter()
{
    if (handle >= 0)
        ::close (handle);

    // 消すのは、この書き手自身のファイルだけ。公開されたあとは、別の名前になっている
    if (temporary != juce::File() && ! published)
        ::unlink (pathOf (temporary));
}

bool SafeFileWriter::writeAll (const void* data, size_t numBytes)
{
    if (failed || handle < 0)
        return false;

    const auto* bytes = static_cast<const char*> (data);
    size_t done = 0;

    while (done < numBytes)
    {
        size_t chunk = numBytes - done;

        if (const auto limit = fileFaults().failWriteAfterBytes.load(); limit >= 0)
        {
            if (bytesWritten >= limit)
            {
                failed = true;
                return false;
            }

            chunk = static_cast<size_t> (juce::jmin<juce::int64> (static_cast<juce::int64> (chunk), limit - bytesWritten));
        }

        const auto written = ::write (handle, bytes + done, chunk);

        if (written < 0 && errno == EINTR)
            continue;

        if (written <= 0)
        {
            failed = true;
            return false;
        }

        done += static_cast<size_t> (written);
        bytesWritten += static_cast<juce::int64> (written);
    }

    return true;
}

bool SafeFileWriter::write (const void* data, size_t numBytes)
{
    if (handle < 0)
    {
        failed = true;
        return false;
    }

    return writeAll (data, numBytes);
}

juce::Result SafeFileWriter::finish()
{
    if (finished)
        return failed ? juce::Result::fail ("The file could not be written.") : juce::Result::ok();

    if (handle < 0)
        return juce::Result::fail ("The file could not be created in " + target.getParentDirectory().getFullPathName());

    // fsync は、それが報告するエラーのために呼ぶ (ディスクが一杯であることは、ここで初めてわかる場合がある)。
    // 停電に対する約束ではない
    if (! failed && (fileFaults().failSync.load() || ::fsync (handle) != 0))
        failed = true;

    const int closed = ::close (handle);
    handle = -1;
    finished = true;

    if (closed != 0 || fileFaults().failClose.load())
        failed = true;

    return failed ? juce::Result::fail ("The file could not be written (is the disk full?).") : juce::Result::ok();
}

PublishResult SafeFileWriter::notReady() const
{
    return { PublishResult::Status::failed, "The file could not be written." };
}

PublishResult moveFileAsNew (const juce::File& from, const juce::File& to)
{
    using Status = PublishResult::Status;
    auto& faults = fileFaults();
    const auto exists = [&to] { return PublishResult { Status::targetExists, "A file with this name already exists: " + to.getFullPathName() }; };
    const auto cannot = [&to] { return PublishResult { Status::failed, "The file could not be saved to " + to.getFullPathName() }; };

    if (faults.failRename.load())
        return cannot();

    const auto fromPath = from.getFullPathName();
    const auto toPath = to.getFullPathName();

    // 1. 置き換えを拒否する改名: 1 回の操作で、何も上書きしない
   #if JUCE_MAC
    if (! faults.noExclusiveRename.load())
    {
        if (::renamex_np (fromPath.toRawUTF8(), toPath.toRawUTF8(), RENAME_EXCL) == 0)
            return { Status::ok, {} };

        if (errno == EEXIST)
            return exists();

        if (errno != ENOTSUP && errno != EINVAL)
            return cannot();
    }
   #endif

    // 2. ファイルにもう 1 つの名前を付ける。これも、名前が使われていれば失敗する
    if (! faults.noHardLinks.load())
    {
        if (::link (fromPath.toRawUTF8(), toPath.toRawUTF8()) == 0)
        {
            if (! faults.failUnlinkAfterLink.load() && ::unlink (fromPath.toRawUTF8()) == 0)
                return { Status::ok, {} };

            // ファイルは、いま両方の名前を持っている。新しい名前を取り消して、報告 (何も移さなかった) と実際をそろえる
            if (::unlink (toPath.toRawUTF8()) == 0)
                return cannot();

            // どちらの名前も消せない: ファイルは新しい名前にある (古い名前にも残っている)。それが報告すべき事実
            return { Status::ok, {} };
        }

        if (errno == EEXIST)
            return exists();

        if (errno != ENOTSUP && errno != EOPNOTSUPP && errno != EPERM)
            return cannot();
    }

    // 3. どちらもないディスク (exFAT、一部のネットワーク共有): 自分の空のファイルで名前を確保し
    //    (名前が使われていれば失敗する)、ファイルをそこへ移す
    const int placeholder = ::open (toPath.toRawUTF8(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);

    if (placeholder < 0)
        return errno == EEXIST ? exists() : cannot();

    // その名前は、まだ自分の空のファイルか (名前ではなくファイルそのもので比べる。「空」は、空のファイルに
    // すべて同じ番号を振るディスクへの備え)
    const auto stillOurs = [placeholder, &toPath]
    {
        struct stat ours, named;
        return ::fstat (placeholder, &ours) == 0 && ::lstat (toPath.toRawUTF8(), &named) == 0
               && sameFile (ours, named) && named.st_size == 0 && ours.st_size == 0;
    };

    // 本物のファイルの代わりを務めているあいだ、ロックしておく。ロックのないディスクでは、下の確認だけが働く
    const int lockError = ::flock (placeholder, LOCK_EX | LOCK_NB) == 0 ? 0 : errno;
    bool moved = false;

    if (lockError == 0 || lockIsUnsupported (lockError))
    {
        if (faults.beforeFinalRename)
            faults.beforeFinalRename();

        // できるだけ遅く確かめる。いま別のものがその名前を持っているなら、置き換えてよいものではない: やめて、触らない
        if (stillOurs())
            moved = ::rename (fromPath.toRawUTF8(), toPath.toRawUTF8()) == 0;
    }

    // 何も移さなかった: 確保した名前を取り消す。ただし、まだ自分の空のファイルである場合だけ。ほかのものは残す
    if (! moved && stillOurs())
        ::unlink (toPath.toRawUTF8());

    ::close (placeholder);
    return moved ? PublishResult { Status::ok, {} } : cannot();
}

PublishResult SafeFileWriter::publishAsNew()
{
    if (! finished || failed || published)
        return notReady();

    auto result = moveFileAsNew (temporary, target);
    published = result.wasOk();
    return result;
}

PublishResult SafeFileWriter::publishReplacing (const FileStamp& agreed)
{
    if (! finished || failed || published)
        return notReady();

    using Status = PublishResult::Status;
    const auto targetPath = target.getFullPathName();
    const auto changed = [this]
    {
        return PublishResult { Status::targetChanged, target.getFileName() + " was changed or removed by something else in the meantime, so it was "
                                                                             "not replaced. Nothing was written." };
    };

    if (! agreed.exists)
        return changed();

    // ロックは、置き換えられるファイルに掛ける: 同じファイルを置き換えようとしている別の POLYBRISK はここで待ち、
    // そのあと、名前が確認をもらったときとは別のファイルを指していることに気づく
    const int existing = ::open (targetPath.toRawUTF8(), O_RDONLY | O_CLOEXEC);

    if (existing < 0)
        return errno == ENOENT ? changed()
                               : PublishResult { Status::failed, target.getFileName() + " could not be opened, so it was not replaced." };

    PublishResult result;

    if (const int error = lockExclusively (existing, fileFaults().lockWaitMilliseconds.load()); error != 0)
    {
        result = { Status::failed, target.getFileName() + (lockIsUnsupported (error) ? " is on a disk without file locks, so it cannot be replaced safely. "
                                                                                       "Nothing was changed; save under a new name instead."
                                                                                     : " is in use, so it was not replaced. Nothing was changed.") };
    }
    else
    {
        struct stat locked, named;

        if (::fstat (existing, &locked) != 0 || ::lstat (targetPath.toRawUTF8(), &named) != 0
            || ! sameFile (locked, named) || stampOf (named) != agreed)
        {
            result = changed();
        }
        else if (fileFaults().failRename.load() || ::rename (pathOf (temporary), targetPath.toRawUTF8()) != 0)
        {
            result = { Status::failed, "The file could not be saved to " + targetPath };
        }
        else
        {
            published = true;
            result = { Status::ok, {} };
        }
    }

    ::close (existing);     // ロックを放す
    return result;
}

PublishResult SafeFileWriter::publishOver()
{
    if (! finished || failed || published)
        return notReady();

    // rename(2) は、1 回の操作で新しいファイルを置くか、古いファイルを残すかのどちらか
    if (fileFaults().failRename.load() || ::rename (pathOf (temporary), pathOf (target)) != 0)
        return { PublishResult::Status::failed, "The file could not be saved to " + target.getFullPathName() };

    published = true;
    return { PublishResult::Status::ok, {} };
}

PublishResult writeFile (const juce::File& target, const void* data, size_t numBytes, PublishMode mode)
{
    SafeFileWriter writer (target);
    writer.write (data, numBytes);

    if (const auto finished = writer.finish(); finished.failed())
        return { PublishResult::Status::failed, finished.getErrorMessage() };

    if (fileFaults().beforePublish)
        fileFaults().beforePublish (target);

    return mode == PublishMode::asNew ? writer.publishAsNew() : writer.publishOver();
}

//==============================================================================
FolderLock::FolderLock (const juce::File& folder, const juce::String& what)
{
    const auto nothingChanged = juce::String ("; nothing was changed.");

    // (2 つのインスタンスが同時にフォルダーを作ると、片方は失敗と言われるが、フォルダーはできている)
    if (! folder.isDirectory() && folder.createDirectory().failed() && ! folder.isDirectory())
    {
        reason = what + " could not be created" + nothingChanged;
        return;
    }

    handle = ::open (pathOf (folder.getChildFile (".lock")), O_RDWR | O_CREAT | O_CLOEXEC, 0644);

    if (handle < 0)
    {
        reason = what + " cannot be written to" + nothingChanged;
        return;
    }

    const int error = lockExclusively (handle, fileFaults().lockWaitMilliseconds.load());

    if (error == 0)
    {
        held = true;

        if (fileFaults().whileFolderLocked)
            fileFaults().whileFolderLocked();

        return;
    }

    if (error == EWOULDBLOCK)
        reason = what + " is in use by another POLYBRISK" + nothingChanged + " Please try again.";
    else if (lockIsUnsupported (error))
        reason = what + " is on a disk without file locks, so it cannot be changed safely" + nothingChanged;
    else if (error == ENOLCK)
        reason = "The system has no file lock to spare at the moment" + nothingChanged + " Please try again.";
    else
        reason = what + " could not be locked (error " + juce::String (error) + ")" + nothingChanged;
}

FolderLock::~FolderLock()
{
    if (handle >= 0)
        ::close (handle);       // ロックを放す。ファイル自体は残る
}

} // namespace polybrisk::files
