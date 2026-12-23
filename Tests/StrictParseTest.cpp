#include <cmath>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <string>

#include "StrictParse.h"

#define CHECK(cond)                                                                         \
    do                                                                                      \
    {                                                                                       \
        if (!(cond))                                                                        \
        {                                                                                   \
            std::cerr << "FAILED: " << #cond << " at line " << __LINE__ << std::endl;       \
            std::exit(1);                                                                   \
        }                                                                                   \
    } while (false)

namespace
{
// The "current value" an invalid entry must keep. Deliberately not
// 0.0: the pre-fix parsers returned 0.0 on failure, so a 0.0 fallback
// would not discriminate the fix.
constexpr double kCurrent = 7.5;

void checkParsed(const std::optional<double>& got, double expected)
{
    CHECK(got.has_value());
    CHECK(std::abs(*got - expected) < 1e-12);
}

// Fix 2026-12-23 (P0-3): 36 cases for the strict parsers, split over
// the three levels: the raw number grammar (tryParseDouble), the
// number-plus-unit grammar (tryParseDoubleWithSuffix), and the
// per-parameter wrappers (parseDbValue / parsePanValue /
// parseStandardValue), which return the current value on failure.
void testTryParseDouble()
{
    checkParsed(sdtune::tryParseDouble("42"), 42.0);
    checkParsed(sdtune::tryParseDouble("-3.5"), -3.5);
    checkParsed(sdtune::tryParseDouble("+12"), 12.0);
    checkParsed(sdtune::tryParseDouble(".5"), 0.5);
    checkParsed(sdtune::tryParseDouble("5."), 5.0);
    checkParsed(sdtune::tryParseDouble("1e3"), 1000.0);
    checkParsed(sdtune::tryParseDouble("  42  "), 42.0);

    CHECK(! sdtune::tryParseDouble("").has_value());
    CHECK(! sdtune::tryParseDouble("12abc").has_value());
    CHECK(! sdtune::tryParseDouble("inf").has_value());
    CHECK(! sdtune::tryParseDouble("0x10").has_value());
    CHECK(! sdtune::tryParseDouble("1.2.3").has_value());

    std::cout << "  [OK] tryParseDouble: 12 cases\n";
}

void testTryParseDoubleWithSuffix()
{
    checkParsed(sdtune::tryParseDoubleWithSuffix("-3.5 dB", "dB"), -3.5);
    checkParsed(sdtune::tryParseDoubleWithSuffix("-3.5dB", "dB"), -3.5);
    checkParsed(sdtune::tryParseDoubleWithSuffix("-3.5 DB", "dB"), -3.5);
    checkParsed(sdtune::tryParseDoubleWithSuffix("50.0 %", "%"), 50.0);
    checkParsed(sdtune::tryParseDoubleWithSuffix("440.0 Hz", "Hz"), 440.0);
    checkParsed(sdtune::tryParseDoubleWithSuffix("42", "dB"), 42.0);

    CHECK(! sdtune::tryParseDoubleWithSuffix("-3.5 ms", "dB").has_value());
    CHECK(! sdtune::tryParseDoubleWithSuffix("12abc", "dB").has_value());

    std::cout << "  [OK] tryParseDoubleWithSuffix: 8 cases\n";
}

void testParseDbValue()
{
    CHECK(sdtune::parseDbValue("MUTE", kCurrent) == -60.0);
    CHECK(sdtune::parseDbValue("mute", kCurrent) == -60.0);
    CHECK(sdtune::parseDbValue("-3.5 dB", kCurrent) == -3.5);
    CHECK(sdtune::parseDbValue("0", kCurrent) == 0.0);
    CHECK(sdtune::parseDbValue("12abc", kCurrent) == kCurrent);
    CHECK(sdtune::parseDbValue("", kCurrent) == kCurrent);
    CHECK(sdtune::parseDbValue("L 12", kCurrent) == kCurrent);

    std::cout << "  [OK] parseDbValue: 7 cases\n";
}

void testParsePanValue()
{
    CHECK(sdtune::parsePanValue("C", kCurrent) == 0.0);
    CHECK(sdtune::parsePanValue("c", kCurrent) == 0.0);
    CHECK(sdtune::parsePanValue("L 12", kCurrent) == -12.0);
    CHECK(sdtune::parsePanValue("R12", kCurrent) == 12.0);
    CHECK(sdtune::parsePanValue("L12x", kCurrent) == kCurrent);
    CHECK(sdtune::parsePanValue("-25", kCurrent) == -25.0);

    std::cout << "  [OK] parsePanValue: 6 cases\n";
}

void testParseStandardValue()
{
    CHECK(sdtune::parseStandardValue("50.0 %", "%", kCurrent) == 50.0);
    CHECK(sdtune::parseStandardValue("12abc", "%", kCurrent) == kCurrent);
    CHECK(sdtune::parseStandardValue("", "%", kCurrent) == kCurrent);

    std::cout << "  [OK] parseStandardValue: 3 cases\n";
}
} // namespace

int main()
{
    std::cout << "Running StrictParseTest (36 cases)...\n";
    testTryParseDouble();
    testTryParseDoubleWithSuffix();
    testParseDbValue();
    testParsePanValue();
    testParseStandardValue();
    std::cout << "All StrictParseTest checks PASSED.\n";
    return 0;
}
