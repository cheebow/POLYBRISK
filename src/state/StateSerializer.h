#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include "state/MetaState.h"

/** ホスト state とプリセットが共有する状態シリアライズ (SPEC §11.3 / §12)。
    メッセージスレッド専用。オーディオスレッドから呼ばないこと。

    ツリー構造:
      <POLYBRISK_STATE stateVersion="1">
        <PARAMETERS> ... APVTS state ... </PARAMETERS>
        <META>
          <MACROS> <MACRO index name cc> <MAPPING target deltaMin deltaMax curve/> ... </MACRO> x4 </MACROS>
          <RHYTHM gatePatternName gatePatternEdited gatePattern="1,0,1,..."/>
        </META>
      </POLYBRISK_STATE>
*/
namespace polybrisk::state
{

inline constexpr int currentStateVersion = 1;

inline const juce::Identifier rootType { "POLYBRISK_STATE" };
inline const juce::Identifier versionProperty { "stateVersion" };
inline const juce::Identifier parametersType { "PARAMETERS" };
inline const juce::Identifier metaType { "META" };

/** 現在の全状態を 1 つのツリーにまとめる。 */
juce::ValueTree toTree (juce::AudioProcessorValueTreeState& apvts, const MetaState& meta);

/** META (マクロ・Gate パターン・プリセット情報) の読み方。 */
enum class MetaReading
{
    strict,     // ホストの状態: 構造が壊れている (誤った型の子、重複した要素、数値として読めない文字列) なら、状態ごと拒否する
    lenient     // プリセット JSON から作ったツリー: 不正な項目は読み飛ばし、欠落は初期状態で補う (docs/PRESET_SCHEMA.md)
};

/** ツリーから状態を復元する。先に全体を調べ、壊れている・未対応 version の場合は何も変更せず false を返す
    (一部だけ適用することはない。LEGACY-008)。
    - 壊れている: ルートや version が不正、PARAMETERS がない・重複している、PARAMETERS の中に PARAM 以外の子がある、
      id のない PARAM、既知の ID の重複、数値として読めない値 ("abc"、"12abc"、桁あふれする指数)。
      strict では、META の中の同種の誤り (MACRO / MAPPING 以外の子、同じ番号のマクロ、同じ割当先の重複、
      MACROS / RHYTHM / PRESET の重複、数値や真偽値として読めない文字列) も含む。
    - これまでどおり: 未知のフィールド・未知の ID・未知の子 (ルートと META の直下) は無視する。欠落したパラメーターは
      既定値に、欠落した META は初期状態に戻す。範囲外の値はクランプする。非有限の値 (旧バージョンが保存し得る "nan" を
      含む) は、そのパラメーターだけ既定値にする。META の値の内容 (範囲外のマクロ番号、知らない割当先、予約済みの CC、
      知らないカーブ、短い Gate パターン) は、読み飛ばすか整える。 */
bool fromTree (const juce::ValueTree& tree, juce::AudioProcessorValueTreeState& apvts, MetaState& meta,
               MetaReading metaReading = MetaReading::strict);

void toBinary (juce::AudioProcessorValueTreeState& apvts, const MetaState& meta, juce::MemoryBlock& destination);
bool fromBinary (const void* data, int sizeInBytes, juce::AudioProcessorValueTreeState& apvts, MetaState& meta);

} // namespace polybrisk::state
