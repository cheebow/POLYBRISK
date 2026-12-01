#pragma once

#include <juce_core/juce_core.h>

#include <atomic>
#include <functional>

/** すでにあるファイルを壊さずに書くための部品 (LEGACY-005 / LEGACY-012)。
    プリセット、設定 (settings.json)、Export、開発ツールの出力は、すべて SafeFileWriter を通す:

      1. 書く先と同じフォルダーに、この書き手だけの一時ファイルを O_EXCL で作る。同じ名前のファイルが既にあれば
         (ほかのインスタンスのものでも、何であっても) 開かず、消さず、別の名前を試す。
      2. 書き込み、最後のフラッシュ (fsync)、クローズの結果を、すべて確かめる。
      3. そのあとで初めて、1 回の操作で本来の名前を与える: 新しいファイルとして (何も置き換えない。どこまで確実かは
         ディスクによる。moveFileAsNew を参照)、または呼び出し側が特定したファイルの代わりとして。
      4. どこで失敗しても、消すのはこの書き手の一時ファイルだけで、書く先は元のまま。

    コピーへのフォールバックはない (途中で失敗したコピーは、正常だったファイルを壊れたファイルに変える)。
    メッセージスレッドなど、待ってよいスレッドから使う。オーディオスレッドからは使わない。 */
namespace polybrisk::files
{

/** ある時点で、その名前が指していたファイル。置き換えの確認をもらった時点で記録し、置き換える瞬間にもう一度照合する。 */
struct FileStamp
{
    bool exists = false;
    juce::uint64 device = 0, inode = 0;
    juce::int64 size = 0, modifiedSeconds = 0, modifiedNanoseconds = 0;

    static FileStamp of (const juce::File& file);

    bool operator== (const FileStamp& other) const noexcept
    {
        return exists == other.exists && device == other.device && inode == other.inode && size == other.size
               && modifiedSeconds == other.modifiedSeconds && modifiedNanoseconds == other.modifiedNanoseconds;
    }

    bool operator!= (const FileStamp& other) const noexcept    { return ! (*this == other); }
};

struct PublishResult
{
    enum class Status
    {
        ok,
        targetExists,       // 新しいファイルとして作ろうとしたが、その名前のファイルがある
        targetChanged,      // 置き換えようとしたファイルが、確認をもらったときのファイルではなくなっている
        failed
    };

    Status status = Status::failed;
    juce::String message;

    bool wasOk() const noexcept                 { return status == Status::ok; }
    juce::Result toResult() const               { return wasOk() ? juce::Result::ok() : juce::Result::fail (message); }
};

class SafeFileWriter
{
public:
    /** target と同じフォルダー (存在していること) に、一時ファイルを作る。 */
    explicit SafeFileWriter (const juce::File& target);

    /** 公開されなかった一時ファイルを消す。 */
    ~SafeFileWriter();

    bool openedOk() const noexcept              { return handle >= 0 || finished; }

    /** 一時ファイルへ追記する。失敗は覚えておき、finish() が報告する。 */
    bool write (const void* data, size_t numBytes);

    /** ディスクへ書き出して閉じる。ここまでに何か失敗していれば失敗を返す。 */
    juce::Result finish();

    /** その名前のファイルが何もないときに限って、名前を与える。 */
    PublishResult publishAsNew();

    /** 書く先が、確認をもらったときのファイルのままなら置き換える。照合と置き換えのあいだ、ほかのインスタンスや
        プロセスの書き手は、そのファイルに掛けたロックで待たせる。 */
    PublishResult publishReplacing (const FileStamp& agreed);

    /** その名前にあるものを置き換える。FolderLock を持ち、その中で置き換える対象を確かめた呼び出し側だけが使う。 */
    PublishResult publishOver();

private:
    bool writeAll (const void* data, size_t numBytes);
    PublishResult notReady() const;

    juce::File target, temporary;
    int handle = -1;
    bool failed = false, finished = false, published = false;
    juce::int64 bytesWritten = 0;

    JUCE_DECLARE_NON_COPYABLE (SafeFileWriter)
};

/** 一時ファイルに全部書き、確かめてから公開するまでを 1 回で行う。 */
enum class PublishMode { asNew, overUnderLock };
PublishResult writeFile (const juce::File& target, const void* data, size_t numBytes, PublishMode mode);

/** ファイルに別の名前 (同じフォルダー、または同じディスクの中) を与える。その名前のファイルが何もないときに限る。
    「限る」の強さはディスクによる:

      - APFS、HFS+、FAT32: 改名と拒否が 1 回の操作 (renamex_np の RENAME_EXCL)。だれが書いていても、何も置き換えない。
      - それがなく、ハードリンクがあるディスク: link(2)。名前が使われていれば失敗する。保証は同じ。
      - どちらもないディスク (exFAT、一部のネットワーク共有): 空のファイルを O_EXCL で作って名前を確保し、ロックし、
        移す直前に、その名前がまだ自分の空のファイルを指していることを確かめる。ほかの POLYBRISK は確実に排除できる。
        ロックを取らないプログラムが、確認と移動のあいだ (システムコール 1 つ分) に、確保したファイルを自分のファイルに
        差し替えた場合は、そのファイルを置き換えてしまう。この窓は、そうしたディスクでは閉じられない。

    意図してファイルを置き換える場合 (publishReplacing) にも、同じ限界がある: 照合と改名は 2 つの操作で、
    そのあいだ待たせられるのは、ロックを取るプログラムだけ。 */
PublishResult moveFileAsNew (const juce::File& from, const juce::File& to);

/** すべてのインスタンスとプロセス (製品版と「POLYBRISK Dev」、Standalone とホスト) が、1 つのフォルダーを共有する。
    フォルダーの中身を変えるときは、必ずこの順で行う: フォルダーのロックを取る (ほかは待つ) → フォルダーを読み直す →
    いまある中身から判断する → 書く → ロックを放す。ロックは、フォルダーの中の ".lock" というファイルへの助言ロック
    (flock)。開いたファイルに属するので、1 つのホストの中の 2 つのインスタンスも、2 つのプログラムと同じように
    排他される。プログラムが異常終了すれば、システムが放す。

    ロックを取れなければ、何も変えてはいけない: held が false で、reason に理由が入る (読むだけならロックは要らない)。
    ".lock" はフォルダーに残り続ける (使用中に消すと、2 つの書き手がそれぞれ「その」ロックを持てることになる)。
    1 つのスレッドが同じフォルダーのロックを 2 つ同時に持とうとしてはいけない (2 つ目は待ったあと失敗する)。 */
class FolderLock
{
public:
    /** what: メッセージでのフォルダーの呼び方 ("The preset folder")。 */
    FolderLock (const juce::File& folder, const juce::String& what);
    ~FolderLock();

    bool held = false;
    juce::String reason;

private:
    int handle = -1;

    JUCE_DECLARE_NON_COPYABLE (FolderLock)
};

/** わざと失敗させるための口。テスト専用: プラグインはどれも設定せず、既定値のままなら何もしない。 */
struct FileFaults
{
    std::atomic<juce::int64> failWriteAfterBytes { -1 };    // ファイルにこのバイト数が入ったら、書き込みが失敗する
    std::atomic<bool> failSync { false };
    std::atomic<bool> failClose { false };
    std::atomic<bool> failRename { false };                 // ファイルに名前を与える操作
    std::atomic<int> temporaryNameCollisions { 0 };         // この回数だけ、一時ファイル名に ".polybrisk-collision.tmp" を使う
    std::atomic<int> lockError { 0 };                       // ロックを試みる代わりに報告する errno
    std::atomic<int> lockWaitMilliseconds { 3000 };         // ほかの書き手がロックを持っているときに待つ時間
    std::atomic<bool> noExclusiveRename { false };          // それがないディスクのように振る舞う...
    std::atomic<bool> noHardLinks { false };                // ...ハードリンクもないディスクのように
    std::atomic<bool> failUnlinkAfterLink { false };        // 新しい名前を付けたあと、古い名前を消せない
    std::function<void()> beforeFinalRename;                // 名前を確保してから、ファイルをそこへ移すまでのあいだに呼ばれる
    std::function<void()> whileFolderLocked;                // フォルダーのロックを取った直後に呼ばれる
    std::function<void (const juce::File&)> beforePublish;  // writeFile が、書き終えたファイルに名前を与える直前に呼ばれる

    void reset();
};

FileFaults& fileFaults();

} // namespace polybrisk::files
