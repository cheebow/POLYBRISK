#pragma once

#include <optional>
#include <string_view>

/** 文字列としての数値: 数値の入力欄に打った文字、ホストが値に変換させる文字、状態やプリセットに書かれた数値。

    文字列は、その全体が 1 つの数値であるときだけ数値として扱う。"loud" は 0 ではなく、"12abc34" は 1234 でも 12 でもない。
    値が得られなかった側は、いまの値をそのまま使う。小数点は、ホストがプロセスに設定したロケールにかかわらず、常に '.'。
    JUCE に依存しない (LEGACY-004 / LEGACY-008)。

    実装は CheebowAudioKit の厳密な数値の解析 cheebow::audio::strict (SDK 0.8.0、既定の Policy) の上の薄い層 (docs/DECISIONS.md
    D-088)。規則は 0.1.1 までの POLYBRISK の実装と同じ。Kit の寛容な NumberText とは受け付ける形が違う (Kit の NumberText は
    前後の空白、double の正規化数より小さい値 (0 や非正規化数になる)、指数が 5 桁以上の 0 や極小の値 ("0e99999"、
    "1e-99999999999") を受け付ける。inf / nan はどちらも拒否する) ので、そちらは使わない (D-085)。JSON の数値の検査は Kit の
    cheebow::audio::jsonHasUnsafeNumber (state/PresetSerializer.cpp)。 */
namespace polybrisk::text
{

/** 全体が 1 つの十進数の形をしているか (値の大きさは見ない)。指数が 5 桁以上のものは、形として認めない。 */
bool isDecimal (std::string_view text) noexcept;

/** 全体が 1 つの十進数 ([+-] 数字 [. 数字] [e [+-] 数字]。指数の前に数字が 1 つ以上) で、double の範囲にあれば、その値。
    空白、"inf"、"nan"、16 進は数値ではない。double に入らない大きさ ("1e999"、"1e4294967296") も、無限大や
    折り返した値にはせず、値なしとする。 */
std::optional<double> parseDecimal (std::string_view text);

/** parseDecimal のうち、float に収まるもの。 */
std::optional<float> parseDecimalFloat (std::string_view text);

/** int に収まる整数 ("3"、"-1"、"+2"。"3.0" や "1e2" は整数ではない)。 */
std::optional<int> parseInteger (std::string_view text);

/** 入力欄に打った値: 数値と、その後ろに付けてもよい単位 ("-6"、"-6 dB"、"-6db"、" 120 ms ")。
    前後と単位の前の空白は許す。単位は大文字小文字を区別しない。それ以外は値なし。 */
std::optional<double> parseValueText (std::string_view text, std::string_view unit);

} // namespace polybrisk::text
