#pragma once

/** ファイルの書き込みに、わざと失敗を起こさせる口 (テスト専用)。
    テストのプログラムだけが、POLYBRISK_FILE_FAULTS=1 (Kit の SafeFile も CHEEBOW_AUDIO_FILE_FAULTS=1) でコンパイルする
    (CMakeLists.txt の polybrisk_tests)。プラグイン、polybrisk_render、polybrisk_qa には入らない
    (CTest polybrisk_no_file_faults が確かめる)。既定値のままなら何もしない。

    名前は 0.1.1 の注入口と同じ。ほとんどは Kit のスイッチ (cheebow/testing/FileFaults.h) への参照で、
    3 つ (待ち時間、ロックを取った直後、名前を与える直前) は POLYBRISK の層のもの。 */
#if ! POLYBRISK_FILE_FAULTS
 #error "state/SafeFileFaults.h is for the test builds (POLYBRISK_FILE_FAULTS=1) only"
#endif

#include "state/SafeFile.h"

#include <cheebow/testing/FileFaults.h>

#include <atomic>
#include <functional>

namespace polybrisk::files
{

struct FileFaults
{
    cheebow::audio::files::testing::FileFaults& kit = cheebow::audio::files::testing::fileFaults();

    std::atomic<std::int64_t>& failWriteAfterBytes = kit.failWriteAfterBytes;   // ファイルにこのバイト数が入ったら、書き込みが失敗する
    std::atomic<bool>& failSync = kit.failSync;
    std::atomic<bool>& failClose = kit.failClose;
    std::atomic<bool>& failRename = kit.failPublish;                   // ファイルに名前を与える操作
    std::atomic<int>& temporaryNameCollisions = kit.temporaryNameCollisions;    // この回数だけ、一時ファイル名に collisionName を使う
    std::atomic<int>& lockError = kit.lockError;                       // ロックを試みる代わりに報告する errno
    std::atomic<bool>& noExclusiveRename = kit.noExclusiveRename;      // それがないディスクのように振る舞う...
    std::atomic<bool>& noHardLinks = kit.noHardLinks;                  // ...ハードリンクもないディスクのように
    std::atomic<bool>& failUnlinkAfterLink = kit.failUnlinkAfterLink;  // 新しい名前を付けたあと、古い名前を消せない
    std::function<void()>& beforeFinalRename = kit.beforeReservedMove; // 名前を確保してから、ファイルをそこへ移すまでのあいだに呼ばれる
    static constexpr const char* collisionName = cheebow::audio::files::testing::FileFaults::collisionName;

    // POLYBRISK の層
    std::atomic<int> lockWaitMilliseconds { files::lockWaitMilliseconds };     // ほかの書き手がロックを持っているときに待つ時間
    std::function<void()> whileFolderLocked;                    // フォルダーのロックを取った直後に呼ばれる
    std::function<void (const juce::File&)> beforePublish;     // SafeFileWriter が、書き終えたファイルに名前を与える直前に呼ばれる (writeFile、Export)

    void reset();
};

FileFaults& fileFaults();

} // namespace polybrisk::files
