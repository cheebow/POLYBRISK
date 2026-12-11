#include "state/StateSerializer.h"

#include "state/NumberText.h"
#include "state/Parameters.h"

#include <cmath>
#include <limits>
#include <vector>

namespace polybrisk::state
{

namespace
{
const juce::Identifier paramType { "PARAM" };
const juce::Identifier idProperty { "id" };
const juce::Identifier valueProperty { "value" };
} // namespace

juce::ValueTree toTree (juce::AudioProcessorValueTreeState& apvts, const MetaState& meta)
{
    juce::ValueTree root { rootType };
    root.setProperty (versionProperty, currentStateVersion, nullptr);

    // APVTS 内部のツリー形式には依存せず、レジストリの ID と実値 (非正規化) で保存する
    juce::ValueTree parameters { parametersType };

    for (const auto& d : params::all())
    {
        if (const auto* raw = apvts.getRawParameterValue (d.id))
        {
            if (params::omitWhenSaving (d, raw->load()))
                continue;   // 後から足したパラメーターの既定値は書かない (読む側が既定値で補う。D-096)

            juce::ValueTree p { paramType };
            p.setProperty (idProperty, juce::String (d.id), nullptr);
            p.setProperty (valueProperty, static_cast<double> (raw->load()), nullptr);
            parameters.appendChild (p, nullptr);
        }
    }

    root.appendChild (parameters, nullptr);

    juce::ValueTree metaTree { metaType };
    metaTree.appendChild (meta.toTree(), nullptr);
    metaTree.appendChild (meta.rhythmToTree(), nullptr);
    metaTree.appendChild (meta.presetToTree(), nullptr);

    // Mod Matrix のルートは、あるときだけ書く (D-096)。前の版 (0.1.2 以前) は、META の知らない子を無視する
    if (const auto modMatrix = meta.modMatrixToTree(); modMatrix.isValid())
        metaTree.appendChild (modMatrix, nullptr);

    root.appendChild (metaTree, nullptr);
    return root;
}

namespace
{
enum class Read { missing, ok, bad };

/** ツリーの値を数値として読む。XML から来た値は文字列、メモリー上で組み立てたツリーの値は数値型。
    文字列は、全体が十進数の形のときだけ数値とする ("12abc"、空、16 進は bad)。変換そのものは、これまでと同じ
    JUCE の関数で行う (正常な値が、旧バージョンと 1 ビットも違わないようにするため)。
    allowNonFinite: 旧バージョンが保存し得る "nan" / "inf" を、非有限の値として受け取る (呼び出し側が既定値にする)。 */
Read readNumber (const juce::var& v, double& out, bool allowNonFinite = false)
{
    if (v.isVoid() || v.isUndefined())
        return Read::missing;

    if (v.isInt() || v.isInt64() || v.isDouble() || v.isBool())
    {
        out = static_cast<double> (v);
        return (allowNonFinite || std::isfinite (out)) ? Read::ok : Read::bad;
    }

    if (! v.isString())
        return Read::bad;

    const auto string = v.toString().trim();

    if (allowNonFinite)
    {
        const auto unsignedText = string.trimCharactersAtStart ("+-");

        if (unsignedText.equalsIgnoreCase ("nan") || unsignedText.equalsIgnoreCase ("inf"))
        {
            out = std::numeric_limits<double>::quiet_NaN();
            return Read::ok;
        }
    }

    if (! text::isDecimal (string.toStdString()))
        return Read::bad;

    out = string.getDoubleValue();
    return (allowNonFinite || std::isfinite (out)) ? Read::ok : Read::bad;
}

Read readInt (const juce::var& v, int& out)
{
    if (v.isVoid() || v.isUndefined())
        return Read::missing;

    if (v.isInt() || v.isBool())
    {
        out = static_cast<int> (v);
        return Read::ok;
    }

    if (v.isInt64() || v.isDouble())
    {
        const double d = static_cast<double> (v);

        if (! std::isfinite (d) || d < -2.0e9 || d > 2.0e9 || ! juce::exactlyEqual (d, std::floor (d)))
            return Read::bad;

        out = static_cast<int> (d);
        return Read::ok;
    }

    if (! v.isString())
        return Read::bad;

    const auto value = text::parseInteger (v.toString().trim().toStdString());

    if (! value.has_value())
        return Read::bad;

    out = *value;
    return Read::ok;
}

Read readBool (const juce::var& v)
{
    if (v.isVoid() || v.isUndefined())
        return Read::missing;

    if (v.isBool() || v.isInt())
        return Read::ok;

    if (! v.isString())
        return Read::bad;

    const auto string = v.toString().trim();
    return (string == "0" || string == "1" || string.equalsIgnoreCase ("true") || string.equalsIgnoreCase ("false")) ? Read::ok : Read::bad;
}

int countChildren (const juce::ValueTree& tree, const juce::Identifier& type)
{
    int count = 0;

    for (const auto& child : tree)
        count += child.hasType (type) ? 1 : 0;

    return count;
}

/** PARAMETERS を、何も適用せずに実値の一覧へ変換する。壊れていれば false。
    - PARAM 以外の子、id のない PARAM、既知の ID の重複、数値として読めない値は「壊れている」。
    - 未知の ID は無視し、欠落した ID と値のない PARAM は既定値で補い、範囲外はクランプする (これまでどおり)。
    - 非有限の値 ("nan" を含む) は、これまでどおり、そのパラメーターだけ既定値にする。旧バージョンは、ホストの
      数値入力から NaN になったパラメーターを value="nan" として保存し得る (LEGACY-004)。 */
bool decodeParameters (const juce::ValueTree& parameters, std::vector<float>& values)
{
    const auto definitions = params::all();
    values.resize (definitions.size());
    std::vector<bool> seen (definitions.size(), false);

    for (size_t i = 0; i < definitions.size(); ++i)
        values[i] = definitions[i].defaultValue;

    for (const auto& child : parameters)
    {
        if (! child.hasType (paramType))
            return false;

        const auto idValue = child.getProperty (idProperty);

        if (! idValue.isString() || idValue.toString().isEmpty())
            return false;

        const int index = params::indexOf (idValue.toString());

        if (index < 0)
            continue;       // 未知の ID (別のバージョンのパラメーター) は無視する

        const auto i = static_cast<size_t> (index);

        if (seen[i])
            return false;

        seen[i] = true;
        double stored = 0.0;

        switch (readNumber (child.getProperty (valueProperty), stored, true))
        {
            case Read::bad:      return false;
            case Read::missing:  break;
            case Read::ok:
                if (std::isfinite (stored))
                    values[i] = static_cast<float> (juce::jlimit (static_cast<double> (definitions[i].min), static_cast<double> (definitions[i].max), stored));
                break;
        }
    }

    return true;
}

bool validGateLane (const juce::var& v)
{
    if (! v.isString())
        return false;

    juce::StringArray tokens;
    tokens.addTokens (v.toString(), ",", "");

    if (tokens.isEmpty() || v.toString().trim().isEmpty())
        return false;

    for (const auto& token : tokens)
        if (! text::isDecimal (token.trim().toStdString()) || ! std::isfinite (token.trim().getDoubleValue()))
            return false;

    return true;
}

/** ホストの状態の META を調べる (何も適用しない)。構造が壊れていれば false: 誤った型の子、重複した要素、
    数値として読めない文字列。
    値の内容は、これまでどおり MetaState が読むときに整える (範囲外のマクロ番号・知らない割当先は読み飛ばし、
    予約済みの CC は「なし」に、範囲外の量はクランプ、非有限は 0 に、知らないカーブは Linear にする)。
    プリセット (JSON) から作ったツリーには使わない: そちらは、不正な項目を読み飛ばす緩い読み方が仕様 (docs/PRESET_SCHEMA.md)。 */
bool validateMeta (const juce::ValueTree& meta)
{
    if (countChildren (meta, MetaState::macrosType) > 1 || countChildren (meta, MetaState::rhythmType) > 1
        || countChildren (meta, MetaState::presetType) > 1 || countChildren (meta, MetaState::modMatrixType) > 1)
        return false;

    // Mod Matrix (D-096): ROUTE だけ。source / dest / polarity は文字列、amount は数値、enabled は真偽。
    // 知らない名前のソース・行き先 (後の版のもの) は壊れているとはせず、MetaState がそのルートを読み飛ばす
    if (const auto modMatrix = meta.getChildWithName (MetaState::modMatrixType); modMatrix.isValid())
    {
        for (const auto& route : modMatrix)
        {
            double number = 0.0;

            if (! route.hasType ("ROUTE"))
                return false;

            for (const char* text : { "source", "dest", "polarity" })
                if (route.hasProperty (text) && ! route.getProperty (text).isString())
                    return false;

            if (readNumber (route.getProperty ("amount"), number, true) == Read::bad || readBool (route.getProperty ("enabled")) == Read::bad)
                return false;
        }
    }

    if (const auto macros = meta.getChildWithName (MetaState::macrosType); macros.isValid())
    {
        std::array<bool, macro::numMacros> seen {};

        for (const auto& m : macros)
        {
            int index = 0, ignored = 0;
            double number = 0.0;

            if (! m.hasType ("MACRO") || readInt (m.getProperty ("index"), index) != Read::ok)
                return false;

            // 範囲外の番号のマクロは、これまでどおり読み飛ばされる。同じ番号が 2 つあるのは、どちらが正しいか決められない
            if (index >= 1 && index <= macro::numMacros)
            {
                if (seen[static_cast<size_t> (index - 1)])
                    return false;

                seen[static_cast<size_t> (index - 1)] = true;
            }

            if (readInt (m.getProperty ("cc"), ignored) == Read::bad)
                return false;

            juce::StringArray targets;

            for (const auto& mapping : m)
            {
                const auto target = mapping.getProperty ("target");

                if (! mapping.hasType ("MAPPING") || ! target.isString() || targets.contains (target.toString())
                    || readNumber (mapping.getProperty ("deltaMin"), number, true) == Read::bad
                    || readNumber (mapping.getProperty ("deltaMax"), number, true) == Read::bad
                    || readInt (mapping.getProperty ("curve"), ignored) == Read::bad)
                    return false;

                targets.add (target.toString());
            }
        }
    }

    if (const auto rhythm = meta.getChildWithName (MetaState::rhythmType); rhythm.isValid())
    {
        if (rhythm.hasProperty ("gatePattern") && ! validGateLane (rhythm.getProperty ("gatePattern")))
            return false;

        if (rhythm.hasProperty ("gatePatternRight") && ! validGateLane (rhythm.getProperty ("gatePatternRight")))
            return false;

        if (readBool (rhythm.getProperty ("gatePatternEdited")) == Read::bad)
            return false;
    }

    if (const auto preset = meta.getChildWithName (MetaState::presetType); preset.isValid())
        for (const char* flag : { "factory", "dirty", "advancedView" })
            if (readBool (preset.getProperty (flag)) == Read::bad)
                return false;

    return true;
}
} // namespace

bool fromTree (const juce::ValueTree& tree, juce::AudioProcessorValueTreeState& apvts, MetaState& meta, MetaReading metaReading)
{
    // ---- 1. 調べる。ここでは何も変えない: 途中で壊れているとわかった状態を、一部だけ適用しないため (LEGACY-008) ----
    if (! tree.isValid() || ! tree.hasType (rootType))
        return false;

    int version = 0;

    // 将来 version のマイグレーションはここに追加する。未対応 (新しすぎる / 不正) は拒否。
    if (readInt (tree.getProperty (versionProperty), version) != Read::ok || version < 1 || version > currentStateVersion)
        return false;

    // 必須の容器はちょうど 1 つ、任意の容器は多くて 1 つ (重複は、どちらが正しいかを決められない)
    if (countChildren (tree, parametersType) != 1 || countChildren (tree, metaType) > 1)
        return false;

    std::vector<float> values;

    if (! decodeParameters (tree.getChildWithName (parametersType), values))
        return false;

    const auto metaTree = tree.getChildWithName (metaType);

    if (metaReading == MetaReading::strict && metaTree.isValid() && ! validateMeta (metaTree))
        return false;

    // ---- 2. 適用する。ここから先は失敗しない ----
    const auto definitions = params::all();

    for (size_t i = 0; i < definitions.size(); ++i)
        if (auto* param = apvts.getParameter (definitions[i].id))
            param->setValueNotifyingHost (param->convertTo0to1 (values[i]));

    // META がない (古い) 状態では、マクロは初期状態に戻る
    meta.fromTree (metaTree.getChildWithName (MetaState::macrosType));

    // RHYTHM がない状態では既定のパターンに戻る (Gate / Arp 自体は、パラメーターの既定値が OFF なので OFF になる)
    meta.rhythmFromTree (metaTree.getChildWithName (MetaState::rhythmType));

    // MODMATRIX がない状態 (0.1.2 以前、ルートのない音色) では、ルートなしになる
    meta.modMatrixFromTree (metaTree.getChildWithName (MetaState::modMatrixType));
    meta.presetFromTree (metaTree.getChildWithName (MetaState::presetType));
    return true;
}

void toBinary (juce::AudioProcessorValueTreeState& apvts, const MetaState& meta, juce::MemoryBlock& destination)
{
    if (const auto xml = toTree (apvts, meta).createXml())
        juce::AudioProcessor::copyXmlToBinary (*xml, destination);
}

bool fromBinary (const void* data, int sizeInBytes, juce::AudioProcessorValueTreeState& apvts, MetaState& meta)
{
    if (data == nullptr || sizeInBytes <= 0)
        return false;

    const auto xml = juce::AudioProcessor::getXmlFromBinary (data, sizeInBytes);
    if (xml == nullptr)
        return false;

    return fromTree (juce::ValueTree::fromXml (*xml), apvts, meta);
}

} // namespace polybrisk::state
