#include "state/SafeFile.h"

#if POLYBRISK_FILE_FAULTS
 #include "state/SafeFileFaults.h"
#endif

namespace polybrisk::files
{

namespace
{
std::string pathOf (const juce::File& file)     { return file.getFullPathName().toStdString(); }

int lockWait()
{
   #if POLYBRISK_FILE_FAULTS
    return fileFaults().lockWaitMilliseconds.load();
   #else
    return lockWaitMilliseconds;
   #endif
}

void beforePublish ([[maybe_unused]] const juce::File& target)
{
   #if POLYBRISK_FILE_FAULTS
    if (fileFaults().beforePublish)
        fileFaults().beforePublish (target);
   #endif
}

PublishResult notWritten()      { return { PublishResult::Status::failed, "The file could not be written." }; }

PublishResult cannotSave (const juce::File& target)
{
    return { PublishResult::Status::failed, "The file could not be saved to " + target.getFullPathName() };
}

/** 新しい名前を与える操作 (Kit の publishAsNew / moveFileAsNew) の結果を、0.1.1 の文面で。 */
PublishResult toldAsNew (const kit::Result& r, const juce::File& target)
{
    if (r.ok())
        return { PublishResult::Status::ok, {} };

    if (r.status == kit::Status::targetExists)
        return { PublishResult::Status::targetExists, "A file with this name already exists: " + target.getFullPathName() };

    return cannotSave (target);
}
} // namespace

FileStamp stampOf (const juce::File& file)
{
    return FileStamp::of (pathOf (file));
}

//==============================================================================
SafeFileWriter::SafeFileWriter (const juce::File& targetToUse)
    : target (targetToUse), writer (pathOf (targetToUse), kit::WriterOptions { temporaryPrefix })
{
}

SafeFileWriter::~SafeFileWriter() = default;    // 公開していなければ、Kit が自分の一時ファイルだけを消す

bool SafeFileWriter::openedOk() const noexcept
{
    return writer.isOpen() || finishedOnce;
}

bool SafeFileWriter::write (const void* data, size_t numBytes)
{
    return writer.write (data, numBytes);
}

juce::Result SafeFileWriter::finish()
{
    // 0.1.1 と同じ: 2 回目からは、失敗の理由を繰り返さない (一時ファイルを作れなかった場合を除く)
    const bool again = finishedOnce;
    const auto done = writer.finish();
    finishedOnce = true;
    finishFailed = ! done.ok();

    if (done.ok())
        return juce::Result::ok();

    if (done.stage == kit::Stage::createTemporary)
        return juce::Result::fail ("The file could not be created in " + target.getParentDirectory().getFullPathName());

    return juce::Result::fail (again ? "The file could not be written." : "The file could not be written (is the disk full?).");
}

PublishResult SafeFileWriter::publishAsNew()
{
    if (! finishedOnce || finishFailed || published)
        return notWritten();

    beforePublish (target);

    // 1 回の操作で「なければ作る」ができないディスクでは、名前を確保してから移す (0.1.1 と同じ。moveFileAsNew)
    const auto result = toldAsNew (writer.publishAsNew (kit::NewFileGuarantee::cooperative), target);
    published = result.wasOk();
    return result;
}

PublishResult SafeFileWriter::publishReplacing (const FileStamp& agreed)
{
    if (! finishedOnce || finishFailed || published)
        return notWritten();

    beforePublish (target);

    // ロックは、置き換えられるファイルに掛ける: 同じファイルを置き換えようとしている別の POLYBRISK はここで待ち、
    // そのあと、名前が確認をもらったときとは別のファイルを指していることに気づく
    const auto r = writer.publishReplacing (agreed, lockWait());
    const auto name = target.getFileName();
    using Status = PublishResult::Status;

    switch (r.status)
    {
        case kit::Status::ok:
            published = true;
            return { Status::ok, {} };

        case kit::Status::targetChanged:
            return { Status::targetChanged, name + " was changed or removed by something else in the meantime, so it was not replaced. Nothing was written." };

        case kit::Status::lockUnsupported:
            return { Status::failed, name + " is on a disk without file locks, so it cannot be replaced safely. Nothing was changed; save under a new name instead." };

        case kit::Status::lockTimeout:
        case kit::Status::lockUnavailable:
        case kit::Status::lockRecursive:
        case kit::Status::targetExists:
        case kit::Status::unsupported:
        case kit::Status::ioError:
            break;
    }

    if (r.stage == kit::Stage::check)
        return { Status::failed, name + " could not be opened, so it was not replaced." };

    if (r.stage == kit::Stage::lock)
        return { Status::failed, name + " is in use, so it was not replaced. Nothing was changed." };

    return cannotSave (target);
}

PublishResult SafeFileWriter::publishOver()
{
    if (! finishedOnce || finishFailed || published)
        return notWritten();

    beforePublish (target);

    // rename(2) は、1 回の操作で新しいファイルを置くか、古いファイルを残すかのどちらか
    if (! writer.publishOver().ok())
        return cannotSave (target);

    published = true;
    return { PublishResult::Status::ok, {} };
}

PublishResult writeFile (const juce::File& target, const void* data, size_t numBytes, PublishMode mode)
{
    SafeFileWriter writer (target);
    writer.write (data, numBytes);

    if (const auto finished = writer.finish(); finished.failed())
        return { PublishResult::Status::failed, finished.getErrorMessage() };

    return mode == PublishMode::asNew ? writer.publishAsNew() : writer.publishOver();
}

PublishResult moveFileAsNew (const juce::File& from, const juce::File& to)
{
    return toldAsNew (kit::moveFileAsNew (pathOf (from), pathOf (to), kit::NewFileGuarantee::cooperative), to);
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

    lock = std::make_unique<kit::FolderLock> (pathOf (folder), lockFileName, lockWait());

    if (lock->held())
    {
        held = true;

       #if POLYBRISK_FILE_FAULTS
        if (fileFaults().whileFolderLocked)
            fileFaults().whileFolderLocked();
       #endif

        return;
    }

    const auto& r = lock->outcome();

    switch (r.status)
    {
        case kit::Status::lockTimeout:
        case kit::Status::lockRecursive:    // 0.1.1 では、同じスレッドの 2 つ目も 3 秒待ってからこう言った (いまは待たない)
            reason = what + " is in use by another POLYBRISK" + nothingChanged + " Please try again.";
            break;

        case kit::Status::lockUnsupported:
            reason = what + " is on a disk without file locks, so it cannot be changed safely" + nothingChanged;
            break;

        case kit::Status::lockUnavailable:
            reason = "The system has no file lock to spare at the moment" + nothingChanged + " Please try again.";
            break;

        case kit::Status::ok:
        case kit::Status::targetExists:
        case kit::Status::targetChanged:
        case kit::Status::unsupported:
        case kit::Status::ioError:
            // 失敗したものは、Kit が段階で分ける (K-2)。0.1.1 と同じく、鍵ファイルを開けない (その時点でフォルダーが
            // 消えていた場合も) ときは「書き込めない」、それ以外は errno を添えて「ロックできない」
            if (r.status == kit::Status::ioError && (r.stage == kit::Stage::lockFile || r.stage == kit::Stage::lockFolder))
                reason = what + " cannot be written to" + nothingChanged;
            else
                reason = what + " could not be locked (error " + juce::String (r.systemError) + ")" + nothingChanged;
            break;
    }

    lock.reset();
}

FolderLock::~FolderLock() = default;    // Kit のロックが flock を放す。".lock" は残る

//==============================================================================
#if POLYBRISK_FILE_FAULTS
// 製品のバイナリーに注入口がないことの確認 (tests/no_file_faults.sh) が、これを探す
extern "C" __attribute__ ((used)) const char polybriskFileFaultsMarker[] = "polybrisk-file-faults-built-in";

FileFaults& fileFaults()
{
    static FileFaults faults;
    return faults;
}

void FileFaults::reset()
{
    kit.reset();
    lockWaitMilliseconds = files::lockWaitMilliseconds;
    whileFolderLocked = nullptr;
    beforePublish = nullptr;
}
#endif

} // namespace polybrisk::files
