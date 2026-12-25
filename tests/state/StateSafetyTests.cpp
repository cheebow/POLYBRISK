#include "PluginProcessor.h"
#include "TestHelpers.h"
#include "state/Parameters.h"
#include "state/StateSerializer.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <thread>
#include <vector>

namespace
{
namespace ids = polybrisk::params::id;
using polybrisk::test::TempFolder;
using polybrisk::test::TimedMidi;
using polybrisk::test::readFixture;
using polybrisk::test::restoreStateFromXml;
using polybrisk::test::stateAsXml;

float raw (PolyBriskAudioProcessor& processor, const char* parameterId)
{
    return processor.getValueTreeState().getRawParameterValue (parameterId)->load();
}

void setValue (PolyBriskAudioProcessor& processor, const char* parameterId, float realValue)
{
    auto* param = processor.getValueTreeState().getParameter (parameterId);
    param->setValueNotifyingHost (param->convertTo0to1 (realValue));
}

/** 既定値とははっきり違う音色にする (復元されなかった・一部だけ変わった、が見分けられるように)。 */
void makeDistinctiveSound (PolyBriskAudioProcessor& processor)
{
    processor.getPresetManager().load (9);
    setValue (processor, ids::outputGain, -7.5f);
    setValue (processor, ids::filterCutoff, 777.0f);
    setValue (processor, ids::macros[2], 12.5f);
    processor.getMetaState().setMacroName (1, "My Macro");
    processor.getMetaState().setMacroCc (3, 21);
    processor.getMetaState().setGateStep (5, 0.25f, 1);
    processor.getMetaState().setAdvancedView (true);
}

/** x86_64 で、0.1.0 の期待値 (arm64 で作ったもの) と最後の桁が違い得るパラメーター。
    arm64 のコンパイラーは範囲の変換 (start + (end - start) * p) に積和演算 (FMA) を使い、x86_64 は使わないため。
    Rosetta 2 で実際に違ったものだけ (CheebowAudioKit docs/POLYBRISK_RELEASE_CANDIDATE_REPORT.md §4)。 */
const std::vector<juce::String>& knownX86RoundingIds()
{
    static const std::vector<juce::String> list { ids::driveOutput, ids::outputGain, ids::eqLowGain, ids::eqHighGain,
                                                  ids::reverbDecay, ids::presetLevel, ids::lfoCutoff, ids::phaserRate };
    return list;
}

/** 丸めの差として許す幅: そのパラメーターの範囲の端の大きいほうでの float の 1 ULP (観測した差は、どれも 0.5 ULP 以下)。 */
double roundingTolerance (const juce::String& parameterId)
{
    const auto* definition = polybrisk::params::find (parameterId);
    jassert (definition != nullptr);
    if (definition == nullptr)
        return 0.0;
    const float magnitude = std::max (std::abs (definition->min), std::abs (definition->max));
    return static_cast<double> (std::nextafter (magnitude, std::numeric_limits<float>::infinity()) - magnitude);
}

bool isPlainNumber (const juce::String& text)
{
    return text.isNotEmpty() && text.containsOnly ("0123456789+-.eE") && text.containsAnyOf ("0123456789");
}

void collectDifferences (const juce::XmlElement& actual, const juce::XmlElement& expected, const juce::String& path,
                         const std::vector<juce::String>& roundingIds, juce::StringArray& out)
{
    if (actual.isTextElement() || expected.isTextElement())
    {
        if (actual.isTextElement() != expected.isTextElement() || actual.getText() != expected.getText())
            out.add (path + ": text differs");
        return;
    }

    if (actual.getTagName() != expected.getTagName())
    {
        out.add (path + ": element " + actual.getTagName() + " instead of " + expected.getTagName());
        return;
    }

    const auto id = expected.getStringAttribute ("id");
    const auto here = path + "/" + expected.getTagName() + (id.isNotEmpty() ? "[" + id + "]" : juce::String());

    if (actual.getNumAttributes() != expected.getNumAttributes())
        out.add (here + ": " + juce::String (actual.getNumAttributes()) + " attributes instead of " + juce::String (expected.getNumAttributes()));

    for (int i = 0; i < std::min (actual.getNumAttributes(), expected.getNumAttributes()); ++i)
    {
        const auto name = expected.getAttributeName (i);
        const auto a = actual.getAttributeValue (i);
        const auto e = expected.getAttributeValue (i);

        if (actual.getAttributeName (i) != name)
        {
            out.add (here + ": attribute " + actual.getAttributeName (i) + " instead of " + name);
            continue;
        }

        if (a == e)
            continue;

        const bool roundingAllowed = expected.getTagName() == "PARAM" && name == "value"
                                  && std::find (roundingIds.begin(), roundingIds.end(), id) != roundingIds.end()
                                  && isPlainNumber (a) && isPlainNumber (e)
                                  && std::abs (a.getDoubleValue() - e.getDoubleValue()) <= roundingTolerance (id);
        if (! roundingAllowed)
            out.add (here + " " + name + ": \"" + a + "\" instead of \"" + e + "\"");
    }

    if (actual.getNumChildElements() != expected.getNumChildElements())
        out.add (here + ": " + juce::String (actual.getNumChildElements()) + " children instead of " + juce::String (expected.getNumChildElements()));

    for (int i = 0; i < std::min (actual.getNumChildElements(), expected.getNumChildElements()); ++i)
        collectDifferences (*actual.getChildElement (i), *expected.getChildElement (i), here, roundingIds, out);
}

/** 2 つの状態の XML の違いを並べる。要素名、属性の名前・順序・値、子の数と順序、XML 宣言を厳密に比べる。
    違いとしないのは、roundingIds にあるパラメーターの PARAM の value が、どちらも数値で、roundingTolerance 以内のときだけ。 */
juce::StringArray stateDifferences (const juce::String& actual, const juce::String& expected, const std::vector<juce::String>& roundingIds)
{
    juce::StringArray out;
    const auto declaration = [] (const juce::String& xml) { return xml.upToFirstOccurrenceOf ("<POLYBRISK_STATE", false, false); };
    if (declaration (actual) != declaration (expected))
        out.add ("the text before the root element differs");

    const auto a = juce::parseXML (actual);
    const auto e = juce::parseXML (expected);
    if (a == nullptr || e == nullptr)
        out.add ("not XML");
    else
        collectDifferences (*a, *e, {}, roundingIds, out);
    return out;
}

/** 状態の保存・復元の安全性と互換性 (LEGACY-008、状態と非同期処理)。 */
class StateSafetyTests final : public juce::UnitTest
{
public:
    StateSafetyTests() : juce::UnitTest ("State safety", "statesafety") {}

private:
    /** text の中の what (ちょうど 1 つあること) を with に置き換える。見つからない・複数あるときは不合格にする。 */
    juce::String replaceOnce (const juce::String& text, const juce::String& what, const juce::String& with)
    {
        const int at = text.indexOf (what);
        expect (at >= 0 && text.indexOf (at + 1, what) < 0, "the test data must contain this exactly once: " + what);
        if (at < 0)
            return text;
        return text.substring (0, at) + with + text.substring (at + what.length());
    }

    /** 状態の中の、id が parameterId の PARAM の value 属性だけを newValue にする (いまの値の書き方によらない)。
        その属性だけが変わり、意図した値で読めることを確かめる。 */
    juce::String withParamValue (const juce::String& xml, const juce::String& parameterId, const juce::String& newValue)
    {
        const auto start = "<PARAM id=\"" + parameterId + "\" value=\"";
        const int at = xml.indexOf (start);
        expect (at >= 0 && xml.indexOf (at + 1, start) < 0, "the state must contain exactly one PARAM " + parameterId);
        if (at < 0)
            return xml;

        const int valueStart = at + start.length();
        const int valueEnd = xml.indexOfChar (valueStart, '"');
        expect (valueEnd >= valueStart && xml.substring (valueStart, valueEnd) != newValue, "the value must change: " + parameterId);
        const auto result = xml.substring (0, valueStart) + newValue + xml.substring (valueEnd);

        // 違いは、その PARAM の value の 1 つだけで、読むと newValue になる
        const auto differences = stateDifferences (result, xml, {});
        expect (differences.size() == 1 && differences[0].startsWith ("/POLYBRISK_STATE/PARAMETERS/PARAM[" + parameterId + "] value:"),
                parameterId + ": " + differences.joinIntoString ("; "));
        const auto parsed = juce::parseXML (result);
        const auto* parameters = parsed != nullptr ? parsed->getChildByName ("PARAMETERS") : nullptr;
        const auto* param = parameters != nullptr ? parameters->getChildByAttribute ("id", parameterId) : nullptr;
        expect (param != nullptr && param->getStringAttribute ("value") == newValue, parameterId + ": the new value must be read back as written");
        return result;
    }

public:

    void runTest() override
    {
        beginTest ("States written by 0.1.0 are read exactly as 0.1.0 read them (fixtures made with the 0.1.0 source)");
        {
            for (const char* name : { "default", "anthem-saw", "sweep-gate-trance", "edited", "nan", "no-meta" })
            {
                const auto saved = readFixture ("state-0.1.0-" + juce::String (name) + ".xml");
                const auto expected = readFixture ("state-0.1.0-" + juce::String (name) + ".expected.xml").trim();
                expect (saved.isNotEmpty() && expected.isNotEmpty(), name);

                const TempFolder root;
                PolyBriskAudioProcessor processor (root.folder);
                processor.getPresetManager().load (6);      // 期待値を作ったときと同じ出発点
                restoreStateFromXml (processor, saved);

                // 期待値は、0.1.0 のソースのビルド (arm64) が同じ状態を復元して保存し直したもの
                const auto actual = stateAsXml (processor);
               #if defined (__x86_64__) || defined (_M_X64)
                // x86_64 (MSVC では _M_X64。Windows の x64 も、範囲の変換に積和演算を使わない) では、knownX86RoundingIds の値の
                // 最後の桁だけを許す (ほかは arm64 と同じく厳密)
                const auto differences = stateDifferences (actual, expected, knownX86RoundingIds());
                expect (differences.isEmpty(), juce::String (name) + ": " + differences.joinIntoString ("; "));
               #else
                expectEquals (actual, expected, name);
               #endif
            }
        }

        beginTest ("The x86_64 comparison of states allows only the known rounding of the known parameters");
        {
            const auto expected = readFixture ("state-0.1.0-anthem-saw.expected.xml").trim();
            const auto& known = knownX86RoundingIds();
            const auto differencesOf = [&] (const juce::String& actual) { return stateDifferences (actual, expected, known); };
            const auto valueOf = [] (const juce::String& xml, const juce::String& id)
            {
                const auto start = "<PARAM id=\"" + id + "\" value=\"";
                return xml.fromFirstOccurrenceOf (start, false, false).upToFirstOccurrenceOf ("\"", false, false);
            };

            expect (differencesOf (expected).isEmpty());

            // Rosetta 2 で実際に出た値 (§4 の例) は許す
            expect (differencesOf (withParamValue (withParamValue (expected, ids::outputGain, "0.0"), ids::eqLowGain, "-2.0")).isEmpty());

            // 許す幅の中と外 (output.gain: 範囲 -60〜12 dB、1 ULP = 3.8e-6)
            const double gain = valueOf (expected, ids::outputGain).getDoubleValue();
            const double tolerance = roundingTolerance (ids::outputGain);
            expect (tolerance > 3.0e-6 && tolerance < 4.0e-6);
            expect (differencesOf (withParamValue (expected, ids::outputGain, juce::String (gain + 0.9 * tolerance, 17))).isEmpty());
            expectEquals (differencesOf (withParamValue (expected, ids::outputGain, juce::String (gain + 3.0 * tolerance, 17))).size(), 1);
            expectEquals (differencesOf (withParamValue (expected, ids::outputGain, "1.0")).size(), 1);
            expectEquals (differencesOf (withParamValue (expected, ids::outputGain, "0.0abc")).size(), 1);

            // 一覧にないパラメーターは、最後の桁の違いも違いとする
            const auto decay = valueOf (expected, ids::ampDecay);
            const auto nextDecay = juce::String (std::nextafter (decay.getDoubleValue(), 1.0e9), 17);
            expectEquals (differencesOf (withParamValue (expected, ids::ampDecay, nextDecay)).size(), 1);

            // 状態の欠落・追加、ほかの属性、構造、宣言の違いは、どれも違いとする
            const auto gainParam = "<PARAM id=\"output.gain\" value=\"" + valueOf (expected, ids::outputGain) + "\"/>";
            expect (! differencesOf (replaceOnce (expected, gainParam, "")).isEmpty(), "a missing PARAM");
            expect (! differencesOf (replaceOnce (expected, gainParam, gainParam + "<PARAM id=\"x.y\" value=\"0.0\"/>")).isEmpty(), "an extra PARAM");
            expect (! differencesOf (replaceOnce (expected, gainParam, "<PARAM value=\"" + valueOf (expected, ids::outputGain) + "\" id=\"output.gain\"/>")).isEmpty(), "attribute order");
            expect (! differencesOf (replaceOnce (expected, "id=\"output.gain\"", "id=\"output.gain\" extra=\"1\"")).isEmpty(), "an extra attribute");
            expect (! differencesOf (replaceOnce (expected, "<META>", "<META><X/>")).isEmpty(), "an extra element in META");
            expect (! differencesOf (expected.upToFirstOccurrenceOf ("<META>", false, false) + "</POLYBRISK_STATE>").isEmpty(), "META missing");
            expect (! differencesOf (expected.replace ("Anthem Saw", "Anthem Saw 2")).isEmpty(), "the preset name");
            expect (! differencesOf (replaceOnce (expected, "stateVersion=\"1\"", "stateVersion=\"2\"")).isEmpty(), "the state version");
            expect (! differencesOf (replaceOnce (expected, "encoding=\"UTF-8\"", "encoding=\"utf-8\"")).isEmpty(), "the XML declaration");
            expect (! differencesOf ("<POLYBRISK_STATE").isEmpty(), "not XML");

            // 許すのは value だけ: 一覧のパラメーターでも、id の違いは違いとする
            expect (! differencesOf (replaceOnce (expected, "id=\"output.gain\"", "id=\"fx.drive.output\"")).isEmpty(), "a renamed id");
        }

        beginTest ("0.1.0 could save value=\"nan\" (LEGACY-004): that parameter gets its default, everything else is restored");
        {
            const TempFolder root;
            PolyBriskAudioProcessor processor (root.folder);
            makeDistinctiveSound (processor);
            restoreStateFromXml (processor, readFixture ("state-0.1.0-nan.xml"));

            // (既定値は、正規化値との往復で最後の 1 ビットが変わることがある。JUCE の動作で、修正前から同じ)
            expectWithinAbsoluteError (raw (processor, ids::ampRelease), polybrisk::params::find (ids::ampRelease)->defaultValue, 0.001f);
            expectWithinAbsoluteError (raw (processor, ids::oscB.level), polybrisk::params::find (ids::oscB.level)->defaultValue, 0.001f);
            expectWithinAbsoluteError (raw (processor, ids::filterCutoff), polybrisk::params::find (ids::filterCutoff)->defaultValue, 0.01f);
            expectWithinAbsoluteError (raw (processor, ids::ampDecay), 799.9997f, 0.001f);       // 残りは状態のとおり
            expectEquals (raw (processor, ids::oscA.unisonVoices), 7.0f);
            expectEquals (processor.getMetaState().getPresetInfo().name, juce::String ("Anthem Saw"));
            expectEquals (processor.getMetaState().getMacro (0).name, juce::String ("Bright"));

            // 保存し直した状態は、ふつうの状態として読める
            const auto resaved = stateAsXml (processor);
            expect (! resaved.containsIgnoreCase ("\"nan\"") && ! resaved.containsIgnoreCase ("\"inf\""));
            PolyBriskAudioProcessor other (root.folder);
            restoreStateFromXml (other, resaved);
            expectEquals (stateAsXml (other), resaved);
        }

        beginTest ("A broken state changes nothing at all: not one parameter, not the macros, not the preset info");
        {
            const TempFolder root;
            PolyBriskAudioProcessor source (root.folder);
            source.getPresetManager().load (0);
            source.getMetaState().setMacroCc (0, 20);
            const auto valid = stateAsXml (source);
            expect (valid.contains ("<PARAM id=\"amp.attack\" value=\"6.0\"/>"));

            struct Breakage { const char* what; juce::String xml; };
            std::vector<Breakage> broken;
            const auto add = [&] (const char* what, const juce::String& from, const juce::String& to) { broken.push_back ({ what, replaceOnce (valid, from, to) }); };

            // PARAMETERS
            add ("a child of PARAMETERS that is not a PARAM", "<PARAM id=\"amp.attack\" value=\"6.0\"/>", "<JUNK id=\"amp.attack\" value=\"6.0\"/>");
            add ("a foreign child next to the PARAMs", "<PARAMETERS>", "<PARAMETERS><SOMETHING/>");
            add ("a PARAM without an id", "<PARAM id=\"amp.attack\" value=\"6.0\"/>", "<PARAM value=\"6.0\"/>");
            add ("a PARAM with an empty id", "<PARAM id=\"amp.attack\" value=\"6.0\"/>", "<PARAM id=\"\" value=\"6.0\"/>");
            add ("a duplicated id", "<PARAM id=\"amp.attack\" value=\"6.0\"/>", "<PARAM id=\"amp.attack\" value=\"6.0\"/><PARAM id=\"amp.attack\" value=\"9.0\"/>");
            add ("a value that is not a number", "<PARAM id=\"amp.attack\" value=\"6.0\"/>", "<PARAM id=\"amp.attack\" value=\"loud\"/>");
            add ("a value that only starts with a number", "<PARAM id=\"amp.attack\" value=\"6.0\"/>", "<PARAM id=\"amp.attack\" value=\"12abc34\"/>");
            add ("an empty value", "<PARAM id=\"amp.attack\" value=\"6.0\"/>", "<PARAM id=\"amp.attack\" value=\"\"/>");
            add ("a comma as the decimal point", "<PARAM id=\"amp.attack\" value=\"6.0\"/>", "<PARAM id=\"amp.attack\" value=\"6,0\"/>");
            add ("an exponent that overflows an int", "<PARAM id=\"amp.attack\" value=\"6.0\"/>", "<PARAM id=\"amp.attack\" value=\"1e4294967296\"/>");
            add ("a longer exponent still", "<PARAM id=\"amp.attack\" value=\"6.0\"/>", "<PARAM id=\"amp.attack\" value=\"1e99999999999999999999\"/>");
            add ("a hexadecimal value", "<PARAM id=\"amp.attack\" value=\"6.0\"/>", "<PARAM id=\"amp.attack\" value=\"0x10\"/>");
            add ("two PARAMETERS containers", "<META>", "<PARAMETERS><PARAM id=\"amp.attack\" value=\"9.0\"/></PARAMETERS><META>");
            add ("PARAMETERS renamed away", "<PARAMETERS>", "<PARAMETERZ>");
            broken.back().xml = broken.back().xml.replace ("</PARAMETERS>", "</PARAMETERZ>");

            // ルート
            add ("a version that only starts with a number", "stateVersion=\"1\"", "stateVersion=\"1abc\"");
            add ("a version with too many digits", "stateVersion=\"1\"", "stateVersion=\"99999999999999999999\"");
            add ("a version that is not a whole number", "stateVersion=\"1\"", "stateVersion=\"1.5\"");
            add ("version 0", "stateVersion=\"1\"", "stateVersion=\"0\"");
            add ("a newer version", "stateVersion=\"1\"", "stateVersion=\"2\"");
            add ("two META containers", "<META>", "<META><MACROS/></META><META>");

            // META
            add ("a child of MACROS that is not a MACRO", "<MACRO index=\"1\"", "<JUNK/><MACRO index=\"1\"");
            add ("a duplicated macro index", "<MACRO index=\"2\"", "<MACRO index=\"1\"");
            add ("a macro index that is not a whole number", "<MACRO index=\"2\"", "<MACRO index=\"2x\"");
            add ("a macro index with too many digits", "<MACRO index=\"2\"", "<MACRO index=\"99999999999999999999\"");
            add ("a CC that is not a number", "cc=\"20\"", "cc=\"twenty\"");
            add ("a mapping amount that is not a number", "deltaMin=\"-0.3499999940395355\"", "deltaMin=\"some\"");
            add ("a mapping amount with an overflowing exponent", "deltaMax=\"0.2000000029802322\" curve=\"0\"/><MAPPING target=\"fx.eq.highGain\"",
                 "deltaMax=\"1e99999999999\" curve=\"0\"/><MAPPING target=\"fx.eq.highGain\"");
            add ("a curve that is not a whole number", "<MAPPING target=\"fx.eq.highGain\" deltaMin=\"-0.1000000014901161\" deltaMax=\"0.1500000059604645\" curve=\"0\"/>",
                 "<MAPPING target=\"fx.eq.highGain\" deltaMin=\"-0.1000000014901161\" deltaMax=\"0.1500000059604645\" curve=\"1.5\"/>");
            add ("a child of MACRO that is not a MAPPING", "<MAPPING target=\"fx.eq.highGain\"", "<JUNK/><MAPPING target=\"fx.eq.highGain\"");
            add ("a mapping without a target", "<MAPPING target=\"fx.eq.highGain\" ", "<MAPPING ");
            add ("the same target twice in one macro", "<MAPPING target=\"fx.eq.highGain\"", "<MAPPING target=\"filter.cutoff\"");
            add ("two MACROS containers", "<RHYTHM ", "<MACROS/><RHYTHM ");
            add ("a gate step that is not a number", "gatePattern=\"1.0000,0.0000,", "gatePattern=\"1.0000,x,");
            add ("an empty gate pattern", "gatePattern=\"1.0000,", "gatePattern=\"\" was=\"1.0000,");
            add ("a gate step with an overflowing exponent", "gatePattern=\"1.0000,0.0000,", "gatePattern=\"1.0000,1e99999999999,");
            add ("a flag that is neither 0 nor 1", "gatePatternEdited=\"0\"", "gatePatternEdited=\"maybe\"");
            add ("a preset flag that is neither 0 nor 1", "advancedView=\"0\"", "advancedView=\"perhaps\"");
            add ("two RHYTHM elements", "<PRESET ", "<RHYTHM gatePatternName=\"x\"/><PRESET ");
            add ("two PRESET elements", "<PRESET ", "<PRESET name=\"x\"/><PRESET ");

            for (const auto& b : broken)
            {
                expect (b.xml != valid, b.what);
                expect (juce::parseXML (b.xml) != nullptr, juce::String (b.what) + ": the test data must still be XML");

                PolyBriskAudioProcessor processor (root.folder);
                makeDistinctiveSound (processor);
                const auto before = stateAsXml (processor);
                const bool wasDirty = processor.getMetaState().isDirty();

                restoreStateFromXml (processor, b.xml);

                expectEquals (stateAsXml (processor), before, b.what);
                expect (processor.getMetaState().isDirty() == wasDirty, b.what);
            }

            // 対照: 壊す前の状態は、同じ手順で復元される
            PolyBriskAudioProcessor processor (root.folder);
            makeDistinctiveSound (processor);
            restoreStateFromXml (processor, valid);
            expectEquals (raw (processor, ids::ampAttack), 6.0f);
            expectEquals (processor.getMetaState().getPresetInfo().name, juce::String ("Anthem Saw"));
        }

        beginTest ("What was tolerated before still is: unknown ids, fields and sections, missing parameters, missing META, values out of range");
        {
            const TempFolder root;
            PolyBriskAudioProcessor source (root.folder);
            source.getPresetManager().load (0);
            const auto valid = stateAsXml (source);

            const auto restored = [&] (const juce::String& xml)
            {
                auto processor = std::make_unique<PolyBriskAudioProcessor> (root.folder);
                makeDistinctiveSound (*processor);
                restoreStateFromXml (*processor, xml);
                return processor;
            };

            // 未知のもの (別のバージョンが足したもの) は無視する
            auto p = restored (replaceOnce (replaceOnce (replaceOnce (valid, "<PARAMETERS>", "<FUTURE_SECTION a=\"1\"><X/></FUTURE_SECTION><PARAMETERS>"),
                                                         "<PARAM id=\"amp.attack\" value=\"6.0\"/>",
                                                         "<PARAM id=\"amp.attack\" value=\"6.0\" future=\"x\"/><PARAM id=\"some.future.parameter\" value=\"abc\"/>"),
                                            "<META>", "<META><FUTURE_META/>"));
            expectEquals (raw (*p, ids::ampAttack), 6.0f);
            expectEquals (p->getMetaState().getPresetInfo().name, juce::String ("Anthem Saw"));

            // 欠落したパラメーターと、値のない PARAM は既定値
            p = restored (replaceOnce (replaceOnce (valid, "<PARAM id=\"amp.attack\" value=\"6.0\"/>", ""), "<PARAM id=\"amp.sustain\" value=\"85.0\"/>", "<PARAM id=\"amp.sustain\"/>"));
            expectWithinAbsoluteError (raw (*p, ids::ampAttack), polybrisk::params::find (ids::ampAttack)->defaultValue, 0.001f);
            expectWithinAbsoluteError (raw (*p, ids::ampSustain), polybrisk::params::find (ids::ampSustain)->defaultValue, 0.001f);
            expectEquals (raw (*p, ids::oscA.unisonVoices), 7.0f);

            // 範囲の外はクランプ。指数の書き方、前後の空白も読める
            // (値の書き方は、アーキテクチャによって最後の桁が違うので、属性を id で特定して書き換える)
            p = restored (withParamValue (withParamValue (withParamValue (valid, ids::ampAttack, "1e30"), ids::ampSustain, "-1.0e+3"), ids::ampDecay, " 2.5e2 "));
            expectEquals (raw (*p, ids::ampAttack), polybrisk::params::find (ids::ampAttack)->max);
            expectEquals (raw (*p, ids::ampSustain), polybrisk::params::find (ids::ampSustain)->min);
            expectWithinAbsoluteError (raw (*p, ids::ampDecay), 250.0f, 0.001f);

            // double にも入らない大きさは、非有限として、そのパラメーターだけ既定値 (これまでと同じ)
            p = restored (replaceOnce (valid, "<PARAM id=\"amp.attack\" value=\"6.0\"/>", "<PARAM id=\"amp.attack\" value=\"1e999\"/>"));
            expectWithinAbsoluteError (raw (*p, ids::ampAttack), polybrisk::params::find (ids::ampAttack)->defaultValue, 0.001f);
            expectEquals (raw (*p, ids::oscA.unisonVoices), 7.0f);

            // META がない古い形: マクロと Gate は初期状態、表示モードはいまのまま
            p = restored (valid.upToFirstOccurrenceOf ("<META>", false, false) + "</POLYBRISK_STATE>");
            expectEquals (raw (*p, ids::ampAttack), 6.0f);
            expectEquals (p->getMetaState().getMacro (0).name, juce::String ("Macro 1"));
            expectEquals (p->getMetaState().getPresetInfo().name, juce::String ("Init"));

            // 範囲外の番号のマクロは読み飛ばす (そのマクロは初期状態)。予約済みの CC は「なし」、知らないカーブは Linear
            p = restored (replaceOnce (replaceOnce (valid, "<MACRO index=\"2\"", "<MACRO index=\"9\""), "name=\"Bright\" cc=\"-1\"", "name=\"Bright\" cc=\"64\"")
                              .replace ("deltaMax=\"0.2000000029802322\" curve=\"0\"", "deltaMax=\"55.0\" curve=\"99\""));
            expectEquals (p->getMetaState().getMacro (1).name, juce::String ("Macro 2"));
            expectEquals (p->getMetaState().getMacro (0).name, juce::String ("Bright"));
            expectEquals (p->getMetaState().getMacro (0).cc, -1);
            expectEquals (p->getMetaState().getMacro (0).mappings[0].deltaMax, 1.0f);
            expect (p->getMetaState().getMacro (0).mappings[0].curve == polybrisk::macro::Curve::linear);
            expectEquals (raw (*p, ids::ampAttack), 6.0f);

            // 短い Gate パターンは「開」で補う。知らないマクロの割当先は読み飛ばす
            p = restored (replaceOnce (valid, "gatePattern=\"1.0000,0.0000,1.0000,", "gatePattern=\"0.5000,0.2500\" was=\"").replace ("target=\"fx.eq.highGain\"", "target=\"not.a.parameter\""));
            expectEquals (p->getMetaState().getGatePattern().values[0], 0.5f);
            expectEquals (p->getMetaState().getGatePattern().values[1], 0.25f);
            expectEquals (p->getMetaState().getGatePattern().values[2], 1.0f);
            expectEquals (static_cast<int> (p->getMetaState().getMacro (0).mappings.size()), 1);
        }

        beginTest ("State calls from several threads: what the host reads is always one whole sound, never a mixture");
        {
            const TempFolder root;
            PolyBriskAudioProcessor processor (root.folder);

            // 3 つの音色と、それぞれを復元して保存し直したときの文字列 (往復で変わらない形)
            std::vector<juce::MemoryBlock> blobs;
            juce::StringArray canonical;

            for (const int index : { 0, 40, 117 })
            {
                processor.getPresetManager().load (index);
                juce::MemoryBlock blob;
                processor.getStateInformation (blob);
                processor.setStateInformation (blob.getData(), static_cast<int> (blob.getSize()));
                blob.reset();
                processor.getStateInformation (blob);
                processor.setStateInformation (blob.getData(), static_cast<int> (blob.getSize()));
                blobs.push_back (blob);
                canonical.add (stateAsXml (processor));

                // 往復で変わらない形になっていること (この前提がないと、下の判定ができない)
                juce::MemoryBlock again;
                processor.getStateInformation (again);
                expect (again == blob);
            }

            std::atomic<bool> stop { false };
            std::atomic<int> mixtures { 0 }, reads { 0 };
            juce::String firstMixture;
            juce::CriticalSection mixtureLock;

            const auto writer = [&] (int seed)
            {
                juce::Random random (seed);

                while (! stop.load())
                {
                    const auto& blob = blobs[static_cast<size_t> (random.nextInt (static_cast<int> (blobs.size())))];
                    processor.setStateInformation (blob.getData(), static_cast<int> (blob.getSize()));
                }
            };

            const auto reader = [&]
            {
                while (! stop.load())
                {
                    const auto xml = stateAsXml (processor);
                    ++reads;

                    if (! canonical.contains (xml))
                    {
                        ++mixtures;
                        const juce::ScopedLock sl (mixtureLock);
                        if (firstMixture.isEmpty())
                            firstMixture = xml;
                    }
                }
            };

            std::thread a (writer, 1), b (writer, 2), c (reader), d (reader);
            juce::Thread::sleep (1500);
            stop = true;
            a.join(); b.join(); c.join(); d.join();

            expect (reads.load() > 20, "too few reads to mean anything: " + juce::String (reads.load()));
            expectEquals (mixtures.load(), 0, "a state that is none of the three sounds: " + firstMixture.substring (0, 300));
            expect (canonical.contains (stateAsXml (processor)));
        }

        beginTest ("Loading presets on one thread while the host reads the state on another: never a mixture");
        {
            const TempFolder root;
            PolyBriskAudioProcessor processor (root.folder);
            auto& manager = processor.getPresetManager();
            juce::StringArray names;

            for (const int index : { 3, 60, 100 })
                names.add (manager.getEntry (index).info.name);

            std::atomic<bool> stop { false };
            std::atomic<int> mixtures { 0 }, reads { 0 };

            // ホスト役: 状態を読み続ける。読めた状態は、どれも「3 つのプリセットのどれか 1 つ、そのもの」のはず
            std::vector<juce::String> seen;
            juce::CriticalSection seenLock;
            manager.load (3);       // ホスト役が読み始める前に、3 つのうちの 1 つにしておく

            std::thread host ([&]
            {
                while (! stop.load())
                {
                    const auto xml = stateAsXml (processor);
                    ++reads;
                    const juce::ScopedLock sl (seenLock);
                    if (std::find (seen.begin(), seen.end(), xml) == seen.end())
                        seen.push_back (xml);
                }
            });

            juce::StringArray whole;

            for (const int index : { 3, 60, 100 })
            {
                PolyBriskAudioProcessor reference (root.folder);
                reference.getPresetManager().load (index);
                whole.add (stateAsXml (reference));
            }

            for (int i = 0; i < 300; ++i)
                manager.load (std::array<int, 3> { 3, 60, 100 }[static_cast<size_t> (i % 3)]);

            stop = true;
            host.join();

            for (const auto& xml : seen)
                mixtures += whole.contains (xml) ? 0 : 1;

            expect (reads.load() > 20);
            expectEquals (mixtures.load(), 0);
        }

        beginTest ("Results the audio thread produced before a restore are not applied to the restored sound");
        {
            const TempFolder root;
            PolyBriskAudioProcessor processor (root.folder);
            processor.getPresetManager().loadInit();
            processor.getMetaState().setMacroCc (0, 20);            // Macro 1 を CC 20 で動かす
            processor.getMetaState().setMapping (0, { ids::filterCutoff, -0.4f, 0.4f, polybrisk::macro::Curve::linear });
            setValue (processor, ids::filterCutoff, 1000.0f);
            setValue (processor, ids::macros[0], 10.0f);

            juce::MemoryBlock restored;
            processor.getStateInformation (restored);                // Macro 1 = 10 の状態

            processor.setRateAndBufferSizeDetails (48000.0, 256);
            processor.prepareToPlay (48000.0, 256);
            juce::AudioBuffer<float> buffer (2, 256);
            juce::MidiBuffer midi;
            processor.processBlock (buffer, midi);

            // CC でマクロを 100% へ。オーディオスレッドは、パラメーターへの反映をメッセージスレッドに頼む
            midi.addEvent (juce::MidiMessage::controllerEvent (1, 20, 127), 0);
            processor.processBlock (buffer, midi);
            midi.clear();

            // その反映 (タイマー) より先に、ホストが状態を復元する
            processor.setStateInformation (restored.getData(), static_cast<int> (restored.getSize()));
            processor.syncFromAudioThread();

            expectWithinAbsoluteError (raw (processor, ids::macros[0]), 10.0f, 0.001f);     // 復元した値のまま (以前は 100 になった)

            // 音にも、復元した値が使われる: マクロが動かすカットオフが、CC を受けていないインスタンスと同じになる
            // (復元した値が、CC を受けたときの値と同じ 10% である点が要: 以前は、この場合に CC の 100% が残った)
            PolyBriskAudioProcessor reference (root.folder);
            reference.setStateInformation (restored.getData(), static_cast<int> (restored.getSize()));
            reference.setRateAndBufferSizeDetails (48000.0, 256);
            reference.prepareToPlay (48000.0, 256);

            for (int i = 0; i < 200; ++i)
            {
                processor.processBlock (buffer, midi);
                reference.processBlock (buffer, midi);
            }

            const int cutoff = polybrisk::params::indexOf (ids::filterCutoff);
            expect (reference.getEffectiveValue (cutoff) < 900.0f);      // マクロ 10% で、1000 Hz より下がっている
            expectWithinAbsoluteError (processor.getEffectiveValue (cutoff), reference.getEffectiveValue (cutoff), 0.01f);

            // プリセットの読込でも同じ
            midi.addEvent (juce::MidiMessage::controllerEvent (1, 20, 127), 0);
            processor.processBlock (buffer, midi);
            midi.clear();
            processor.getPresetManager().load (0);
            const float loaded = raw (processor, ids::macros[0]);
            processor.syncFromAudioThread();
            expectEquals (raw (processor, ids::macros[0]), loaded);

            // 対照: 復元をはさまなければ、CC の値はパラメーターへ反映される (これまでどおり)
            processor.getMetaState().setMacroCc (0, 20);
            processor.processBlock (buffer, midi);
            midi.addEvent (juce::MidiMessage::controllerEvent (1, 20, 127), 0);
            processor.processBlock (buffer, midi);
            midi.clear();
            processor.syncFromAudioThread();
            expectWithinAbsoluteError (raw (processor, ids::macros[0]), 100.0f, 0.001f);
        }

        beginTest ("A state restored from a host thread, with no message loop running, plays exactly like one restored on the main thread");
        {
            const TempFolder root;
            juce::MemoryBlock blob;
            {
                PolyBriskAudioProcessor source (root.folder);
                source.getPresetManager().load (117);       // Gate とマクロを使う音色
                source.getStateInformation (blob);
            }

            const std::vector<TimedMidi> events { { 0, juce::MidiMessage::noteOn (1, 57, 0.8f) }, { 0, juce::MidiMessage::noteOn (1, 64, 0.8f) },
                                                  { 20000, juce::MidiMessage::noteOff (1, 57) }, { 20000, juce::MidiMessage::noteOff (1, 64) } };

            PolyBriskAudioProcessor onMain (root.folder);
            onMain.setStateInformation (blob.getData(), static_cast<int> (blob.getSize()));
            const auto expected = polybrisk::test::renderProcessor (onMain, 48000.0, { 256 }, 36000, events, 128.0);

            // このテストはメッセージループを回していない。復元の結果は、メッセージスレッドの処理を待たずに、すべて効いていること
            PolyBriskAudioProcessor onHostThread (root.folder);
            std::thread host ([&] { onHostThread.setStateInformation (blob.getData(), static_cast<int> (blob.getSize())); });
            host.join();
            const auto actual = polybrisk::test::renderProcessor (onHostThread, 48000.0, { 256 }, 36000, events, 128.0);

            expect (polybrisk::test::peakLevel (expected) > 0.01f);
            bool identical = true;
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < expected.getNumSamples(); ++i)
                    identical = identical && juce::exactlyEqual (expected.getSample (ch, i), actual.getSample (ch, i));

            expect (identical);
            expectEquals (stateAsXml (onHostThread), stateAsXml (onMain));
        }

        beginTest ("Preset JSON: numbers that would overflow the parser are refused, and a refused preset changes nothing");
        {
            const TempFolder root;
            PolyBriskAudioProcessor processor (root.folder);
            makeDistinctiveSound (processor);
            const auto before = stateAsXml (processor);
            auto& manager = processor.getPresetManager();

            int number = 0;
            for (const char* json : { R"({ "schemaVersion": 1, "name": "x", "parameters": { "amp.attack": 1e99999999999 } })",
                                      R"({ "schemaVersion": 1, "name": "x", "parameters": { "amp.attack": 123456789012345678901234567890 } })",
                                      R"({ "schemaVersion": 99999999999999999999, "name": "x", "parameters": {} })",
                                      R"({ "schemaVersion": 1, "name": "x", "parameters": {}, "rhythm": { "gatePattern": [1, 1e-99999999999] } })",
                                      // JUCE は '...' も文字列として読む。その中の " は、文字列を始めない (S-2)
                                      R"({ "schemaVersion": 1, "name": '"', "parameters": { "amp.attack": 1e99999999999 } })",
                                      R"({ "schemaVersion": 1, "name": 'a " b', "parameters": { "amp.attack": 123456789012345678901234567890 } })",
                                      R"({ "schemaVersion": 1, "name": 'it\'s "x"', "parameters": {}, "extra": -1E+123456 })" })
            {
                const auto file = root.folder.getChildFile ("bad" + juce::String (++number) + ".json");
                file.replaceWithText (json);
                expect (manager.importFile (file).failed(), json);
                expectEquals (stateAsXml (processor), before);
            }

            // 単引用符の文字列を使った正常なプリセットは、これまでどおり読める
            {
                const auto quoted = root.folder.getChildFile ("quoted.json");
                quoted.replaceWithText (R"({ "schemaVersion": 1, "name": 'Quoted "1e99999999999"', "author": 'it\'s me', "parameters": { "amp.attack": 12.5 } })");
                expect (manager.importFile (quoted).wasOk());
            }

            // 文字列として書かれた数値: 全体が数値のときだけ読む。それ以外は、そのパラメーターだけ既定値 (プリセット全体は読める)
            const auto file = root.folder.getChildFile ("strings.json");
            file.replaceWithText (R"({ "schemaVersion": 1, "name": "Strings", "parameters": { "amp.attack": "25.5", "amp.decay": "1e99999999999",
                                       "amp.sustain": "12abc", "amp.release": "1.5.2" },
                                       "macros": [ { "index": 1, "name": "M", "mappings": [ { "target": "filter.cutoff", "deltaMin": "1e99999999999", "deltaMax": "0.25" } ] } ] })");
            expect (manager.importFile (file).wasOk());

            int index = -1;
            for (int i = 0; i < manager.getNumPresets(); ++i)
                if (manager.getEntry (i).info.name == "Strings")
                    index = i;

            expect (index >= 0 && manager.load (index).wasOk());
            expectWithinAbsoluteError (raw (processor, ids::ampAttack), 25.5f, 0.001f);
            expectWithinAbsoluteError (raw (processor, ids::ampDecay), polybrisk::params::find (ids::ampDecay)->defaultValue, 0.001f);
            expectWithinAbsoluteError (raw (processor, ids::ampSustain), polybrisk::params::find (ids::ampSustain)->defaultValue, 0.001f);
            expectWithinAbsoluteError (raw (processor, ids::ampRelease), polybrisk::params::find (ids::ampRelease)->defaultValue, 0.001f);
            const auto mappings = processor.getMetaState().getMacro (0).mappings;
            expect (mappings.size() == 1 && juce::exactlyEqual (mappings[0].deltaMin, 0.0f) && juce::exactlyEqual (mappings[0].deltaMax, 0.25f));
        }
    }
};

StateSafetyTests stateSafetyTests;
} // namespace
