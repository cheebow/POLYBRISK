#pragma once

#include <juce_core/juce_core.h>

#include <cstdint>

/** ファイルのテスト (SafeFileTests、KitFilesTests、PresetWindowsTests) が使う、OS に依存する小道具 (M11.1-4b)。

    テストの期待値 (何が起きたら合格か) は、それぞれのテストにあり、OS で変わらない。ここにあるのは、その準備に使う
    OS の操作だけ。実装は OS ごとに 1 ファイル:
      TestOsPosix.cpp    macOS (と、ほかの POSIX)。この分離の前に、テストに直接書いてあった呼び出しと同じ
      TestOsWindows.cpp  Windows */
namespace polybrisk::test::os
{

/** 失敗の注入 (FileFaults::lockError) に入れる、この OS の値。テストは POSIX の名前 (ENOTSUP など) で書く。
    POSIX では posixError そのもの。Windows では、意味が同じ GetLastError() の値 (Kit の Windows の実装が見分けるもの):
    EWOULDBLOCK = ERROR_LOCK_VIOLATION、ENOTSUP = ERROR_NOT_SUPPORTED、EOPNOTSUPP = ERROR_INVALID_FUNCTION、
    ENOLCK = ERROR_NO_SYSTEM_RESOURCES、EIO = ERROR_IO_DEVICE、EBADF = ERROR_INVALID_HANDLE、EACCES = ERROR_ACCESS_DENIED。
    表にない値は 0 (何も注入しない: それに頼るテストは失敗する。期待値を緩めない)。 */
int nativeError (int posixError) noexcept;

/** Kit を通さずに、フォルダーのロックと同じものを取る: 鍵ファイルを自分で開き、OS のロックを待たずに試す。
    別の開いたファイルなので、同じプロセスの中でも、別のプロセス (POSIX では 0.1.0 / 0.1.1 の版) と同じように競合する。
    POSIX: open と flock (LOCK_EX | LOCK_NB)。Windows: CreateFileW と LockFileEx (先頭の 1 バイト、排他、待たない)。 */
class RawFileLock
{
public:
    explicit RawFileLock (const juce::File& lockFile);
    ~RawFileLock();

    bool opened() const noexcept    { return handle != -1; }
    bool held() const noexcept      { return locked; }

private:
    std::intptr_t handle = -1;
    bool locked = false;

    JUCE_DECLARE_NON_COPYABLE (RawFileLock)
};

/** あるあいだ、ファイルを開けなくする (名前とファイルの情報は調べられる)。
    POSIX: 権限を 0 にする (終わりに 0644 へ戻す)。Windows: ほかに共有を許さずに開いたままにする (終わりに閉じる)。 */
class UnopenableFile
{
public:
    explicit UnopenableFile (const juce::File& file);
    ~UnopenableFile();

    /** このプロセスが、実際に開けなくなっているか (POSIX の root は、権限がなくても開ける)。 */
    bool effective() const;

private:
    juce::File file;
    std::intptr_t handle = -1;

    JUCE_DECLARE_NON_COPYABLE (UnopenableFile)
};

/** Kit の新規作成が、このフォルダーのディスクでハードリンクの段を使うか。
    POSIX: 実際に link(2) を試す (exFAT、FAT32 では false)。Windows: 常に false (Kit の Windows の実装にこの段はない)。 */
bool kitUsesHardLinksIn (const juce::File& folder);

/** file をほかのソフトが開いているのと同じ状態にする (Windows だけ意味がある。POSIX では何もしない: 開いたファイルも置き換えられる)。
    shareDelete が false なら、名前の変更・置き換え・削除を許さない開き方 (共有違反になる)。 */
class OpenedElsewhere
{
public:
    OpenedElsewhere (const juce::File& file, bool shareDelete);
    ~OpenedElsewhere();
    void close();

private:
    std::intptr_t handle = -1;

    JUCE_DECLARE_NON_COPYABLE (OpenedElsewhere)
};

/** このプロセスの引数 (実行ファイルの名前を除く)。Windows の main の argv は ANSI のコードページなので、日本語を含むパスが
    壊れる: システムから UTF-16 のコマンドラインをもらう。POSIX では argv (UTF-8) のまま。 */
juce::StringArray commandLineArguments (int argc, char** argv);

/** メッセージスレッドで、溜まっている非同期の呼び出しを milliseconds のあいだ処理する (テストのプログラムはメッセージループを
    回していない)。macOS: CFRunLoopRunInMode。Windows: このスレッドのメッセージを取り出して配る。 */
void runMessageLoopFor (int milliseconds);

} // namespace polybrisk::test::os
