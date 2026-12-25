#include "TestOs.h"

#include <cerrno>

#ifndef NOMINMAX
 #define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>

namespace polybrisk::test::os
{

namespace
{
std::intptr_t asNumber (HANDLE h) noexcept   { return h == INVALID_HANDLE_VALUE ? -1 : reinterpret_cast<std::intptr_t> (h); }
HANDLE asHandle (std::intptr_t n) noexcept   { return reinterpret_cast<HANDLE> (n); }
}

int nativeError (int posixError) noexcept
{
    switch (posixError)
    {
        case EWOULDBLOCK:   return ERROR_LOCK_VIOLATION;
        case ENOTSUP:       return ERROR_NOT_SUPPORTED;
        case EOPNOTSUPP:    return ERROR_INVALID_FUNCTION;
        case ENOLCK:        return ERROR_NO_SYSTEM_RESOURCES;
        case EIO:           return ERROR_IO_DEVICE;
        case EBADF:         return ERROR_INVALID_HANDLE;
        case EACCES:        return ERROR_ACCESS_DENIED;
        default:            return 0;
    }
}

RawFileLock::RawFileLock (const juce::File& lockFile)
{
    const HANDLE h = ::CreateFileW (lockFile.getFullPathName().toWideCharPointer(), GENERIC_READ | GENERIC_WRITE,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    handle = asNumber (h);

    if (h != INVALID_HANDLE_VALUE)
    {
        OVERLAPPED range {};    // 先頭の 1 バイト (Kit の FolderLock と同じ範囲)
        locked = ::LockFileEx (h, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &range) != 0;
    }
}

RawFileLock::~RawFileLock()
{
    if (handle != -1)
        ::CloseHandle (asHandle (handle));      // 閉じれば、ロックも外れる
}

UnopenableFile::UnopenableFile (const juce::File& fileToUse) : file (fileToUse)
{
    handle = asNumber (::CreateFileW (file.getFullPathName().toWideCharPointer(), GENERIC_READ, 0 /* 共有を許さない */, nullptr,
                                      OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
}

UnopenableFile::~UnopenableFile()
{
    if (handle != -1)
        ::CloseHandle (asHandle (handle));
}

bool UnopenableFile::effective() const
{
    if (handle == -1)
        return false;

    const HANDLE probe = ::CreateFileW (file.getFullPathName().toWideCharPointer(), GENERIC_READ,
                                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);

    if (probe == INVALID_HANDLE_VALUE)
        return true;

    ::CloseHandle (probe);
    return false;
}

bool kitUsesHardLinksIn (const juce::File&)
{
    return false;
}

OpenedElsewhere::OpenedElsewhere (const juce::File& file, bool shareDelete)
{
    handle = asNumber (::CreateFileW (file.getFullPathName().toWideCharPointer(), GENERIC_READ,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE | (shareDelete ? FILE_SHARE_DELETE : 0u), nullptr,
                                      OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
}

OpenedElsewhere::~OpenedElsewhere()
{
    close();
}

void OpenedElsewhere::close()
{
    if (handle != -1)
        ::CloseHandle (asHandle (handle));

    handle = -1;
}

juce::StringArray commandLineArguments (int, char**)
{
    juce::StringArray arguments;
    int count = 0;

    if (LPWSTR* wide = ::CommandLineToArgvW (::GetCommandLineW(), &count))
    {
        for (int i = 1; i < count; ++i)
            arguments.add (juce::String (wide[i]));

        ::LocalFree (wide);
    }

    return arguments;
}

void runMessageLoopFor (int milliseconds)
{
    const auto end = ::GetTickCount64() + static_cast<ULONGLONG> (milliseconds > 0 ? milliseconds : 0);

    do
    {
        MSG message;

        while (::PeekMessageW (&message, nullptr, 0, 0, PM_REMOVE))
        {
            ::TranslateMessage (&message);
            ::DispatchMessageW (&message);
        }

        ::Sleep (1);
    }
    while (::GetTickCount64() < end);
}

} // namespace polybrisk::test::os
