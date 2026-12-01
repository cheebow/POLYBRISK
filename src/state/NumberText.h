#pragma once

#include <optional>
#include <string_view>

/** 文字列としての数値: 数値の入力欄に打った文字、ホストが値に変換させる文字、状態やプリセットに書かれた数値。

    文字列は、その全体が 1 つの数値であるときだけ数値として扱う。"loud" は 0 ではなく、"12abc34" は 1234 でも 12 でもない。
    値が得られなかった側は、いまの値をそのまま使う。小数点は、ホストがプロセスに設定したロケールにかかわらず、常に '.'。
    JUCE に依存しない (LEGACY-004 / LEGACY-008)。 */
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

/** JSON のテキスト: 文字列の外にある数値のうち、桁を int や 64 bit 整数に足し込んでいく数値パーサーが、あふれずには
    読めないものがあれば true。指数が 5 桁以上 (先頭の 0 は数えない。そのような double はない)、または '.' も指数もない
    19 桁以上の数字の並び。あふれは「値が違う」では済まず未定義動作なので、パーサーへ渡す前に拒否する。 */
bool jsonHasUnsafeNumber (std::string_view jsonText) noexcept;

} // namespace polybrisk::text
