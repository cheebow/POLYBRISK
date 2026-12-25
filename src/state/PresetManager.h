#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include "state/HostNotifier.h"
#include "state/MetaState.h"

#include <functional>
#include <vector>

namespace cheebow::audio::files
{
struct FileStamp;   // state/SafeFile.h (CheebowAudioKit SDK)
}

namespace polybrisk
{

/** 保存の結果。 */
struct PresetSaveResult
{
    enum class Status
    {
        saved,
        needsConfirmation,  // 置き換えることになる User プリセットがあり、ユーザーがそう言ったときだけ置き換えてよい
        failed
    };

    /** needsConfirmation の理由。 */
    enum class Why
    {
        none,
        nameTaken,          // 同じ名前の User プリセットが既にある (このインスタンスが読み込んだ・保存したものではない)
        cameWithProject,    // いまの音色はプロジェクト (ホストの状態) から来た。ファイルの中身は、それと同じとは限らない
        changedElsewhere    // このインスタンスが読み込んだ・保存したあとに、別の POLYBRISK がファイルを変更した
    };

    Status status = Status::failed;
    Why why = Why::none;
    juce::String message;       // failed: 何が起きたか (何も変更していない)。needsConfirmation: 画面に出す確認の文
    juce::String name;          // saved: 保存した音色の名前。needsConfirmation: 置き換えることになる音色の名前

    /** saved: いま書いた版。needsConfirmation: 置き換えることになる版 (これを PresetSaveIntent に入れて返すと
        「ちょうどこの版を置き換える」という意味になる)。 */
    juce::String revision;

    /** failed: いまの音色は、上書きできる User プリセットではない (Factory、または未保存)。Save As を使う。 */
    bool notAUserPreset = false;

    bool wasOk() const noexcept                     { return status == Status::saved; }
    bool failed() const noexcept                    { return ! wasOk(); }   // 理由が何であれ、保存していない
    bool needsConfirmation() const noexcept         { return status == Status::needsConfirmation; }
    const juce::String& getErrorMessage() const noexcept { return message; }
};

/** 保存が、プリセットのどの版を置き換えてよいか。 */
struct PresetSaveIntent
{
    /** 呼び出し側が、わかったうえで置き換える版 (PresetSaveResult::revision)。空なら、このインスタンスが
        自分で読み込んだ・保存した版だけを、確認なしで置き換える。 */
    juce::String replaceRevision;

    /** ユーザーに確認を取った直後なら true。そのあいだに変更された・消えたプリセットは、もう一度の確認ではなくエラーにする。 */
    bool confirmedByUser = false;
};

/** プリセットの一覧・読込・保存 (SPEC §11)。メッセージスレッド専用。
    - Factory: バイナリに組み込んだ JSON (読み取り専用)。
    - User: ~/Library/Application Support/POLYBRISK/Presets/User/ の .json
      (Windows: %APPDATA%\CHEEBOW\POLYBRISK\Presets\User\。フォルダーの中の構成は同じ)
    - お気に入りと Performance Lock はユーザー設定側 (settings.json) に保存し、プリセットファイルには含めない。

    User のフォルダーと設定ファイルは、動いているすべての POLYBRISK (1 つのホストの中の複数のインスタンス、
    ほかのホスト、Standalone、製品版と「POLYBRISK Dev」) が共有する。ここに持っている一覧は、最後に見たときの写しに
    すぎない。そのため、一覧だけを根拠にファイルを変えることはしない (LEGACY-005): 変更はどれも、フォルダーのロックを
    取り、フォルダーを読み直し、いまある版を確かめてから行う (files::FolderLock)。プリセットは、呼び出し側が見た版と
    違う版では、置き換えも改名も削除もしない。ロックを取れなければ、何も変えない。
    0.1.0 はロックを取らない (同時に動かしていると、古い側からの上書きは防げない)。 */
class PresetManager final : public juce::ChangeBroadcaster
{
public:
    struct Entry
    {
        /** info.id は「一覧の ID」: 一覧の中で一意で、行の特定・お気に入りの表示に使う。ふつうはファイルに書かれている
            ID (idInFile) と同じ。ファイルに ID がない、または同じ ID のファイルが先にある (手で複製したファイル) ときだけ、
            代用の ID ("user:<拡張子なしのファイル名>") になる。代用の ID は、ID のあるファイルには書き込まない。 */
        PresetInfo info;
        juce::File file;            // User のみ
        int factoryIndex = -1;      // Factory のみ (組み込みリソースの番号)
        juce::String revision;      // User のみ: 最後に見たときの版 (どのファイルの、どの中身か)
        juce::String idInFile;      // User のみ: ファイルに書かれている ID (永続的な ID。ないファイルでは空)
    };

    /** userRoot を省略すると既定の場所 (defaultRoot) を使う。テストでは一時フォルダーを渡す。 */
    PresetManager (juce::AudioProcessorValueTreeState& apvts, MetaState& meta, const juce::File& userRoot = {});

    /** macOS: ~/Library/Application Support/POLYBRISK。Windows: %APPDATA%\CHEEBOW\POLYBRISK。 */
    static juce::File defaultRoot();

    /** テスト専用: userRoot を省略したときに使う場所を差し替える (ユーザーの実際のフォルダーを読まないようにする)。
        プラグインは呼ばない。空の File を渡すと元に戻る。 */
    static void setDefaultRootForTests (const juce::File& root);
    juce::File getUserPresetFolder() const { return root.getChildFile ("Presets").getChildFile ("User"); }

    /** Factory と User を読み直す。壊れたファイルは一覧に入れない。 */
    void rescan();

    /** 設定 (お気に入り・Performance Lock) と一覧を読み直す。ほかのインスタンスでの保存・削除・お気に入りを取り込む。
        ブラウザーを開くときに呼ぶ。 */
    void refresh() { loadSettings(); rescan(); }

    int getNumPresets() const noexcept { return static_cast<int> (entries.size()); }
    const Entry& getEntry (int index) const { return entries[static_cast<size_t> (index)]; }
    int getNumFactoryPresets() const noexcept;

    /** 検索 (名前・説明・タグ・カテゴリ)、カテゴリ、お気に入り、タグで絞り込んだ添字の一覧。
        tags を複数渡すと、そのすべてを持つ音色だけが残る (大文字小文字は区別しない)。 */
    std::vector<int> filter (const juce::String& search, const juce::String& category, bool favouritesOnly,
                             const juce::StringArray& tags = {}) const;
    juce::StringArray getCategories() const;

    /** 音色に付いているタグの一覧。使っている音色が多い順 (同数なら名前順)。表記は最初に見つかったもの。 */
    juce::StringArray getTags() const;

    /** 現在の音色に対応する一覧上の添字 (なければ -1)。 */
    int getCurrentIndex() const;

    juce::Result load (int index);

    /** 空の音色 (Init) にする: すべての設定を既定値に戻し、マクロの割当を消し、Gate を既定のパターンにする。
        音作りの出発点。一覧には載らない (Factory の音色数には数えない)。Output Gain は変えない (D-057)。
        Performance Lock が ON のあいだは、ほかの音色を読むときと同じく、ベンドとビブラートの設定も変えない。 */
    juce::Result loadInit();

    /** 一覧上で delta (+1 / -1) だけ隣のプリセットを読む。端では反対側へ回る。 */
    juce::Result loadAdjacent (int delta);

    /** 現在の音色を User プリセットとして保存する (Save As)。新しい名前なら新しいファイルを作る。
        同じ名前の User プリセットが既にある場合、置き換えるのは intent が示す版だけ: このインスタンスが自分で
        読み込んだ・保存した版なら確認なしで置き換え、そうでなければ何も書かずに needsConfirmation を返す (LEGACY-005)。
        名前は違うのにファイル名が重なる場合 ("A/B" と "AB" など) は、上書きせず別のファイルにする (D-068)。 */
    PresetSaveResult saveUser (const juce::String& name, const juce::String& category, const juce::StringArray& tags,
                               const juce::String& description, const PresetSaveIntent& intent = {});

    /** いまの音色の元になっている User プリセットを、そのファイルへ上書き保存する (ヘッダーの Save)。
        名前からファイルを決め直さないので、同名の別のプリセットを壊さない (D-068)。
        Factory や未保存の音色では失敗する (Save As を使う)。ファイルが、このインスタンスが読み込んだ・保存した版で
        なければ (プロジェクトと一緒に来た音色、別の POLYBRISK が変更したファイル)、needsConfirmation を返す。 */
    PresetSaveResult saveCurrent (const PresetSaveIntent& intent = {});

    /** 一覧にある版 (expectedRevision を渡した場合はその版: 確認を取ったときに見せた版) の User プリセットを消す。
        そのあとで変更された・消えた・名前が変わったプリセットには何もせず、一覧を最新にして、その旨を返す。 */
    juce::Result deleteUser (int index, const juce::String& expectedRevision = {});

    /** 一覧にある版の User プリセットの名前を変える。ほかのプリセットを置き換えることはない。 */
    juce::Result renameUser (int index, const juce::String& newName);

    /** 外部の JSON を検証して User フォルダーへ取り込む。既にあるプリセットを置き換えることはない
        (ファイル名が重なれば番号を付け、ID が重なれば新しい ID を振る)。 */
    juce::Result importFile (const juce::File& source);

    /** 現在の音色を任意の場所へ書き出す。destination に既にファイルがある場合、置き換えるのは
        mayReplaceExisting が true のとき (保存ダイアログが、まさにそのファイルについて確認を取ったとき) だけ。
        そのあいだに別のものに変わっていたら、置き換えない。 */
    juce::Result exportCurrent (const juce::File& destination, bool mayReplaceExisting = false) const;

    /** exportCurrent の、確認をもらった時点のファイル (agreed。files::stampOf で、確認の直後に取ったもの) を渡す形。
        destination が、そのあいだに agreed のファイルでなくなっていたら置き換えない。 */
    juce::Result exportCurrent (const juce::File& destination, bool mayReplaceExisting, const cheebow::audio::files::FileStamp& agreed) const;

    /** 保存ダイアログが返したファイルへ書き出す。拡張子を .json に補う。
        既にあるファイルを置き換えるのは、それが、ダイアログの返した名前のファイルそのものであるときだけ
        (ダイアログが「置き換えますか」と確認したのは、返した名前のファイルだけ): 名前が 1 文字も違わないか、
        綴りは違っても同じ 1 つのファイルを指している場合。大文字小文字を区別するディスクでは、x.JSON と x.json は
        別のファイルなので、置き換えない (juce::File の == は、macOS では大文字小文字を区別しないので使わない)。 */
    juce::Result exportToChosenFile (const juce::File& chosenInDialog) const;

    bool isFavourite (const juce::String& presetId) const { return favourites.contains (presetId); }
    juce::Result setFavourite (const juce::String& presetId, bool shouldBeFavourite);

    bool getPerformanceLock() const noexcept { return performanceLock; }
    juce::Result setPerformanceLock (bool shouldLock);

    /** いまの音色を「このインスタンスが読み込んだ・保存した版」として扱うのをやめる。ホストが状態を復元したときに
        プロセッサーが呼ぶ: プロジェクトの音色は、いまフォルダーにあるファイルと同じとは限らない。
        以後、そのファイルへの保存は確認が要る。 */
    void forgetLoadedRevision();

    /** いまの音色の元になった User プリセットのうち、このインスタンスが読み込んだ・保存した版 (なければ空)。 */
    juce::String getLoadedRevision() const;

    /** 音色全体の入れ替え (プリセットの適用、ホストの状態の復元) と、音色全体の読み出し (ホストの状態の取得、
        プリセットの書き出し) を直列にするロック。プロセッサーと共有する。オーディオスレッドは取らない。
        このロックを持ったまま、ホストを同期的に呼ばない・ファイルを読み書きしない (R-1): ホストへの
        パラメーターの通知は HostNotifier::Deferral で貯め、ロックを離してから渡す。 */
    juce::CriticalSection& getStateLock() noexcept { return stateLock; }

    /** ホストへの通知の中継 (プロセッサーが持つ)。プリセットを適用するとき、通知をロックの外へ回すのに使う。
        設定しなければ、通知はその場で渡る (ホストのいないテスト用)。 */
    void setHostNotifier (HostNotifier* notifier) noexcept { hostNotifier = notifier; }

    /** プリセットを読み込んだ直後に呼ばれる (プロセッサーが Arp の生成ノートを終了させる)。 */
    std::function<void()> onPresetLoaded;

    /** Factory プリセットの JSON テキスト (テスト・検証用)。 */
    static int getNumEmbeddedPresets();
    static juce::String getEmbeddedPresetJson (int index);
    static juce::String getEmbeddedPresetFileName (int index);

    static const juce::StringArray& standardCategories();

private:
    enum class SettingsRead { missing, ok, unreadable };

    /** id: 適用後のプリセット情報に入れる ID (nullptr ならファイルにあった ID のまま)。 */
    struct LoadedFile { juce::String fileName, revision; };

    /** loadedFrom: 適用と同じロック区間で「読み込んだ版」として覚えるファイル (nullptr なら、記録を消す)。 */
    juce::Result loadJson (const juce::String& json, bool factory, const juce::String* id, const LoadedFile* loadedFrom);

    /** idForFile: ファイルに書く ID。空なら info.id。いまの音色の情報 (meta) には、どちらの場合も info.id が入る。 */
    PresetSaveResult writePreset (const juce::File& file, PresetInfo info, bool replacing, const juce::String& idForFile = {});
    juce::File fileForName (const juce::String& name) const;
    bool isInsideUserFolder (const juce::File& file) const;
    bool idInUse (const juce::String& presetId) const;
    static bool refersTo (const Entry& userEntry, const juce::String& presetId);
    static juce::String idToKeepInFile (const Entry& userEntry);
    const Entry* findUserEntry (const juce::File& file) const;
    void rememberLoaded (const juce::String& fileName, const juce::String& revision);
    void clearLoadedRevision();     // 記録だけを消す (音色は入れ替わっていない)
    juce::String ownRevisionOf (const juce::File& file) const;
    SettingsRead loadSettings();
    juce::Result changeSettings (const std::function<bool()>& change);   // ロックを取り、読み直し、変更し、書く
    juce::Result changeSettingsLocked (const std::function<bool()>& change);
    juce::File settingsFile() const { return root.getChildFile ("settings.json"); }

    juce::AudioProcessorValueTreeState& apvts;
    MetaState& meta;
    juce::File root;
    std::vector<Entry> entries;
    juce::StringArray favourites;
    bool performanceLock = false;

    // このインスタンスが自分で読み込んだ・保存した User プリセットのファイル名と版 (なければ空)。stateLock で守る。
    // 状態にもプリセットにも保存しない: プロジェクトを開いた直後は空で、そのファイルへの保存は確認が要る
    juce::String loadedFileName, loadedRevision;

    // 音色全体が入れ替わるたびに進む (プリセットの適用、ホストの状態の復元)。stateLock で守る。
    // 保存のあいだに音色が入れ替わっていたら、保存したファイルを「いまの音色の元」として結び付けない
    std::uint64_t soundGeneration = 0;
    HostNotifier* hostNotifier = nullptr;
    mutable juce::CriticalSection stateLock;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PresetManager)
};

} // namespace polybrisk
