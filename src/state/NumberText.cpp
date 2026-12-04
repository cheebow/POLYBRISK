#include "state/NumberText.h"

#include <cfloat>
#include <climits>
#include <cmath>
#include <locale>
#include <sstream>
#include <string>

namespace polybrisk::text
{

namespace
{
bool isDigit (char c) noexcept   { return c >= '0' && c <= '9'; }
bool isSpace (char c) noexcept   { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
char lowered (char c) noexcept   { return c >= 'A' && c <= 'Z' ? static_cast<char> (c - 'A' + 'a') : c; }

std::string_view trimmed (std::string_view text) noexcept
{
    while (! text.empty() && isSpace (text.front()))
        text.remove_prefix (1);

    while (! text.empty() && isSpace (text.back()))
        text.remove_suffix (1);

    return text;
}

/** text の先頭にある十進数の長さ。数値で始まっていなければ 0。 */
std::size_t numberLength (std::string_view text) noexcept
{
    std::size_t i = 0;

    if (i < text.size() && (text[i] == '+' || text[i] == '-'))
        ++i;

    std::size_t digits = 0;

    for (; i < text.size() && isDigit (text[i]); ++i)
        ++digits;

    if (i < text.size() && text[i] == '.')
        for (++i; i < text.size() && isDigit (text[i]); ++i)
            ++digits;

    if (digits == 0)
        return 0;

    if (i < text.size() && (text[i] == 'e' || text[i] == 'E'))
    {
        std::size_t j = i + 1;

        if (j < text.size() && (text[j] == '+' || text[j] == '-'))
            ++j;

        const std::size_t firstDigit = j;

        while (j < text.size() && isDigit (text[j]))
            ++j;

        if (j > firstDigit)
        {
            // double の指数は 3 桁まで。それより長いものは、結果がどうなるにせよここで断る
            // (桁を int に足し込むパーサーは、長い指数であふれる)
            std::size_t significant = firstDigit;

            while (significant < j && text[significant] == '0')
                ++significant;

            if (j - significant > 4)
                return 0;

            i = j;
        }
        // そうでなければ、この 'e' は数値の一部ではない
    }

    return i;
}

bool sameIgnoringCase (std::string_view a, std::string_view b) noexcept
{
    if (a.size() != b.size())
        return false;

    for (std::size_t i = 0; i < a.size(); ++i)
        if (lowered (a[i]) != lowered (b[i]))
            return false;

    return true;
}
} // namespace

bool isDecimal (std::string_view text) noexcept
{
    return ! text.empty() && numberLength (text) == text.size();
}

std::optional<double> parseDecimal (std::string_view text)
{
    if (text.empty() || numberLength (text) != text.size())
        return std::nullopt;

    // ここまでで、ただの十進数だとわかっている。ロケールで変わり得るのは小数点だけなので、"C" ロケールで読む。
    // double の範囲に入らない値は、ストリームが失敗として報告する
    std::istringstream stream { std::string (text) };
    stream.imbue (std::locale::classic());

    double value = 0.0;
    stream >> value;

    if (stream.fail() || ! std::isfinite (value))
        return std::nullopt;

    return value;
}

std::optional<float> parseDecimalFloat (std::string_view text)
{
    const auto value = parseDecimal (text);

    if (! value.has_value() || std::abs (*value) > static_cast<double> (FLT_MAX))
        return std::nullopt;

    return static_cast<float> (*value);
}

std::optional<int> parseInteger (std::string_view text)
{
    std::size_t i = 0;

    if (i < text.size() && (text[i] == '+' || text[i] == '-'))
        ++i;

    if (i == text.size() || text.size() - i > 10)       // int は 10 桁まで
        return std::nullopt;

    long long value = 0;

    for (std::size_t j = i; j < text.size(); ++j)
    {
        if (! isDigit (text[j]))
            return std::nullopt;

        value = value * 10 + (text[j] - '0');
    }

    if (text[0] == '-')
        value = -value;

    if (value < static_cast<long long> (INT_MIN) || value > static_cast<long long> (INT_MAX))
        return std::nullopt;

    return static_cast<int> (value);
}

std::optional<double> parseValueText (std::string_view text, std::string_view unit)
{
    text = trimmed (text);
    const std::size_t length = numberLength (text);

    if (length == 0)
        return std::nullopt;

    const auto rest = trimmed (text.substr (length));

    if (! rest.empty() && (unit.empty() || ! sameIgnoringCase (rest, trimmed (unit))))
        return std::nullopt;

    return parseDecimal (text.substr (0, length));
}

} // namespace polybrisk::text
