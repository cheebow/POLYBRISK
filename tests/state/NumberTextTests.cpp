#include <juce_core/juce_core.h>

#include "state/NumberText.h"
#include "state/PresetSerializer.h"

#include <cheebow/audio/JsonSafety.h>

#include <clocale>
#include <cmath>

namespace
{
namespace text = polybrisk::text;
using cheebow::audio::jsonHasUnsafeNumber;     // CheebowAudioKit SDK の Core (Q02)。0.1.1 までは POLYBRISK の text:: にあった

/** 数値として読む文字列の規則 (LEGACY-004 / LEGACY-008)。 */
class NumberTextTests final : public juce::UnitTest
{
public:
    NumberTextTests() : juce::UnitTest ("Number text", "text") {}

    void runTest() override
    {
        beginTest ("A decimal number is the whole text or nothing");
        {
            const auto equals = [this] (const char* string, double expected)
            {
                const auto value = text::parseDecimal (string);
                expect (value.has_value() && juce::exactlyEqual (*value, expected), string);
                expect (text::isDecimal (string), string);
            };

            equals ("0", 0.0);
            equals ("-6", -6.0);
            equals ("+3.5", 3.5);
            equals (".5", 0.5);
            equals ("5.", 5.0);
            equals ("1e3", 1000.0);
            equals ("1.5E-3", 0.0015);
            equals ("7.152557373046875e-7", 7.152557373046875e-7);    // JUCE が状態に書く形
            equals ("-1.430511474609375e-6", -1.430511474609375e-6);
            equals ("8999.9990234375", 8999.9990234375);
            equals ("1e0000000001", 10.0);      // 先頭の 0 は桁に数えない

            for (const char* bad : { "", " ", "abc", "12abc34", "12abc", "abc12", "1,5", "1.5.2", "--5", "+-5", "1e", "1e+", "e5", ".", "-", "+",
                                     "0x10", "nan", "NaN", "inf", "-inf", "infinity", " 1", "1 ", "1 2", "1e5x", "٣" })
            {
                expect (! text::parseDecimal (bad).has_value(), bad);
                expect (! text::isDecimal (bad), bad);
            }
        }

        beginTest ("Numbers no double can hold are no value, not infinity or something wrapped round");
        {
            for (const char* bad : { "1e999", "-1e999", "1e4294967296", "1e99999999999", "1e-99999999999", "1e10000", "1e+12345" })
                expect (! text::parseDecimal (bad).has_value(), bad);

            // 形として認めるのは、指数が 4 桁まで (それより長い指数は、桁を int に足し込むパーサーへ渡さない)
            expect (text::isDecimal ("1e999"));
            expect (! text::isDecimal ("1e99999"));
            expect (! text::isDecimal ("1e4294967296"));

            expect (text::parseDecimal ("1e-400").has_value() == false || std::abs (*text::parseDecimal ("1e-400")) < 1.0e-300);
            expect (! text::parseDecimalFloat ("1e39").has_value());      // double には入るが、float には入らない
            expect (text::parseDecimalFloat ("3.5").has_value());
        }

        beginTest ("Integers: digits only, within int");
        {
            expect (text::parseInteger ("3") == 3);
            expect (text::parseInteger ("-1") == -1);
            expect (text::parseInteger ("+2") == 2);
            expect (text::parseInteger ("2147483647") == 2147483647);
            expect (text::parseInteger ("-2147483648") == (-2147483647 - 1));

            for (const char* bad : { "", "-", "3.0", "1e2", "3x", "x3", " 3", "2147483648", "-2147483649", "99999999999999999999", "0x1" })
                expect (! text::parseInteger (bad).has_value(), bad);
        }

        beginTest ("A typed value: a number, optionally followed by its unit");
        {
            const auto equals = [this] (const char* string, const char* unit, double expected)
            {
                const auto value = text::parseValueText (string, unit);
                expect (value.has_value() && std::abs (*value - expected) < 1.0e-9, juce::String (string) + " [" + unit + "]");
            };

            equals ("-6", "dB", -6.0);
            equals ("-6 dB", "dB", -6.0);
            equals ("-6dB", "dB", -6.0);
            equals ("  -6   db  ", "dB", -6.0);
            equals ("35.0 cent", "cent", 35.0);
            equals ("50%", "%", 50.0);
            equals ("50 %", "%", 50.0);
            equals ("1.20 kHz", "kHz", 1.2);
            equals ("12", "", 12.0);
            equals ("1e3 Hz", "Hz", 1000.0);

            const auto none = [this] (const char* string, const char* unit)
            {
                expect (! text::parseValueText (string, unit).has_value(), juce::String (string) + " [" + unit + "]");
            };

            none ("", "dB");
            none ("   ", "dB");
            none ("dB", "dB");
            none ("abc", "dB");
            none ("12abc34", "dB");
            none ("-6 Hz", "dB");       // ほかの単位
            none ("-6 dBs", "dB");
            none ("12 st", "");         // 単位のないパラメーターに単位
            none ("1,5", "dB");
            none ("nan", "dB");
            none ("inf dB", "dB");
            none ("1e999 dB", "dB");
            none ("6 dB 3", "dB");
        }

        beginTest ("JSON text: numbers that overflow an integer accumulator are found before parsing");
        {
            expect (! jsonHasUnsafeNumber (R"({ "a": 1, "b": -2.5, "c": 1e10, "d": 1.0e-300, "e": 123456789012345678 })"));
            expect (! jsonHasUnsafeNumber (R"({ "a": 0.12345678901234567890123456789 })"));       // 小数部の桁は数えない
            expect (! jsonHasUnsafeNumber (R"({ "name": "1e99999999999", "id": "12345678901234567890123" })"));   // 文字列の中は見ない
            expect (! jsonHasUnsafeNumber (R"({ "name": "a \" 1e99999999999 \\", "v": 1 })"));    // エスケープされた引用符
            expect (! jsonHasUnsafeNumber (R"({ "a": 1e0000000001 })"));

            expect (jsonHasUnsafeNumber (R"({ "a": 1e99999999999 })"));
            expect (jsonHasUnsafeNumber (R"({ "a": 1E-99999 })"));
            expect (jsonHasUnsafeNumber (R"({ "a": 1e+12345 })"));
            expect (jsonHasUnsafeNumber (R"({ "a": 1234567890123456789 })"));
            expect (jsonHasUnsafeNumber (R"({ "a": -12345678901234567890123.5 })"));
            expect (jsonHasUnsafeNumber (R"({ "name": "ok", "a": [1, 2, 99999999999999999999] })"));
        }

        beginTest ("JSON text: a string ends with the kind of quote that opened it (JUCE reads '...' as a string too)");
        {
            // 単引用符の文字列の中の二重引用符は、文字列を始めない: そのあとの数値は、文字列の外にある (S-2)
            expect (jsonHasUnsafeNumber (R"({ "name": '"', "x": 1e99999999999 })"));
            expect (jsonHasUnsafeNumber (R"({ 'name': 'a " b', "x": 12345678901234567890 })"));
            expect (jsonHasUnsafeNumber (R"({ "name": "it's", "x": 1e99999 })"));              // 二重引用符の中の単引用符
            expect (jsonHasUnsafeNumber (R"({ "a": 'it\'s "x"', "x": -1E+123456 })"));          // エスケープされた単引用符
            expect (jsonHasUnsafeNumber (R"({ "a": "say \"hi\" 'x", 'b': '\\', "x": 99999999999999999999 })"));
            expect (jsonHasUnsafeNumber (R"(['"', '"', 1e55555])"));

            // 文字列の中にあるものは、どちらの引用符でも数値として見ない
            expect (! jsonHasUnsafeNumber (R"({ "name": '1e99999999999', "id": '12345678901234567890123' })"));
            expect (! jsonHasUnsafeNumber (R"({ "name": '" 1e99999999999 "', "v": 1 })"));
            expect (! jsonHasUnsafeNumber (R"({ "name": "' 1e99999999999 '", "v": 1 })"));
            expect (! jsonHasUnsafeNumber (R"({ "name": 'a \' 12345678901234567890 \\', "v": 1.5e10 })"));
            expect (! jsonHasUnsafeNumber (R"({ "a": "x\\", "b": '"', "c": "'", "d": 123456789012345678 })"));
        }

        beginTest ("JSON text: '-' must be followed by a digit (the Kit's check; 0.1.1 did not look at this)");
        {
            // JUCE は '-' の次の 1 文字 (空白は飛ばす) を、数字でなくても最初の桁として 64 bit 整数に積む。そのあとに
            // 数字が続くと、18 桁以下でもあふれる。正しい JSON では、文字列の外の '-' の次は必ず数字
            expect (jsonHasUnsafeNumber (R"({ "a": -a })"));
            expect (jsonHasUnsafeNumber (R"({ "a": -.5 })"));
            expect (jsonHasUnsafeNumber (R"({ "a": -})"));
            expect (jsonHasUnsafeNumber ("{ \"a\": -\xc3\xa9" "123456789012345678 }"));    // 非 ASCII の文字のあとに 18 桁
            expect (jsonHasUnsafeNumber (R"({ "a": [1, -x99999999999999999] })"));

            expect (! jsonHasUnsafeNumber (R"({ "a": -1, "b": - 2, "c": -0.5e-3, "d": [-1,-2] })"));      // '-' の後の空白は JUCE が飛ばす
            expect (! jsonHasUnsafeNumber (R"({ "name": "-a -. - x", 'tag': '-' })"));                     // 文字列の中の '-' は見ない

            // プリセット・設定の読み込みの入口 (preset::parseJson) は、JUCE のパーサーへ渡す前に断る
            juce::var parsed;
            expect (polybrisk::preset::parseJson (R"({ "name": "x", "value": -a })", parsed).failed());
            expect (polybrisk::preset::parseJson (R"({ "name": "x", "value": 1e99999 })", parsed).failed());
            expect (polybrisk::preset::parseJson (R"({ "name": "-x", "value": -2.5 })", parsed).wasOk());
        }

        beginTest ("The decimal point is '.', whatever locale the host has set");
        {
            const juce::String previous = std::setlocale (LC_NUMERIC, nullptr);

            // コンマを小数点にするロケール。なければ、この環境では確かめられない
            if (std::setlocale (LC_NUMERIC, "de_DE.UTF-8") != nullptr || std::setlocale (LC_NUMERIC, "fr_FR.UTF-8") != nullptr)
            {
                expect (text::parseDecimal ("1.5") == 1.5);
                expect (! text::parseDecimal ("1,5").has_value());
                expect (text::parseValueText ("-6.5 dB", "dB") == -6.5);
            }
            else
            {
                logMessage ("no comma-decimal locale installed: not checked here");
            }

            std::setlocale (LC_NUMERIC, previous.toRawUTF8());
        }
    }
};

NumberTextTests numberTextTests;
} // namespace
