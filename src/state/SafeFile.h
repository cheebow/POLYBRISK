#pragma once

#include <juce_core/juce_core.h>

#include <cheebow/audio/FolderLock.h>
#include <cheebow/audio/SafeFile.h>

#include <memory>

/** すでにあるファイルを壊さずに書くための部品 (LEGACY-005 / LEGACY-012)。
    プリセット、設定 (settings.json)、Export、開発ツールの出力は、すべてここを通す。

    仕事をするのは CheebowAudioKit SDK の Core (cheebow/audio/SafeFile.h、cheebow/audio/FolderLock.h。
    CMakeLists.txt で完全なコミットに固定):
      1. 書く先と同じフォルダーに、この書き手だけの一時ファイルを O_EXCL で作る。同じ名前のファイルが既にあれば
         (ほかのインスタンスのものでも、何であっても) 開かず、消さず、別の名前を試す。
      2. 書き込み、最後のフラッシュ (fsync)、クローズの結果を、すべて確かめる。
      3. そのあとで初めて、1 回の操作で本来の名前を与える: 新しいファイルとして (何も置き換えない。どこまで確実かは
         ディスクによる。moveFileAsNew を参照)、または呼び出し側が特定したファイルの代わりとして。
      4. どこで失敗しても、消すのはこの書き手の一時ファイルだけで、書く先は元のまま。
    コピーへのフォールバックはない (途中で失敗したコピーは、正常だったファイルを壊れたファイルに変える)。

    ここに残すのは POLYBRISK のもの:
      - juce::File / juce::Result で使う形と、利用者に見せる文面 (0.1.1 と同じ)
      - 鍵ファイル ".lock" と 3 秒の待ち (0.1.0 / 0.1.1 と同じ鍵なので、新旧の版が互いに排他になる)、
        一時ファイルの名前 ".polybrisk-<16 桁の 16 進>.tmp"
      - ロックを取る前にフォルダーを作ること
      - 新しいファイルの保証: 1 回の操作で「なければ作る」ができないディスク (exFAT など) では、空のファイルで名前を
        確保してから移す (Kit の NewFileGuarantee::cooperative)。ただし、その方式の前提 (ほかの書き手を締め出す
        FolderLock) が成り立つとき、つまり、書く先の上のフォルダーの FolderLock をこのスレッドが持っているときだけ
        (ユーザープリセットの保存・名前の変更・取り込み)。ロックの外 (Export、開発ツール) では atomic: そうした
        ディスクでは新しいファイルを作らず、Status::unsupported で断る (0.1.1 はロックの外でも確保して移していた)。
        Export は、断られたら書き出し先のフォルダーの FolderLock を取ってやり直す (PresetManager::exportCurrent。D-095)

    メッセージスレッドなど、待ってよいスレッドから使う。オーディオスレッドからは使わない。 */
namespace polybrisk::files
{
namespace kit = cheebow::audio::files;

/** ある時点で、その名前が指していたファイル (有無、デバイス、inode、サイズ、更新時刻 ns)。置き換えの確認をもらった
    時点で記録し、置き換える瞬間にもう一度照合する (FileStamp::matches)。名前を調べられなかった (権限など) ときは
    unreadable で、どの FileStamp とも一致しない。 */
using FileStamp = kit::FileStamp;

/** file が、いま指しているもの (シンボリックリンクはたどらない)。 */
FileStamp stampOf (const juce::File& file);

inline constexpr const char* lockFileName = ".lock";            // 0.1.0 / 0.1.1 と同じ
inline constexpr int lockWaitMilliseconds = 3000;               // 0.1.0 / 0.1.1 と同じ
inline constexpr const char* temporaryPrefix = ".polybrisk-";   // 一時ファイル: ".polybrisk-<16 桁>.tmp"

struct PublishResult
{
    enum class Status
    {
        ok,
        targetExists,       // 新しいファイルとして作ろうとしたが、その名前のファイルがある
        targetChanged,      // 置き換えようとしたファイルが、確認をもらったときのファイルではなくなっている
        unsupported,        // ロックの外で新しいファイルを作ろうとしたが、ディスクが 1 回の操作の「なければ作る」を持たない
        failed
    };

    Status status = Status::failed;
    juce::String message;

    bool wasOk() const noexcept                 { return status == Status::ok; }
};

class SafeFileWriter
{
public:
    /** target と同じフォルダー (存在していること) に、一時ファイルを作る。 */
    explicit SafeFileWriter (const juce::File& target);

    /** 公開されなかった一時ファイルを消す。 */
    ~SafeFileWriter();

    /** 一時ファイルへ追記する。失敗は覚えておき、finish() が報告する。 */
    bool write (const void* data, size_t numBytes);

    /** ディスクへ書き出して閉じる。ここまでに何か失敗していれば失敗を返す。 */
    juce::Result finish();

    /** その名前のファイルが何もないときに限って、名前を与える。書く先の上のフォルダーの FolderLock をこのスレッドが
        持っていなければ、1 回の操作で「なければ作る」ができるディスクでだけ作る (できなければ Status::unsupported)。 */
    PublishResult publishAsNew();

    /** 書く先が、確認をもらったときのファイル (agreed) のままなら置き換える。agreed は確認をもらった時点で取ったもので、
        確認の後に取り直したものを渡してはいけない。最後の照合 (書く先を開いて flock を取ったあと) より前の変更・削除・
        差し替えは見つけて、置き換えない。最後の照合から置き換えまでのあいだ待たせられるのは、同じファイルに flock を
        取る書き手 (ほかの POLYBRISK の置き換え) だけで、ロックを取らないプログラム (Finder、ほかのソフト) がそのあいだに
        行った変更は防げない (照合と置き換えは 2 つの操作)。 */
    PublishResult publishReplacing (const FileStamp& agreed);

    /** その名前にあるものを置き換える。FolderLock を持ち、その中で置き換える対象を確かめた呼び出し側だけが使う。 */
    PublishResult publishOver();

private:
    juce::File target;
    kit::SafeFileWriter writer;
    bool finishedOnce = false, finishFailed = false, published = false;

    JUCE_DECLARE_NON_COPYABLE (SafeFileWriter)
};

/** 一時ファイルに全部書き、確かめてから公開するまでを 1 回で行う。 */
enum class PublishMode { asNew, overUnderLock };
PublishResult writeFile (const juce::File& target, const void* data, size_t numBytes, PublishMode mode);

/** ファイルに別の名前 (同じフォルダー、または同じディスクの中) を与える。その名前のファイルが何もないときに限る。
    「限る」の強さはディスクによる (Kit の moveFileAsNew):

      - APFS、HFS+: 改名と拒否が 1 回の操作 (renamex_np の RENAME_EXCL)。だれが書いていても、何も置き換えない。
      - それがなく、ハードリンクがあるディスク: link(2)。名前が使われていれば失敗する。保証は同じ。
      - どちらもないディスク (exFAT、一部のネットワーク共有): 空のファイルを O_EXCL で作って名前を確保し、ロックし、
        移す直前に、その名前がまだ自分の空のファイルを指していることを確かめる。ほかの POLYBRISK は確実に排除できる。
        ロックを取らないプログラムが、確認と移動のあいだ (システムコール 1 つ分) に、確保したファイルを自分のファイルに
        差し替えた場合は、そのファイルを置き換えてしまう。この窓は、そうしたディスクでは閉じられない。
        この方式は、to の上のフォルダーの FolderLock をこのスレッドが持っているときだけ使う (ほかの POLYBRISK を確実に
        締め出せるのはロックがあるから)。持っていなければ Status::unsupported で断る。 */
PublishResult moveFileAsNew (const juce::File& from, const juce::File& to);

/** 2 つの名前が、ディスクの上で同じ 1 つのファイルを指しているか (どちらもあり、調べられたときだけ true)。
    大文字小文字を区別しないディスクの "x.JSON" と "x.json" は同じファイル。名前の文字ではなく、ファイルそのもので比べる
    (Kit の FileStamp::sameFileAs: POSIX は装置と inode、Windows はボリュームと 128 ビットのファイル ID)。
    シンボリックリンクはたどらない。 */
bool sameFile (const juce::File& a, const juce::File& b);

/** 同じファイルの名前の綴りだけを変える (大文字小文字を区別しないディスクでの "abc.json" → "ABC.json")。
    from と to が同じファイルを指すと確かめた呼び出し側だけが使う。1 回の名前の変更で、内容には触れない。
    成功したら true (失敗しても、ファイルは元の綴りのまま残る)。 */
bool changeSpelling (const juce::File& from, const juce::File& to);

/** すべてのインスタンスとプロセス (製品版と「POLYBRISK Dev」、Standalone とホスト、0.1.0 / 0.1.1) が、1 つのフォルダーを
    共有する。フォルダーの中身を変えるときは、必ずこの順で行う: フォルダーのロックを取る (ほかは最大 3 秒待つ) →
    フォルダーを読み直す → いまある中身から判断する → 書く → ロックを放す。ロックは、フォルダーの中の ".lock" という
    ファイルへの助言ロック (flock)。開いたファイルに属するので、1 つのホストの中の 2 つのインスタンスも、2 つのプログラムと
    同じように排他される。プログラムが異常終了すれば、システムが放す。フォルダーがなければ作る。

    ロックを取れなければ、何も変えてはいけない: held が false で、reason に理由が入る (読むだけならロックは要らない)。
    ".lock" はフォルダーに残り続ける (使用中に消すと、2 つの書き手がそれぞれ「その」ロックを持てることになる)。
    1 つのスレッドが同じフォルダーのロックを 2 つ同時に持とうとしてはいけない (2 つ目は待たずに失敗する)。
    ロックは、取ったスレッドと別のスレッドで放してよい (Kit K-1)。持っているあいだ、取ったスレッドの新規作成は、
    その下のファイルに協調的な方式 (moveFileAsNew の説明) を使える。

    Windows (M11.1-4b): 仕事をするのは同じ Kit の Windows の実装で、保証は同じ。上の説明の flock は LockFileEx
    (".lock" の先頭の 1 バイト)、rename・renamex_np は開いたハンドルに対する名前の変更、装置と inode はボリュームと
    128 ビットのファイル ID に当たる。読み取り専用の属性のファイルは置き換えない。Windows で使えない名前
    (予約の名前、禁止の文字) を含むパスは、何も開かずに断る (Kit の docs/WINDOWS_FILE_CONTRACT.md)。 */
class FolderLock
{
public:
    /** what: メッセージでのフォルダーの呼び方 ("The preset folder")。 */
    FolderLock (const juce::File& folder, const juce::String& what);
    ~FolderLock();

    bool held = false;
    juce::String reason;

private:
    std::unique_ptr<kit::FolderLock> lock;

    JUCE_DECLARE_NON_COPYABLE (FolderLock)
};

} // namespace polybrisk::files
