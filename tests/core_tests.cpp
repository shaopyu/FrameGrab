#include "utils.h"

#include <cmath>
#include <iostream>
#include <string>

namespace {
int failures = 0;

void Expect(bool condition, const std::string& message) {
    if (!condition) {
        ++failures;
        std::cerr << "FAIL: " << message << '\n';
    }
}

bool Near(double a, double b, double epsilon = 1e-6) {
    return std::fabs(a - b) <= epsilon;
}
}

int main() {
    Expect(Near(ParseTime(L"1:02:03.500").value_or(-1), 3723.5), "parse hh:mm:ss");
    Expect(Near(ParseTime(L"02:30").value_or(-1), 150.0), "parse mm:ss");
    Expect(Near(ParseTime(L"12.25").value_or(-1), 12.25), "parse seconds");
    Expect(Near(ParseTime(L" 1,5 ").value_or(-1), 1.5), "parse comma decimal");
    Expect(!ParseTime(L"1:99").has_value(), "reject invalid seconds");
    Expect(!ParseTime(L"-1").has_value(), "reject negative");

    const auto times = CalculateAutoTimes(3600.0, 3);
    Expect(times.size() == 3, "auto count");
    Expect(Near(times[0], 900.0) && Near(times[1], 1800.0) && Near(times[2], 2700.0),
           "auto positions are quartiles");
    Expect(CalculateAutoTimes(0.0, 3).empty(), "zero duration rejected");
    Expect(CalculateAutoTimes(100.0, 0).empty(), "zero count rejected");

    Expect(FormatTime(3723.5) == L"01:02:03.500", "format timestamp");
    Expect(SanitizeFilename(L"a<b>:c?.mp4") == L"a_b__c_.mp4", "sanitize filename");
    Expect(ThemeModeFromSettingValue("dark") == ThemeMode::Dark, "parse dark theme setting");
    Expect(ThemeModeFromSettingValue("light") == ThemeMode::Light, "parse light theme setting");
    Expect(ThemeModeFromSettingValue("unknown") == ThemeMode::System, "fallback theme setting");
    Expect(std::string(ThemeModeSettingValue(ThemeMode::System)) == "system", "serialize system theme");
    Expect(OutputModeFromSettingValue("source") == OutputMode::SourceDirectory,
           "parse source output mode");
    Expect(OutputModeFromSettingValue("custom") == OutputMode::CustomDirectory,
           "parse custom output mode");
    Expect(OutputModeFromSettingValue("unknown") == OutputMode::CustomDirectory,
           "fallback output mode");
    Expect(std::string(OutputModeSettingValue(OutputMode::SourceDirectory)) == "source",
           "serialize source output mode");
    Expect(ContainingDirectory(L"C:\\videos\\demo.mkv") == L"C:\\videos",
           "derive source directory");

    std::wstring path;
    const auto generated = MakeCapturePath(L"C:\\out", L"demo.mp4", L"auto", 2, 75.0,
                                           ImageFormat::Png, &path);
    Expect(path == generated && path.find(L"demo.mp4_auto_02_00-01-15.000.png") != std::wstring::npos,
           "capture path shape");

    if (failures == 0) {
        std::cout << "core_tests: all tests passed\n";
        return 0;
    }
    std::cerr << "core_tests: " << failures << " failures\n";
    return 1;
}
