#include "utils.h"

#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <filesystem>
#include <iomanip>
#include <sstream>

namespace fs = std::filesystem;

std::string NarrowUtf8(std::wstring_view value) {
    if (value.empty()) {
        return {};
    }
    const int required = WideCharToMultiByte(
        CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()),
        nullptr, 0, nullptr, nullptr);
    if (required <= 0) {
        return {};
    }
    std::string result(static_cast<size_t>(required), '\0');
    WideCharToMultiByte(
        CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()),
        result.data(), required, nullptr, nullptr);
    return result;
}

std::wstring WidenUtf8(std::string_view value) {
    if (value.empty()) {
        return {};
    }
    const int required = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()),
        nullptr, 0);
    if (required <= 0) {
        return {};
    }
    std::wstring result(static_cast<size_t>(required), L'\0');
    MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()),
        result.data(), required);
    return result;
}

std::wstring SubtitleTrack::DisplayLabel() const {
    std::wostringstream stream;
    if (!language.empty()) {
        stream << language;
    }
    if (!title.empty()) {
        if (stream.tellp() > 0) {
            stream << L" | ";
        }
        stream << title;
    }
    if (!codec.empty()) {
        if (stream.tellp() > 0) {
            stream << L" | ";
        }
        stream << codec;
    }
    if (image) {
        if (stream.tellp() > 0) {
            stream << L" | ";
        }
        stream << L"位图";
    }
    if (stream.tellp() == 0) {
        stream << L"字幕 #" << id;
    }
    return stream.str();
}

std::wstring FormatTime(double seconds, bool milliseconds) {
    if (!std::isfinite(seconds) || seconds < 0.0) {
        seconds = 0.0;
    }
    const int64_t totalMillis = static_cast<int64_t>(std::llround(seconds * 1000.0));
    const int64_t hours = totalMillis / 3'600'000;
    const int64_t minutes = (totalMillis / 60'000) % 60;
    const int64_t secs = (totalMillis / 1'000) % 60;
    const int64_t millis = totalMillis % 1'000;

    std::wostringstream stream;
    stream << std::setfill(L'0') << std::setw(2) << hours << L":"
           << std::setw(2) << minutes << L":" << std::setw(2) << secs;
    if (milliseconds) {
        stream << L"." << std::setw(3) << millis;
    }
    return stream.str();
}

std::optional<double> ParseTime(std::wstring_view text) {
    std::wstring value(text);
    value.erase(value.begin(), std::find_if(value.begin(), value.end(), [](wchar_t c) {
        return !std::iswspace(c);
    }));
    value.erase(std::find_if(value.rbegin(), value.rend(), [](wchar_t c) {
        return !std::iswspace(c);
    }).base(), value.end());
    if (value.empty()) {
        return std::nullopt;
    }
    std::replace(value.begin(), value.end(), L',', L'.');

    std::vector<std::wstring> parts;
    size_t start = 0;
    while (start <= value.size()) {
        const size_t pos = value.find(L':', start);
        parts.push_back(value.substr(start, pos == std::wstring::npos ? std::wstring::npos : pos - start));
        if (pos == std::wstring::npos) {
            break;
        }
        start = pos + 1;
    }
    if (parts.size() > 3) {
        return std::nullopt;
    }

    auto parsePart = [](const std::wstring& part, bool allowFraction) -> std::optional<double> {
        if (part.empty()) {
            return std::nullopt;
        }
        try {
            size_t used = 0;
            const double value = std::stod(part, &used);
            if (used != part.size() || !std::isfinite(value) || value < 0.0) {
                return std::nullopt;
            }
            if (!allowFraction && value != std::floor(value)) {
                return std::nullopt;
            }
            return value;
        } catch (...) {
            return std::nullopt;
        }
    };

    if (parts.size() == 1) {
        return parsePart(parts[0], true);
    }

    const auto first = parsePart(parts[0], false);
    if (!first) {
        return std::nullopt;
    }
    if (parts.size() == 2) {
        const auto secondsPart = parsePart(parts[1], true);
        if (!secondsPart || *secondsPart >= 60.0) {
            return std::nullopt;
        }
        return *first * 60.0 + *secondsPart;
    }

    const auto second = parsePart(parts[1], false);
    const auto third = parsePart(parts[2], true);
    if (!second || !third || *second >= 60.0 || *third >= 60.0) {
        return std::nullopt;
    }
    return *first * 3600.0 + *second * 60.0 + *third;
}

std::vector<double> CalculateAutoTimes(double durationSeconds, int count) {
    std::vector<double> result;
    if (!std::isfinite(durationSeconds) || durationSeconds <= 0.0 || count <= 0) {
        return result;
    }
    result.reserve(static_cast<size_t>(count));
    for (int i = 1; i <= count; ++i) {
        result.push_back(durationSeconds * static_cast<double>(i) / static_cast<double>(count + 1));
    }
    return result;
}

std::wstring SanitizeFilename(std::wstring_view value) {
    std::wstring result;
    result.reserve(value.size());
    for (wchar_t ch : value) {
        if (ch < 32 || wcschr(L"<>:\"/\\|?*", ch) != nullptr) {
            result.push_back(L'_');
        } else {
            result.push_back(ch);
        }
    }
    while (!result.empty() && (result.back() == L'.' || result.back() == L' ')) {
        result.pop_back();
    }
    if (result.empty()) {
        result = L"video";
    }
    return result;
}

std::wstring ExtensionForFormat(ImageFormat format) {
    switch (format) {
    case ImageFormat::Jpeg:
        return L"jpg";
    case ImageFormat::Webp:
        return L"webp";
    case ImageFormat::Png:
    default:
        return L"png";
    }
}

const wchar_t* DisplayNameForFormat(ImageFormat format) {
    switch (format) {
    case ImageFormat::Jpeg:
        return L"JPEG";
    case ImageFormat::Webp:
        return L"WebP";
    case ImageFormat::Png:
    default:
        return L"PNG";
    }
}

ImageFormat FormatFromDisplayName(std::wstring_view value) {
    if (value == L"JPEG" || value == L"JPG") {
        return ImageFormat::Jpeg;
    }
    if (value == L"WebP" || value == L"WEBP") {
        return ImageFormat::Webp;
    }
    return ImageFormat::Png;
}

const char* ThemeModeSettingValue(ThemeMode mode) {
    switch (mode) {
    case ThemeMode::Dark:
        return "dark";
    case ThemeMode::Light:
        return "light";
    case ThemeMode::System:
    default:
        return "system";
    }
}

ThemeMode ThemeModeFromSettingValue(std::string_view value) {
    if (value == "dark") {
        return ThemeMode::Dark;
    }
    if (value == "light") {
        return ThemeMode::Light;
    }
    return ThemeMode::System;
}

const char* OutputModeSettingValue(OutputMode mode) {
    return mode == OutputMode::SourceDirectory ? "source" : "custom";
}

OutputMode OutputModeFromSettingValue(std::string_view value) {
    return value == "source" ? OutputMode::SourceDirectory : OutputMode::CustomDirectory;
}

std::wstring ContainingDirectory(std::wstring_view filePath) {
    if (filePath.empty()) {
        return {};
    }
    return std::filesystem::path(filePath).parent_path().wstring();
}

bool EnsureDirectory(const std::wstring& path) {
    if (path.empty()) {
        return false;
    }
    std::error_code error;
    if (fs::exists(fs::path(path), error)) {
        return !error && fs::is_directory(fs::path(path), error);
    }
    return fs::create_directories(fs::path(path), error) && !error;
}

std::wstring GetKnownFolder(REFKNOWNFOLDERID id) {
    PWSTR raw = nullptr;
    const HRESULT hr = SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &raw);
    if (FAILED(hr) || !raw) {
        if (raw) {
            CoTaskMemFree(raw);
        }
        return {};
    }
    std::wstring result(raw);
    CoTaskMemFree(raw);
    return result;
}

std::wstring GetLocalAppDataDir() {
    return GetKnownFolder(FOLDERID_LocalAppData);
}

std::wstring GetDefaultOutputDir() {
    const std::wstring pictures = GetKnownFolder(FOLDERID_Pictures);
    if (!pictures.empty()) {
        return JoinPath(pictures, L"FrameGrab");
    }
    const std::wstring profile = GetKnownFolder(FOLDERID_Profile);
    return profile.empty() ? L"FrameGrab" : JoinPath(profile, L"Pictures\\FrameGrab");
}

std::wstring GetExecutableDir() {
    std::wstring buffer(MAX_PATH, L'\0');
    for (;;) {
        const DWORD copied = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (copied == 0) {
            return {};
        }
        if (copied < buffer.size() - 1) {
            buffer.resize(copied);
            fs::path path(buffer);
            return path.parent_path().wstring();
        }
        buffer.resize(buffer.size() * 2);
    }
}

std::wstring JoinPath(const std::wstring& left, const std::wstring& right) {
    if (left.empty()) {
        return right;
    }
    if (right.empty()) {
        return left;
    }
    fs::path result(left);
    result /= right;
    return result.wstring();
}

std::wstring MakeCapturePath(
    const std::wstring& directory,
    const std::wstring& videoStem,
    const std::wstring& mode,
    int index,
    double seconds,
    ImageFormat format,
    std::wstring* actualPath) {
    const std::wstring safeStem = SanitizeFilename(videoStem);
    const std::wstring timestamp = FormatTime(seconds, true);
    std::wstring stamp = timestamp;
    std::replace(stamp.begin(), stamp.end(), L':', L'-');
    std::wostringstream name;
    name << safeStem << L"_" << mode;
    if (index > 0) {
        name << L"_" << std::setfill(L'0') << std::setw(2) << index;
    }
    name << L"_" << stamp << L"." << ExtensionForFormat(format);

    std::wstring candidate = JoinPath(directory, name.str());
    int suffix = 2;
    std::error_code error;
    while (fs::exists(fs::path(candidate), error)) {
        error.clear();
        std::wostringstream collision;
        collision << safeStem << L"_" << mode;
        if (index > 0) {
            collision << L"_" << std::setfill(L'0') << std::setw(2) << index;
        }
        collision << L"_" << stamp << L"_" << suffix++ << L"." << ExtensionForFormat(format);
        candidate = JoinPath(directory, collision.str());
    }
    if (actualPath) {
        *actualPath = candidate;
    }
    return candidate;
}
