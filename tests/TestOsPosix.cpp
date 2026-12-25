#include "TestOs.h"

#include <CoreFoundation/CoreFoundation.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace polybrisk::test::os
{

int nativeError (int posixError) noexcept
{
    return posixError;
}

RawFileLock::RawFileLock (const juce::File& lockFile)
{
    const int fd = ::open (lockFile.getFullPathName().toRawUTF8(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    handle = fd;
    locked = fd >= 0 && ::flock (fd, LOCK_EX | LOCK_NB) == 0;
}

RawFileLock::~RawFileLock()
{
    if (handle >= 0)
        ::close (static_cast<int> (handle));
}

UnopenableFile::UnopenableFile (const juce::File& fileToUse) : file (fileToUse)
{
    ::chmod (file.getFullPathName().toRawUTF8(), 0);
}

UnopenableFile::~UnopenableFile()
{
    ::chmod (file.getFullPathName().toRawUTF8(), 0644);
}

bool UnopenableFile::effective() const
{
    const int probe = ::open (file.getFullPathName().toRawUTF8(), O_RDONLY);

    if (probe < 0)
        return true;

    ::close (probe);
    return false;
}

bool kitUsesHardLinksIn (const juce::File& folder)
{
    const auto from = folder.getChildFile ("hard-link-probe-from"), to = folder.getChildFile ("hard-link-probe-to");
    from.replaceWithText ("probe");
    const bool linked = ::link (from.getFullPathName().toRawUTF8(), to.getFullPathName().toRawUTF8()) == 0;
    to.deleteFile();
    from.deleteFile();
    return linked;
}

OpenedElsewhere::OpenedElsewhere (const juce::File&, bool) {}
OpenedElsewhere::~OpenedElsewhere() = default;
void OpenedElsewhere::close() {}

juce::StringArray commandLineArguments (int argc, char** argv)
{
    juce::StringArray arguments;

    for (int i = 1; i < argc; ++i)
        arguments.add (juce::String::fromUTF8 (argv[i]));

    return arguments;
}

void runMessageLoopFor (int milliseconds)
{
    CFRunLoopRunInMode (kCFRunLoopDefaultMode, milliseconds / 1000.0, false);
}

} // namespace polybrisk::test::os
