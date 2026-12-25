#pragma once

// Strict knob-value parsers (fix 2026-12-23, P0-3, range extension).
// Moved here from PluginEditor.cpp so Tests/StrictParseTest.cpp can
// exercise them. JUCE-free on purpose (std::string in/out): the
// editor converts juce::String at the call sites, and the DSP test
// target does not link JUCE.
//
// Semantics (see Tests/StrictParseTest.cpp for the 36 cases):
//  - tryParseDouble: strict decimal grammar only. std::strtod with an
//    end-pointer check, so trailing garbage ("12abc") fails instead of
//    being silently accepted, and a failed parse is distinguishable
//    from a valid 0.0 (which juce::String::getDoubleValue() cannot
//    tell apart). Only '.' is the decimal separator; inf/nan/hex
//    floats are rejected.
//  - tryParseDoubleWithSuffix: the number may be followed by
//    whitespace and the unit suffix (case-insensitive). This keeps
//    the text-box round-trip working: the formatters print
//    "-3.5 dB", "50.0 %", "+12 st", "440.0 Hz", so entering the
//    displayed text unchanged must still parse.
//  - parseDbValue / parsePanValue / parseStandardValue: the
//    per-parameter wrappers the editor used to build inline. An
//    invalid entry returns the current value instead of 0.0.

#include <charconv>
#include <cmath>
#include <optional>
#include <string>

namespace sdtune
{

namespace detail
{
inline std::string trimAscii(const std::string& s)
{
    const std::size_t first = s.find_first_not_of(" \t\n\r\f\v");
    if (first == std::string::npos)
        return {};
    const std::size_t last = s.find_last_not_of(" \t\n\r\f\v");
    return s.substr(first, last - first + 1);
}

inline char toUpperAscii(char c) noexcept
{
    return (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : c;
}

inline std::string toUpperAscii(const std::string& s)
{
    std::string out = s;
    for (char& c : out)
        c = toUpperAscii(c);
    return out;
}

inline bool equalsIgnoreCaseAscii(const std::string& a, const std::string& b) noexcept
{
    if (a.size() != b.size())
        return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (toUpperAscii(a[i]) != toUpperAscii(b[i]))
            return false;
    return true;
}
} // namespace detail

// Strict decimal-number grammar check on the exact span strtod
// consumed. Rejects "inf"/"nan"/hex floats ("0x..."), which strtod
// would otherwise accept as a number.
inline bool isStrictDecimalSpan(const char* begin, const char* end)
{
    const char* p = begin;
    if (p < end && (*p == '+' || *p == '-'))
        ++p;
    bool digitsBefore = false;
    bool digitsAfter = false;
    while (p < end && *p >= '0' && *p <= '9')
    {
        ++p;
        digitsBefore = true;
    }
    if (p < end && *p == '.')
    {
        ++p;
        while (p < end && *p >= '0' && *p <= '9')
        {
            ++p;
            digitsAfter = true;
        }
    }
    if (! digitsBefore && ! digitsAfter)
        return false;
    if (p < end && (*p == 'e' || *p == 'E'))
    {
        ++p;
        if (p < end && (*p == '+' || *p == '-'))
            ++p;
        bool expDigits = false;
        while (p < end && *p >= '0' && *p <= '9')
        {
            ++p;
            expDigits = true;
        }
        if (! expDigits)
            return false;
    }
    return p == end;
}

inline std::optional<double> tryParseDouble(const std::string& text)
{
    const std::string s = detail::trimAscii(text);
    if (s.empty())
        return std::nullopt;
    const char* begin = s.c_str();
    const char* strEnd = begin + s.size();
    if (! isStrictDecimalSpan(begin, strEnd))
        return std::nullopt;
    const char* parseBegin = (*begin == '+') ? (begin + 1) : begin;
    double v = 0.0;
    const auto res = std::from_chars(parseBegin, strEnd, v);
    if (res.ec != std::errc{} || res.ptr != strEnd || ! std::isfinite(v))
        return std::nullopt;
    return v;
}

inline std::optional<double> tryParseDoubleWithSuffix(const std::string& text, const std::string& suffix)
{
    const std::string s = detail::trimAscii(text);
    if (s.empty())
        return std::nullopt;
    const char* begin = s.c_str();
    const char* strEnd = begin + s.size();
    const char* parseBegin = (*begin == '+') ? (begin + 1) : begin;
    double v = 0.0;
    const auto res = std::from_chars(parseBegin, strEnd, v);
    if (res.ec != std::errc{} || res.ptr == parseBegin || ! isStrictDecimalSpan(begin, res.ptr) || ! std::isfinite(v))
        return std::nullopt;
    const std::string rest = detail::trimAscii(std::string(res.ptr, strEnd));
    if (rest.empty())
        return v;
    if (! suffix.empty() && detail::equalsIgnoreCaseAscii(rest, suffix))
        return v;
    return std::nullopt;
}

// "MUTE" (case-insensitive) means -60 dB; otherwise a strict number
// with an optional "dB" suffix. Anything else keeps the current value.
inline double parseDbValue(const std::string& text, double currentValue)
{
    if (detail::equalsIgnoreCaseAscii(detail::trimAscii(text), "MUTE"))
        return -60.0;
    if (auto v = tryParseDoubleWithSuffix(text, "dB"))
        return *v;
    return currentValue;
}

// "C"/"0" means centre; "L<n>"/"R<n>" (with optional space) mean
// -n/+n; otherwise a plain strict number. Anything else keeps the
// current value.
inline double parsePanValue(const std::string& text, double currentValue)
{
    const std::string t = detail::toUpperAscii(detail::trimAscii(text));
    if (t == "C" || t == "0")
        return 0.0;
    if (t.starts_with("L") || t.starts_with("R"))
    {
        const bool negative = t.starts_with("L");
        if (auto v = tryParseDouble(detail::trimAscii(t.substr(1))))
            return negative ? -*v : *v;
        return currentValue;
    }
    if (auto v = tryParseDouble(t))
        return *v;
    return currentValue;
}

// Strict number with the knob's own unit suffix ("" accepts a bare
// number). Anything else keeps the current value.
inline double parseStandardValue(const std::string& text, const std::string& suffix, double currentValue)
{
    if (auto v = tryParseDoubleWithSuffix(text, suffix))
        return *v;
    return currentValue;
}

} // namespace sdtune
