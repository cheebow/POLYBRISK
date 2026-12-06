#include "state/NumberText.h"

#include <cheebow/audio/StrictNumberText.h>

/* CheebowAudioKit の厳密な数値の解析 (cheebow::audio::strict、SDK 0.8.0) の上の薄い層 (docs/DECISIONS.md D-088)。
   規則は 0.1.1 までの POLYBRISK の実装と同じ (Kit の既定の Policy: 指数が 5 桁以上なら断る)。Kit の strict は、
   この実装と FMLUME・FXtend の実装から作り、ビットが一致することを確かめてある (Kit の K-8、D-058)。 */
namespace polybrisk::text
{

namespace strict = cheebow::audio::strict;

bool isDecimal (std::string_view text) noexcept                                     { return strict::isDecimal (text); }
std::optional<double> parseDecimal (std::string_view text)                          { return strict::parseDecimal (text); }
std::optional<float> parseDecimalFloat (std::string_view text)                      { return strict::parseDecimalFloat (text); }
std::optional<int> parseInteger (std::string_view text)                             { return strict::parseInteger (text); }
std::optional<double> parseValueText (std::string_view text, std::string_view unit) { return strict::parseValueText (text, unit); }

} // namespace polybrisk::text
