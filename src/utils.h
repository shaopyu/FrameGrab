#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

enum class ImageFormat {
    Png,
    Jpeg,
    Webp,
};

enum class ThemeMode {
    System,
    Dark,
    Light,
};

enum class OutputMode {
    CustomDirectory,
    SourceDirectory,
};

struct SubtitleTrack {
    int64_t id = 0;
    std::wstring language;
    std::wstring title;
    std::wstring codec;
    bool image = false;

    std::wstring DisplayLabel() const;
};

std::string NarrowUtf8(std::wstring_view value);
std::wstring WidenUtf8(std::string_view value);

std::wstring FormatTime(double seconds, bool milliseconds = true);
std::optional<double> ParseTime(std::wstring_view text);
std::vector<double> CalculateAutoTimes(double durationSeconds, int count);

std::wstring SanitizeFilename(std::wstring_view value);
std::wstring ExtensionForFormat(ImageFormat format);
const wchar_t* DisplayNameForFormat(ImageFormat format);
ImageFormat FormatFromDisplayName(std::wstring_view value);
const char* ThemeModeSettingValue(ThemeMode mode);
ThemeMode ThemeModeFromSettingValue(std::string_view value);
const char* OutputModeSettingValue(OutputMode mode);
OutputMode OutputModeFromSettingValue(std::string_view value);
std::wstring ContainingDirectory(std::wstring_view filePath);

bool EnsureDirectory(const std::wstring& path);
std::wstring GetLocalAppDataDir();
std::wstring GetDefaultOutputDir();
std::wstring GetExecutableDir();
std::wstring JoinPath(const std::wstring& left, const std::wstring& right);
std::wstring MakeCapturePath(
    const std::wstring& directory,
    const std::wstring& videoStem,
    const std::wstring& mode,
    int index,
    double seconds,
    ImageFormat format,
    std::wstring* actualPath = nullptr);
