#include "state/PresetManager.h"

#include <cheebow/audio/plugin/PresetRevision.h>

#include "PresetData.h"
#include "state/PresetSerializer.h"
#include "state/SafeFile.h"

#include <juce_cryptography/juce_cryptography.h>

#include <cstdio>

namespace polybrisk
{

namespace
{
/** プリセット名からファイル名 (拡張子なし) を作る。フォルダーの外を指せる文字は残さない:
    区切り文字は createLegalFileName が落とす。先頭の "~" (JUCE がホームとして解釈する) と "." (隠しファイル、"..") はここで落とす。 */
juce::String safeFileName (const juce::String& name)
{
    auto cleaned = juce::File::createLegalFileName (name.trim());

    while (cleaned.startsWithChar ('~') || cleaned.startsWithChar ('.') || cleaned.startsWithChar (' '))
        cleaned = cleaned.substring (1);

    cleaned = cleaned.substring (0, 60).trim();

   #if JUCE_WINDOWS
    // Windows で使えない名前 (予約の名前 "CON"・"NUL"・"COM1" など、制御文字) のファイルは作れない (Kit の SafeFile は、
    // そうした名前を開かずに断る)。プリセットの名前はファイルの中にあるので、ファイル名だけを変える: 頭に "_" を足し、
    // それでも使えなければ "Untitled" にする。使えるかどうかは Kit が答える (fileNameIsUsableOnWindows)
    const auto usable = [] (const juce::String& stem)
    {
        return cheebow::audio::files::fileNameIsUsableOnWindows ((stem + ".json").toStdString());
    };

    if (cleaned.isNotEmpty() && ! usable (cleaned))
        cleaned = usable ("_" + cleaned) ? "_" + cleaned : juce::String();
   #endif

    return cleaned.isNotEmpty() ? cleaned : juce::String ("Untitled");
}

/** タグの上限 (読み込み側の parseInfo と同じ: 16 個、各 32 文字)。"|" はホストの状態での区切りなので使わせない。 */
juce::StringArray tidyTags (const juce::StringArray& tags)
{
    juce::StringArray result;

    for (const auto& tag : tags)
    {
        const auto cleaned = tag.removeCharacters ("|").trim().substring (0, 32);

        if (cleaned.isNotEmpty() && result.size() < 16)
            result.addIfNotAlreadyThere (cleaned);
    }

    return result;
}

constexpr int maxUserPresetFiles = 5000;     // これを超える分は一覧に入れない (ホストの起動を止めないため)
constexpr const char* folderName = "The preset folder";

juce::File& defaultRootOverride()
{
    static juce::File root;
    return root;
}

// 版の文字列 ("<内容の SHA-256>:<ファイル名>"、読めないファイルは "unread:...") と、版で決める規則 (置き換えてよいか、
// 見ていた版のままか) は、CheebowAudioKit の cheebow/audio/plugin/PresetRevision.h (Kit 段階 6F-8、D-090)。
// 手順 (ロック、読み直し、書き込み)、ファイルの名前の決め方、文面は POLYBRISK のもの
namespace revisions = cheebow::audio::presets;
using revisions::revisionOf;

/** プリセットファイルを読む。プリセットであり得る大きさ (preset::maxFileBytes) を超えるものは読まない。 */
bool readLimited (const juce::File& file, juce::MemoryBlock& bytes)
{
    return revisions::readLimited (file, preset::maxFileBytes, bytes);
}

juce::String textOf (const juce::MemoryBlock& bytes)
{
    return juce::String::createStringFromData (bytes.getData(), static_cast<int> (bytes.getSize()));
}

/** その名前のファイルの版。プリセットとして読めなくても (大きすぎる・開けない)、何かの版は返す。 */
juce::String revisionOfFile (const juce::File& file)
{
    return revisions::revisionOfFile (file, preset::maxFileBytes);
}

/** 書く前の確認: 読む側が受け付けない大きさ・内容のファイルは書かない。 */
juce::Result checkWritable (const juce::String& json, juce::MemoryBlock& bytes)
{
    bytes.reset();
    bytes.append (json.toRawUTF8(), json.getNumBytesAsUTF8());

    if (static_cast<juce::int64> (bytes.getSize()) > preset::maxFileBytes)
        return juce::Result::fail ("The preset is too large to save.");

    PresetInfo readBack;

    if (preset::parseInfo (json, readBack).failed())
        return juce::Result::fail ("The preset could not be prepared for saving.");

    return juce::Result::ok();
}

PresetSaveResult failure (const juce::String& message)
{
    PresetSaveResult result;
    result.message = message;
    return result;
}

/** 一覧用の代用の ID。ファイルに ID がない、または同じ ID のファイルが先にあるときに、一覧の中だけで使う。 */
juce::String standInIdFor (const juce::File& file)
{
    return "user:" + file.getFileNameWithoutExtension();
}
} // namespace

const juce::StringArray& PresetManager::standardCategories()
{
    // SPEC §11.1 のカテゴリ (Trance Gate は D-042、Bass と Pad / Strings は D-054 で追加)
    static const juce::StringArray categories { "SuperSAW", "Synth Brass", "Stab / Chord Hit", "Bright Poly",
                                                "Synth Pluck", "Lead / Hook", "Bass", "Pad / Strings",
                                                "Octave / Layered", "Trance Gate" };
    return categories;
}

PresetManager::PresetManager (juce::AudioProcessorValueTreeState& state, MetaState& metaState, const juce::File& userRoot)
    : apvts (state), meta (metaState), root (userRoot == juce::File() ? defaultRoot() : userRoot)
{
    loadSettings();
    rescan();
}

void PresetManager::setDefaultRootForTests (const juce::File& rootToUse)
{
    defaultRootOverride() = rootToUse;
}

juce::File PresetManager::defaultRoot()
{
    if (defaultRootOverride() != juce::File())
        return defaultRootOverride();

   #if JUCE_WINDOWS
    // Windows: %APPDATA%\CHEEBOW\POLYBRISK (シリーズ共通の置き場所。M11.1-4b)。userApplicationDataDirectory は、システムに
    // 尋ねた Roaming の AppData (ユーザー名やドライブを決め打ちしない)。"Application Support" は macOS の名前なので作らない
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
               .getChildFile ("CHEEBOW").getChildFile ("POLYBRISK");
   #else
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
               .getChildFile ("Application Support").getChildFile ("POLYBRISK");
   #endif
}

int PresetManager::getNumEmbeddedPresets()
{
    return PresetData::namedResourceListSize;
}

juce::String PresetManager::getEmbeddedPresetJson (int index)
{
    if (index < 0 || index >= PresetData::namedResourceListSize)
        return {};

    int size = 0;
    const char* data = PresetData::getNamedResource (PresetData::namedResourceList[index], size);
    return data != nullptr ? juce::String::fromUTF8 (data, size) : juce::String();
}

juce::String PresetManager::getEmbeddedPresetFileName (int index)
{
    if (index < 0 || index >= PresetData::namedResourceListSize)
        return {};

    return PresetData::originalFilenames[index];
}

int PresetManager::getNumFactoryPresets() const noexcept
{
    int count = 0;
    for (const auto& e : entries)
        count += e.info.factory ? 1 : 0;
    return count;
}

void PresetManager::rescan()
{
    entries.clear();

    for (int i = 0; i < getNumEmbeddedPresets(); ++i)
    {
        Entry entry;

        if (preset::parseInfo (getEmbeddedPresetJson (i), entry.info).wasOk())
        {
            entry.info.factory = true;
            entry.factoryIndex = i;

            if (entry.info.id.isEmpty())
                entry.info.id = "factory:" + getEmbeddedPresetFileName (i);

            entries.push_back (entry);
        }
    }

    const auto folder = getUserPresetFolder();

    if (folder.isDirectory())
    {
        auto files = folder.findChildFiles (juce::File::findFiles, false, "*.json");
        files.sort();       // 読む順をファイル名で固定する (ID が重なったときに、どれが元の ID を持つかが毎回同じになる)
        int scanned = 0;

        for (const auto& file : files)
        {
            if (++scanned > maxUserPresetFiles)
                break;

            // 大きすぎるファイルは読まない (破損・誤配置への備え)
            juce::MemoryBlock bytes;

            if (! readLimited (file, bytes))
                continue;

            Entry entry;

            if (preset::parseInfo (textOf (bytes), entry.info).wasOk())
            {
                entry.info.factory = false;
                entry.file = file;
                entry.revision = revisionOf (file.getFileName(), bytes);
                entry.idInFile = entry.info.id;     // ファイルに書かれている ID。下の代用の ID とは別に持つ

                // ID は一覧の中で一意にする。空、または既にある ID (Factory を書き出して取り込んだコピー、
                // 同じファイルを二度取り込んだもの、手でコピーしたファイル) は、ファイル名から作る。
                // 重なったままだと、現在の音色の特定・前後移動・お気に入りが別の音色を指す (D-068)。
                // これは一覧の中だけの代用の ID: ファイルの ID は idInFile に残し、保存・改名・削除ではそちらを見る
                // (代用の ID をファイルに書くと、元の音色の ID が変わる。独立コードレビュー 2 の L-12)
                if (entry.info.id.isEmpty() || idInUse (entry.info.id))
                    entry.info.id = standInIdFor (file);

                entries.push_back (entry);
            }
        }
    }

    // Factory を先に、カテゴリ (SPEC の順) ごとに並べる。カテゴリ内は、Factory は収録順 (ファイル番号順。
    // 代表の音色を先頭に置ける。D-043)、User は名前の順
    const auto categoryRank = [] (const juce::String& category)
    {
        const int index = standardCategories().indexOf (category);
        return index >= 0 ? index : standardCategories().size();
    };

    std::stable_sort (entries.begin(), entries.end(), [&] (const Entry& a, const Entry& b)
    {
        if (a.info.factory != b.info.factory)
            return a.info.factory;

        const int ra = categoryRank (a.info.category), rb = categoryRank (b.info.category);
        if (ra != rb)
            return ra < rb;

        if (a.info.factory)
            return a.factoryIndex < b.factoryIndex;

        return a.info.name.compareNatural (b.info.name) < 0;
    });

    sendChangeMessage();
}

std::vector<int> PresetManager::filter (const juce::String& search, const juce::String& category, bool favouritesOnly,
                                        const juce::StringArray& tags) const
{
    std::vector<int> result;
    juce::StringArray words;
    words.addTokens (search.toLowerCase(), " \t", "");
    words.removeEmptyStrings();

    for (int i = 0; i < getNumPresets(); ++i)
    {
        const auto& info = entries[static_cast<size_t> (i)].info;

        if (category.isNotEmpty() && info.category != category)
            continue;

        if (favouritesOnly && ! isFavourite (info.id))
            continue;

        bool hasAllTags = true;
        for (const auto& tag : tags)
            hasAllTags = hasAllTags && info.tags.contains (tag, true);

        if (! hasAllTags)
            continue;

        const auto haystack = (info.name + " " + info.description + " " + info.category + " " + info.tags.joinIntoString (" ")).toLowerCase();
        bool matches = true;

        for (const auto& word : words)
            matches = matches && haystack.contains (word);

        if (matches)
            result.push_back (i);
    }

    return result;
}

juce::StringArray PresetManager::getTags() const
{
    juce::StringArray names;
    std::vector<int> counts;

    for (const auto& e : entries)
        for (const auto& tag : e.info.tags)
        {
            const auto trimmed = tag.trim();
            if (trimmed.isEmpty())
                continue;

            const int existing = names.indexOf (trimmed, true);

            if (existing >= 0)
                ++counts[static_cast<size_t> (existing)];
            else
            {
                names.add (trimmed);
                counts.push_back (1);
            }
        }

    std::vector<int> order (static_cast<size_t> (names.size()));
    for (size_t i = 0; i < order.size(); ++i)
        order[i] = static_cast<int> (i);

    std::sort (order.begin(), order.end(), [&] (int a, int b)
    {
        const int ca = counts[static_cast<size_t> (a)], cb = counts[static_cast<size_t> (b)];
        return ca != cb ? ca > cb : names[a].compareIgnoreCase (names[b]) < 0;
    });

    juce::StringArray sorted;
    for (const int i : order)
        sorted.add (names[i]);

    return sorted;
}

juce::StringArray PresetManager::getCategories() const
{
    juce::StringArray categories;

    for (const auto& standard : standardCategories())
        for (const auto& e : entries)
            if (e.info.category == standard)
            {
                categories.addIfNotAlreadyThere (standard);
                break;
            }

    for (const auto& e : entries)
        if (e.info.category.isNotEmpty())
            categories.addIfNotAlreadyThere (e.info.category);

    return categories;
}

int PresetManager::getCurrentIndex() const
{
    const auto current = meta.getPresetInfo();

    if (current.id.isEmpty())
        return -1;

    // このインスタンスが読み込んだ・保存したユーザーのファイルがあれば、ID より先にそのファイルで決める。
    // ファイルを手で複製すると同じ ID のファイルが 2 つでき、一覧は名前の順で先の方 (「Lead copy.json」は「Lead.json」より先)
    // に元の ID を持たせる。ID だけで探すと、現在の音色と Save の対象が複製の方へ移る (独立コードレビュー 1 の M-2)。
    juce::String loaded;
    {
        const juce::ScopedLock sl (stateLock);
        loaded = loadedFileName;
    }

    // ただし、名前が同じでも、いまの音色の ID と結び付かないファイルは別の音色 (読み込んだファイルが消えたあとに、
    // 同じ名前で作られたもの。独立コードレビュー 2 の L-14)。その場合は、下の ID での検索に任せる
    if (loaded.isNotEmpty())
        for (int i = 0; i < getNumPresets(); ++i)
        {
            const auto& entry = entries[static_cast<size_t> (i)];

            if (! entry.info.factory && entry.file.getFileName() == loaded && refersTo (entry, current.id))
                return i;
        }

    for (int i = 0; i < getNumPresets(); ++i)
        if (entries[static_cast<size_t> (i)].info.id == current.id)
            return i;

    // 代用の ID は「その名前のファイル」という意味しか持たない。複製があるあいだに元のファイルを読み込むと、いまの音色の
    // ID は代用の ID になり、プロジェクトにも残る。複製が消えると、元のファイルは一覧でファイルの ID に戻るので、
    // 上の検索では見つからない。その名前のファイルがあれば、それを指す (Save は、読み込んだ版でなければ確認を経る)
    if (current.id.startsWith ("user:"))
        for (int i = 0; i < getNumPresets(); ++i)
        {
            const auto& entry = entries[static_cast<size_t> (i)];

            if (! entry.info.factory && standInIdFor (entry.file) == current.id)
                return i;
        }

    return -1;
}

/** presetId (いまの音色の ID、お気に入りの ID) が、このファイルの音色を指すか。ファイルに書かれている ID、一覧の ID、
    このファイルの代用の ID のどれかであればよい (複製があるあいだは、一覧の ID とファイルの ID が違う)。 */
bool PresetManager::refersTo (const Entry& userEntry, const juce::String& presetId)
{
    return presetId.isNotEmpty()
        && (presetId == userEntry.info.id || presetId == userEntry.idInFile || presetId == standInIdFor (userEntry.file));
}

/** ファイルを書き直す (Save、同名への Save As、改名) ときに、ファイルに入れる ID。ファイルに ID があれば、それを保つ:
    一覧の代用の ID を書くと、元の音色の ID が恒久的に変わり、お気に入りと、その ID を持つプロジェクトとの対応が切れる
    (独立コードレビュー 2 の L-12)。ID のないファイルには、今までどおり一覧の ID (ファイル名から作ったもの) を入れる:
    いまの音色・プロジェクトが持つ ID と同じで、改名のあとも同じ音色として扱える (0.1.0 からの挙動)。 */
juce::String PresetManager::idToKeepInFile (const Entry& userEntry)
{
    return userEntry.idInFile.isNotEmpty() ? userEntry.idInFile : userEntry.info.id;
}

bool PresetManager::idInUse (const juce::String& presetId) const
{
    for (const auto& e : entries)
        if (e.info.id == presetId)
            return true;

    return false;
}

bool PresetManager::isInsideUserFolder (const juce::File& file) const
{
    return file.getParentDirectory() == getUserPresetFolder();
}

const PresetManager::Entry* PresetManager::findUserEntry (const juce::File& file) const
{
    for (const auto& e : entries)
        if (! e.info.factory && e.file.getFileName() == file.getFileName())
            return &e;

    return nullptr;
}

// 読み込んだ版の記録は、ホストのスレッド (状態の復元) からも消される。stateLock で守る
void PresetManager::forgetLoadedRevision()
{
    const juce::ScopedLock sl (stateLock);
    loadedFileName.clear();
    loadedRevision.clear();
    ++soundGeneration;      // プロセッサーが、状態を復元したときに呼ぶ: 音色全体が入れ替わった
}

void PresetManager::clearLoadedRevision()
{
    const juce::ScopedLock sl (stateLock);
    loadedFileName.clear();
    loadedRevision.clear();
}

void PresetManager::rememberLoaded (const juce::String& fileName, const juce::String& revision)
{
    const juce::ScopedLock sl (stateLock);
    loadedFileName = fileName;
    loadedRevision = revision;
}

juce::String PresetManager::getLoadedRevision() const
{
    const juce::ScopedLock sl (stateLock);
    return loadedRevision;
}

juce::String PresetManager::ownRevisionOf (const juce::File& file) const
{
    const juce::ScopedLock sl (stateLock);
    return loadedFileName == file.getFileName() ? loadedRevision : juce::String();
}

juce::Result PresetManager::loadJson (const juce::String& json, bool factory, const juce::String* id, const LoadedFile* loadedFrom)
{
    preset::Parsed parsed;
    const auto result = preset::parse (json, parsed);

    if (result.failed())
        return result;      // 壊れたプリセットでは現在の音色を変えない

    parsed.info.factory = factory;

    if (id != nullptr)
        parsed.info.id = *id;

    // Performance Lock は別のインスタンスが切り替えているかもしれないので、適用の前に読み直す
    loadSettings();

    // ホストへのパラメーターの通知は、ロックを離してから渡す (ロックを持ったままホストを呼ばない。R-1)。
    // ロックより先に作るので、ロックのあとで消える
    HostNotifier::Deferral notifications (hostNotifier);

    {
        // ホストの状態の取得・復元と重ならないようにする (別々の音色の値が混ざった状態を、保存させない・作らない)
        const juce::ScopedLock sl (stateLock);

        if (! preset::apply (parsed, apvts, meta, performanceLock))
            return juce::Result::fail ("Could not apply the preset");

        // 音色の由来は、適用と同じロック区間で書き換える: あいだにホストが状態を復元しても、
        // 復元された音色が「このファイルから読み込んだもの」になることはない (P-5)
        ++soundGeneration;
        loadedFileName = loadedFrom != nullptr ? loadedFrom->fileName : juce::String();
        loadedRevision = loadedFrom != nullptr ? loadedFrom->revision : juce::String();
        notifications.soundReplaced();

        if (onPresetLoaded != nullptr)
            onPresetLoaded();
    }

    return juce::Result::ok();
}

juce::Result PresetManager::load (int index)
{
    if (index < 0 || index >= getNumPresets())
        return juce::Result::fail ("No presets");

    const auto entry = entries[static_cast<size_t> (index)];
    juce::MemoryBlock bytes;

    if (! entry.info.factory && ! readLimited (entry.file, bytes))
        return juce::Result::fail ("The preset file could not be read: " + entry.file.getFileName());

    // 一覧と同じ ID を使う (ファイルに id がない場合のフォールバックを含む)
    // 覚えるのは、いま実際に読んだ版 (一覧を作ったあとに、別のインスタンスが保存しているかもしれない)
    const LoadedFile loadedFrom { entry.file.getFileName(), entry.info.factory ? juce::String() : revisionOf (entry.file.getFileName(), bytes) };
    const auto result = loadJson (entry.info.factory ? getEmbeddedPresetJson (entry.factoryIndex) : textOf (bytes), entry.info.factory, &entry.info.id,
                                  entry.info.factory ? nullptr : &loadedFrom);

    if (result.wasOk())
        sendChangeMessage();

    return result;
}

juce::Result PresetManager::loadInit()
{
    // 項目のないプリセットを読むと、すべて既定値になる (欠落は既定値で補う)。一覧の音色ではないので ID は空
    const juce::String noId;
    const auto result = loadJson (R"({ "schemaVersion": 1, "name": "Init", "parameters": {} })", false, &noId, nullptr);

    if (result.wasOk())
        sendChangeMessage();

    return result;
}

juce::Result PresetManager::loadAdjacent (int delta)
{
    const int count = getNumPresets();

    if (count == 0)
        return juce::Result::fail ("No presets");

    const int current = getCurrentIndex();
    const int next = current < 0 ? (delta >= 0 ? 0 : count - 1) : ((current + delta) % count + count) % count;
    return load (next);
}

juce::File PresetManager::fileForName (const juce::String& name) const
{
    const auto folder = getUserPresetFolder();
    const auto stem = safeFileName (name);
    auto file = folder.getChildFile (stem + ".json");

    // 既にあるファイルが保存先になるのは、中身が同じ名前の音色のときだけ (置き換えてよいかは、呼び出し側が版で決める)。
    // 名前が違う ("A/B" と "AB"、大文字小文字だけ違う、60 文字より先だけ違う)、または読めないファイルなら、番号を付けて避ける。
    const auto holdsThisName = [&name] (const juce::File& candidate)
    {
        PresetInfo existing;
        juce::MemoryBlock bytes;
        return readLimited (candidate, bytes) && preset::parseInfo (textOf (bytes), existing).wasOk() && existing.name == name;
    };

    for (int n = 2; file.exists() && n < 1000; ++n)
    {
        if (holdsThisName (file))
            break;

        file = folder.getChildFile (stem + " (" + juce::String (n) + ").json");
    }

    // 番号つきの名前がすべて別の音色で埋まっている: 別の音色のファイルを保存先として返さない (独立コードレビュー 1 の P-4)
    if (file.exists() && ! holdsThisName (file))
        return {};

    return file;
}

PresetSaveResult PresetManager::writePreset (const juce::File& file, PresetInfo info, bool replacing, const juce::String& idForFile)
{
    // User フォルダーの直下以外には書かない (名前の処理に漏れがあっても、外へは出さない)
    if (! isInsideUserFolder (file))
        return failure ("That name cannot be used");

    juce::String json;
    std::uint64_t writtenGeneration = 0;
    {
        // 書き出すあいだに、ホストの状態の復元やプリセットの読込が割り込まないようにする (ファイルを書くあいだは持たない)
        const juce::ScopedLock sl (stateLock);
        auto written = info;

        if (idForFile.isNotEmpty())
            written.id = idForFile;     // ファイルの ID を保つ。いまの音色の ID (info.id) は、一覧の代用の ID のことがある

        json = preset::toJson (apvts, meta, written);
        writtenGeneration = soundGeneration;
    }

    juce::MemoryBlock bytes;

    if (const auto check = checkWritable (json, bytes); check.failed())
        return failure (check.getErrorMessage());

    // 置き換えは、フォルダーのロックの中で、そこにある版を確かめたあとにだけ行う。新しいプリセットは、何も持っていない名前を取る
    const auto published = files::writeFile (file, bytes.getData(), bytes.getSize(),
                                             replacing ? files::PublishMode::overUnderLock : files::PublishMode::asNew);

    if (published.status == files::PublishResult::Status::targetExists)
        return failure ("Another program created " + file.getFileName() + " a moment ago; nothing was saved. Please try again.");

    if (! published.wasOk())
        return failure ("Could not save " + file.getFileName() + " (is the disk full?). Nothing was changed.");

    PresetSaveResult result;
    result.status = PresetSaveResult::Status::saved;
    result.name = info.name;
    result.revision = revisionOf (file.getFileName(), bytes);

    {
        // ファイルを書いているあいだに音色全体が入れ替わっていたら (ホストが別スレッドで状態を復元した)、いまの音色は
        // 保存したものではない: 名前も「保存済み」の印も「読み込んだ版」も、いまの音色には付けない (P-5)。
        // 保存そのものは済んでいる
        const juce::ScopedLock sl (stateLock);

        if (soundGeneration == writtenGeneration)
        {
            meta.setPresetInfo (info);
            meta.setDirty (false);
            loadedFileName = file.getFileName();
            loadedRevision = result.revision;
        }
    }

    rescan();
    return result;
}

PresetSaveResult PresetManager::saveUser (const juce::String& name, const juce::String& category, const juce::StringArray& tags,
                                          const juce::String& description, const PresetSaveIntent& intent)
{
    const auto trimmed = name.trim().substring (0, 64);

    if (trimmed.isEmpty())
        return failure ("Enter a name");

    // ここから終わりまで: ほかのだれもフォルダーを変えない。判断は、いまのフォルダーの中身から行う
    const files::FolderLock lock (root, folderName);

    if (! lock.held)
        return failure (lock.reason);

    const auto folder = getUserPresetFolder();

    if (! folder.createDirectory())
        return failure ("Could not create the folder: " + folder.getFullPathName());

    rescan();
    const auto file = fileForName (trimmed);

    if (file == juce::File())
        return failure ("Too many preset files are named like \"" + trimmed + "\"; nothing was saved. Please use another name.");

    const bool exists = file.exists();

    PresetInfo info;
    info.name = trimmed;
    info.category = category.trim().substring (0, 64);
    info.description = description.trim().substring (0, 512);
    info.tags = tidyTags (tags);
    info.author = "User";
    info.factory = false;

    if (intent.confirmedByUser && intent.replaceRevision.isNotEmpty())
    {
        // 確認を取ったのは、ある 1 つの版について。そのファイルが消えた・変わったなら、答えはもう当てはまらない
        // (消されたプリセットを、黙って作り直すこともしない)
        const auto agreedFile = folder.getChildFile (revisions::fileNameOfRevision (intent.replaceRevision));

        if (! agreedFile.exists())
            return failure ("\"" + trimmed + "\" was deleted or renamed in another POLYBRISK; nothing was saved. Save again to keep it as a new preset.");

        if (agreedFile != file || revisionOfFile (file) != intent.replaceRevision)
            return failure ("\"" + trimmed + "\" was changed in another POLYBRISK a moment ago; nothing was saved. Save again to decide.");
    }

    if (exists)
    {
        const auto current = revisionOfFile (file);
        const auto own = ownRevisionOf (file);      // このインスタンスが読み込んだ・保存した版 (なければ空)
        const bool isOwn = own.isNotEmpty();
        const auto expected = intent.replaceRevision.isNotEmpty() ? intent.replaceRevision : own;

        const auto decision = revisions::decideReplace (current, expected, intent.confirmedByUser);

        if (decision == revisions::ReplaceDecision::changedSinceAsked)
            return failure ("\"" + trimmed + "\" was changed in another POLYBRISK a moment ago; nothing was saved. Save again to decide.");

        if (decision == revisions::ReplaceDecision::askUser)
        {
            PresetSaveResult result;
            result.status = PresetSaveResult::Status::needsConfirmation;
            result.why = isOwn ? PresetSaveResult::Why::changedElsewhere : PresetSaveResult::Why::nameTaken;
            result.name = trimmed;
            result.revision = current;
            result.message = isOwn ? "\"" + trimmed + "\" was changed in another POLYBRISK since you loaded it. Click Replace to overwrite it."
                                   : "A preset named \"" + trimmed + "\" already exists. Click Replace to overwrite it.";
            return result;
        }

        // 同名を上書きする場合は、そのファイルの ID を引き継ぐ (お気に入りを保つ)。一覧の代用の ID ではなく、
        // ファイルに書かれている ID (L-12)
        if (const auto* entry = findUserEntry (file))
            info.id = idToKeepInFile (*entry);
    }

    if (info.id.isEmpty())
        info.id = juce::Uuid().toDashedString();

    return writePreset (file, info, exists);
}

PresetSaveResult PresetManager::saveCurrent (const PresetSaveIntent& intent)
{
    const auto notOverwritable = []
    {
        auto result = failure ("Not a User preset that can be overwritten");
        result.notAUserPreset = true;
        return result;
    };

    // 未保存の音色 (ID なし) と Factory の音色は、ロックを取るまでもない (Save As を使う)。
    // ID はあるのに一覧にない場合は、別のインスタンスが保存したばかりかもしれないので、読み直してから判断する
    {
        const int listed = getCurrentIndex();

        if (meta.getPresetInfo().id.isEmpty() || (listed >= 0 && entries[static_cast<size_t> (listed)].info.factory))
            return notOverwritable();
    }

    const files::FolderLock lock (root, folderName);

    if (! lock.held)
        return failure (lock.reason);

    rescan();
    const int index = getCurrentIndex();

    if (index < 0)
        return failure ("The preset this sound came from is not in the User folder (it may have been deleted or renamed); "
                        "nothing was saved. Use Save As to keep the sound.");

    if (entries[static_cast<size_t> (index)].info.factory)
        return notOverwritable();

    const auto entry = entries[static_cast<size_t> (index)];
    const auto own = ownRevisionOf (entry.file);    // このインスタンスが読み込んだ・保存した版 (なければ空)
    const bool isOwn = own.isNotEmpty();
    const auto expected = intent.replaceRevision.isNotEmpty() ? intent.replaceRevision : own;

    const auto decision = revisions::decideReplace (entry.revision, expected, intent.confirmedByUser);

    if (decision == revisions::ReplaceDecision::changedSinceAsked)
        return failure ("\"" + entry.info.name + "\" was changed in another POLYBRISK a moment ago; nothing was saved. Save again to decide.");

    if (decision == revisions::ReplaceDecision::askUser)
    {
        PresetSaveResult result;
        result.status = PresetSaveResult::Status::needsConfirmation;
        result.why = isOwn ? PresetSaveResult::Why::changedElsewhere : PresetSaveResult::Why::cameWithProject;
        result.name = entry.info.name;
        result.revision = entry.revision;
        // どのファイルへ書くのかを見せる (同じ名前のファイルが複数あっても、対象がわかる)
        const auto where = " (file \"" + entry.file.getFileName() + "\")";
        result.message = isOwn ? "\"" + entry.info.name + "\"" + where + " was changed in another POLYBRISK since you loaded it. Click Save again to overwrite it."
                               : "The preset \"" + entry.info.name + "\"" + where + " on disk may differ from this sound (the sound came with the project, "
                                 "or the preset was changed elsewhere). Click Save again to overwrite it, or use Save As.";
        return result;
    }

    // いまの音色の ID は変えない (getCurrentIndex が、このファイルを指すと認めた ID。複製があるあいだは、一覧の代用の ID の
    // ことがある)。ファイルには、ファイルに書かれていた ID を保つ (L-12)
    auto info = meta.getPresetInfo();
    info.tags = tidyTags (info.tags);
    info.factory = false;
    return writePreset (entry.file, info, true, idToKeepInFile (entry));
}

juce::Result PresetManager::deleteUser (int index, const juce::String& expectedRevision)
{
    if (index < 0 || index >= getNumPresets() || entries[static_cast<size_t> (index)].info.factory)
        return juce::Result::fail ("Factory presets cannot be deleted");

    const auto seen = entries[static_cast<size_t> (index)];     // ユーザーが見ている版
    const auto expected = expectedRevision.isNotEmpty() ? expectedRevision : seen.revision;

    const files::FolderLock lock (root, folderName);

    if (! lock.held)
        return juce::Result::fail (lock.reason);

    rescan();
    const auto* current = findUserEntry (seen.file);

    const auto version = revisions::compareWithSeen (current != nullptr ? &current->revision : nullptr, expected);

    if (version == revisions::SeenVersion::gone)
        return juce::Result::fail ("\"" + seen.info.name + "\" was already deleted or renamed in another POLYBRISK.");

    if (version == revisions::SeenVersion::changed)
        return juce::Result::fail ("\"" + seen.info.name + "\" was changed in another POLYBRISK; it was not deleted. Please try again.");

    const auto file = current->file;
    const auto presetId = current->info.id;

    if (! file.deleteFile())
        return juce::Result::fail ("Could not delete: " + file.getFullPathName());

    if (ownRevisionOf (file).isNotEmpty())
        clearLoadedRevision();

    rescan();

    // お気に入りからも外す (同じロックの中で。失敗しても、プリセットは消えている)。
    // ただし、その ID の音色がまだ残っていれば外さない: 手で複製したファイルは元と同じ ID を持ち、一覧では名前の順で先の
    // 複製の方がその ID を持つ。複製を消したときに外すと、元の音色のお気に入りが消える (独立コードレビュー 2 の L-13)
    bool stillThere = false;

    for (const auto& e : entries)
        stillThere = stillThere || e.info.id == presetId || (! e.info.factory && e.idInFile == presetId);

    if (! stillThere)
        changeSettingsLocked ([this, &presetId]
        {
            if (! favourites.contains (presetId))
                return false;

            favourites.removeString (presetId);
            return true;
        });

    return juce::Result::ok();
}

juce::Result PresetManager::renameUser (int index, const juce::String& newName)
{
    if (index < 0 || index >= getNumPresets() || entries[static_cast<size_t> (index)].info.factory)
        return juce::Result::fail ("Factory presets cannot be renamed");

    const auto trimmed = newName.trim().substring (0, 64);

    if (trimmed.isEmpty())
        return juce::Result::fail ("Enter a name");

    const auto seen = entries[static_cast<size_t> (index)];

    const files::FolderLock lock (root, folderName);

    if (! lock.held)
        return juce::Result::fail (lock.reason);

    rescan();
    const auto* current = findUserEntry (seen.file);

    const auto version = revisions::compareWithSeen (current != nullptr ? &current->revision : nullptr, seen.revision);

    if (version == revisions::SeenVersion::gone)
        return juce::Result::fail ("\"" + seen.info.name + "\" was deleted or renamed in another POLYBRISK; nothing was changed.");

    if (version == revisions::SeenVersion::changed)
        return juce::Result::fail ("\"" + seen.info.name + "\" was changed in another POLYBRISK; it was not renamed. Please try again.");

    const auto entry = *current;

    // 改名するのが、いまの音色の元のファイルか (ID だけで比べると、複製があるときに別のファイルと取り違える)
    const int currentIndex = getCurrentIndex();
    const bool isCurrentSound = currentIndex >= 0 && &entries[static_cast<size_t> (currentIndex)] == current;

    juce::MemoryBlock original;
    juce::var json;

    // 版を確かめたのと同じ中身を使う (読み直した結果が違えば、いま変更された)
    if (! readLimited (entry.file, original) || revisionOf (entry.file.getFileName(), original) != entry.revision
        || preset::parseJson (textOf (original), json).failed() || json.getDynamicObject() == nullptr)
        return juce::Result::fail ("Could not read the preset");

    json.getDynamicObject()->setProperty ("name", trimmed);
    // ファイルの ID は保つ。ID のないファイルには、一覧の ID (ファイル名由来) を入れ、名前を変えたあとも同じ音色として扱う
    json.getDynamicObject()->setProperty ("id", idToKeepInFile (entry));
    const auto target = getUserPresetFolder().getChildFile (safeFileName (trimmed) + ".json");

    if (! isInsideUserFolder (target))
        return juce::Result::fail ("That name cannot be used");

    juce::MemoryBlock bytes;

    if (const auto check = checkWritable (juce::JSON::toString (json), bytes); check.failed())
        return check;

    // 同じファイルかどうかは、名前ではなくファイルそのもので比べる (大文字小文字を区別しないディスクでは、綴りだけが違う)。
    // 比べるのは Kit (FileStamp::sameFileAs): Windows の 128 ビットのファイル ID の上位も含む
    const auto sourceStamp = files::stampOf (entry.file);
    const auto targetStamp = files::stampOf (target);
    const bool sameFile = targetStamp.sameFileAs (sourceStamp);

    if (targetStamp.exists && ! sameFile)
        return juce::Result::fail ("A preset with that name already exists");

    if (sameFile)
    {
        // ファイル名が変わらない (または綴りだけが変わる): 版を確かめたファイルを、ロックの中で置き換える
        if (! files::writeFile (entry.file, bytes.getData(), bytes.getSize(), files::PublishMode::overUnderLock).wasOk())
            return juce::Result::fail ("Could not save");

        // 綴りだけの変更。rename(2) は 1 回の操作 (juce::File::moveFileTo は、先に移動先を消す: ここでは同じファイル)。
        // 失敗しても、中身は新しい名前で保存できている
        if (entry.file.getFullPathName() != target.getFullPathName())
            files::changeSpelling (entry.file, target);
    }
    else
    {
        // 新しい名前のファイルを作り (何も置き換えない)、そのあとで古いファイルを消す
        const auto published = files::writeFile (target, bytes.getData(), bytes.getSize(), files::PublishMode::asNew);

        if (published.status == files::PublishResult::Status::targetExists)
            return juce::Result::fail ("A preset with that name already exists");

        if (! published.wasOk())
            return juce::Result::fail ("Could not save");

        if (! entry.file.deleteFile())
        {
            target.deleteFile();    // いま自分で作ったファイル。古い方が残るので、改名しなかったことにする
            return juce::Result::fail ("Could not rename the preset");
        }
    }

    if (ownRevisionOf (entry.file).isNotEmpty())
        rememberLoaded (target.getFileName(), revisionOf (target.getFileName(), bytes));

    rescan();

    if (isCurrentSound)
    {
        auto currentInfo = meta.getPresetInfo();
        currentInfo.name = trimmed;

        // いまの音色の ID が元のファイルの代用の ID (古いファイル名から作ったもの) だった場合、新しい名前のファイルは
        // もうその ID では見つからない。そのときだけ、新しい一覧の ID に替える (複製のない通常の場合は変わらない)
        if (const auto* renamed = findUserEntry (target); renamed != nullptr && ! refersTo (*renamed, currentInfo.id))
            currentInfo.id = renamed->info.id;

        meta.setPresetInfo (currentInfo);
    }

    return juce::Result::ok();
}

juce::Result PresetManager::importFile (const juce::File& source)
{
    juce::MemoryBlock sourceBytes;

    if (! readLimited (source, sourceBytes))
        return juce::Result::fail ("The file cannot be read");

    auto json = textOf (sourceBytes);
    preset::Parsed parsed;
    const auto result = preset::parse (json, parsed);

    if (result.failed())
        return result;

    const files::FolderLock lock (root, folderName);

    if (! lock.held)
        return juce::Result::fail (lock.reason);

    const auto folder = getUserPresetFolder();

    if (! folder.createDirectory())
        return juce::Result::fail ("Could not create the folder");

    rescan();

    // ID が空、または既に一覧にある (Factory を書き出したもの、同じファイルの二度目の取り込み) なら、新しい ID を振る (D-068)
    if (parsed.info.id.isEmpty() || idInUse (parsed.info.id))
    {
        juce::var document;

        if (preset::parseJson (json, document).wasOk() && document.getDynamicObject() != nullptr)
        {
            document.getDynamicObject()->setProperty ("id", juce::Uuid().toDashedString());
            json = juce::JSON::toString (document);
        }
    }

    juce::MemoryBlock bytes;

    if (const auto check = checkWritable (json, bytes); check.failed())
        return check;

    // 既にあるファイルは、決して置き換えない: 空いている名前を選び、「その名前に何もないときだけ」作る。
    // ロックを取らないプログラムが同じ瞬間にその名前を使ったら、次の名前にする
    for (int attempt = 0; attempt < 8; ++attempt)
    {
        const auto target = folder.getNonexistentChildFile (safeFileName (parsed.info.name), ".json", false);

        if (! isInsideUserFolder (target))
            return juce::Result::fail ("That name cannot be used");

        const auto published = files::writeFile (target, bytes.getData(), bytes.getSize(), files::PublishMode::asNew);

        if (published.status == files::PublishResult::Status::targetExists)
            continue;

        if (! published.wasOk())
            return juce::Result::fail ("Could not copy the file");

        rescan();
        return juce::Result::ok();
    }

    return juce::Result::fail ("Could not copy the file");
}

juce::Result PresetManager::exportToChosenFile (const juce::File& chosenInDialog) const
{
    const auto target = chosenInDialog.withFileExtension ("json");

    // ダイアログが置き換えの確認を取った時点に、いちばん近いのはここ (ダイアログから戻った直後)。そのときのファイルを
    // 先に覚え、音色を書き出したあとで置き換える瞬間に、まだそのファイルであることを確かめる。ダイアログの中で利用者が
    // 確認してから、ここへ戻るまでのあいだの変更は、見分けられない (システムのダイアログの中のことは見えない)
    const auto agreed = files::stampOf (target);

    // ダイアログが確認したのは、返した名前のファイル。書き出し先がそれと同じファイルだと言えるのは、
    //   - 名前が 1 文字も違わない、または
    //   - 名前の綴りは違うが、ディスクの上で同じ 1 つのファイルを指している (大文字小文字を区別しないディスクの x.JSON と x.json)
    // のどちらかのとき。大文字小文字を区別するディスクの x.JSON と x.json は別のファイルなので、置き換えない
    // (juce::File の == は、macOS では大文字小文字を区別しないので使わない)
    bool confirmed = target.getFullPathName() == chosenInDialog.getFullPathName();

    // 同じファイルかは Kit が比べる (FileStamp::sameFileAs: 装置と inode、Windows ではボリュームと 128 ビットのファイル ID)
    if (! confirmed && chosenInDialog.existsAsFile() && target.existsAsFile())
        confirmed = files::sameFile (chosenInDialog, target);

    return exportCurrent (target, confirmed, agreed);
}

juce::Result PresetManager::exportCurrent (const juce::File& destination, bool mayReplaceExisting) const
{
    // 呼び出し側が置き換えの確認をもらったのは、いま。そのときのファイルを、ほかの何よりも先に覚えておく
    return exportCurrent (destination, mayReplaceExisting, files::stampOf (destination));
}

juce::Result PresetManager::exportCurrent (const juce::File& destination, bool mayReplaceExisting, const files::FileStamp& agreed) const
{
    juce::String json;
    {
        const juce::ScopedLock sl (stateLock);
        auto info = meta.getPresetInfo();

        // Factory の音色を書き出すときは、新しい ID にする (取り込んだコピーが Factory と同じ音色として扱われないように)
        if (info.factory || info.id.isEmpty() || info.id.startsWith ("factory:") || info.id.startsWith ("user:"))
            info.id = juce::Uuid().toDashedString();

        info.factory = false;
        json = preset::toJson (apvts, meta, info);
    }

    juce::MemoryBlock bytes;

    if (const auto check = checkWritable (json, bytes); check.failed())
        return check;

    // 確認をもらった時点のファイル (agreed) を、置き換える瞬間にもう一度照合する。確認の後に取り直したものは使わない
    if (agreed.unreadable)
        return juce::Result::fail ("Could not export: " + destination.getFullPathName());

    if (agreed.exists && ! mayReplaceExisting)
        return juce::Result::fail (destination.getFileName() + " already exists. Choose that file in the dialog to replace it, or use another name.");

    files::SafeFileWriter writer (destination);
    writer.write (bytes.getData(), bytes.getSize());

    if (writer.finish().failed())
        return juce::Result::fail ("Could not export: " + destination.getFullPathName());

    auto published = agreed.exists ? writer.publishReplacing (agreed) : writer.publishAsNew();

    // 1 回の操作で「なければ作る」ができないディスク (exFAT など) への新しいファイル: 0.1.1 と同じく書き出す。
    // 書き出し先のフォルダーのロック (".lock"。ほかの POLYBRISK を締め出す) を取り、その中で、名前を空のファイルで
    // 確保してから移す (Kit の協調的な方式。FXtend の Export と同じ。D-095)。既にあるファイルは、ここでも置き換えない
    // (確保は O_EXCL)。ロックを取れなければ、何も書かない。そのほかのディスクでは、ロックも ".lock" も作らない
    if (! agreed.exists && published.status == files::PublishResult::Status::unsupported)
    {
        const auto folder = destination.getParentDirectory();
        const files::FolderLock lock (folder, "The folder " + folder.getFullPathName());

        if (! lock.held)
            return juce::Result::fail (lock.reason);

        published = writer.publishAsNew();
    }

    if (published.status == files::PublishResult::Status::targetExists)
        return juce::Result::fail (destination.getFileName() + " was created by something else a moment ago, so it was not replaced. Please export again.");

    if (published.status == files::PublishResult::Status::targetChanged || published.status == files::PublishResult::Status::unsupported)
        return juce::Result::fail (published.message);

    return published.wasOk() ? juce::Result::ok()
                             : juce::Result::fail ("Could not export: " + destination.getFullPathName());
}

juce::Result PresetManager::changeSettings (const std::function<bool()>& change)
{
    // 設定ファイルは複数のインスタンスが共有する。ロックの中で読み直してから書くので、ほかのインスタンスの変更を消さない (D-068)
    const files::FolderLock lock (root, folderName);

    if (! lock.held)
    {
        loadSettings();     // 画面は、ディスクにある設定のままにする
        sendChangeMessage();
        return juce::Result::fail (lock.reason);
    }

    return changeSettingsLocked (change);
}

juce::Result PresetManager::changeSettingsLocked (const std::function<bool()>& change)
{
    // 読めない設定ファイルは、書き換えない (中にあるはずのお気に入りを、変更した 1 件だけで置き換えてしまう)
    if (loadSettings() == SettingsRead::unreadable)
        return juce::Result::fail ("settings.json could not be read, so it was not changed.");

    if (! change())
        return juce::Result::ok();      // 既にその状態

    auto* object = new juce::DynamicObject();
    juce::var json (object);

    juce::Array<juce::var> list;
    for (const auto& id : favourites)
        list.add (id);

    object->setProperty ("favourites", list);
    object->setProperty ("performanceLock", performanceLock);

    const auto text = juce::JSON::toString (json);
    const bool written = static_cast<juce::int64> (text.getNumBytesAsUTF8()) <= preset::maxFileBytes
                         && files::writeFile (settingsFile(), text.toRawUTF8(), text.getNumBytesAsUTF8(), files::PublishMode::overUnderLock).wasOk();

    if (! written)
        loadSettings();     // 書けなかった: ディスクにある設定に戻す

    sendChangeMessage();
    return written ? juce::Result::ok() : juce::Result::fail ("The settings could not be saved.");
}

juce::Result PresetManager::setFavourite (const juce::String& presetId, bool shouldBeFavourite)
{
    if (presetId.isEmpty())
        return juce::Result::ok();

    return changeSettings ([this, &presetId, shouldBeFavourite]
    {
        if (shouldBeFavourite == favourites.contains (presetId))
            return false;

        if (shouldBeFavourite)
            favourites.add (presetId);
        else
            favourites.removeString (presetId);

        return true;
    });
}

juce::Result PresetManager::setPerformanceLock (bool shouldLock)
{
    return changeSettings ([this, shouldLock]
    {
        if (performanceLock == shouldLock)
            return false;

        performanceLock = shouldLock;
        return true;
    });
}

PresetManager::SettingsRead PresetManager::loadSettings()
{
    favourites.clear();
    performanceLock = false;

    const auto file = settingsFile();

    if (! file.exists())
        return SettingsRead::missing;

    juce::MemoryBlock bytes;
    juce::var json;

    if (! readLimited (file, bytes) || preset::parseJson (textOf (bytes), json).failed() || json.getDynamicObject() == nullptr)
        return SettingsRead::unreadable;

    if (const auto* list = json["favourites"].getArray())
        for (const auto& id : *list)
            if (id.isString())
                favourites.addIfNotAlreadyThere (id.toString());

    performanceLock = json["performanceLock"].isBool() && static_cast<bool> (json["performanceLock"]);
    return SettingsRead::ok;
}

} // namespace polybrisk
