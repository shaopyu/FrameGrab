#pragma once

#include <windows.h>
#include <shellapi.h>
#include <commctrl.h>
#include <d2d1.h>
#include <dwrite.h>
#include <mpv/client.h>

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "utils.h"

class App {
public:
    App() = default;
    ~App();

    int Run(HINSTANCE instance, int showCommand, std::wstring initialFile);
    void SetInitialFile(std::wstring path);

private:
    enum class BatchMode {
        Auto,
        Custom,
    };

    struct ThemeColors;

    enum ControlId : int {
        ID_OPEN = 100,
        ID_PLAY,
        ID_BACK,
        ID_FORWARD,
        ID_MUTE,
        ID_THEME_LABEL,
        ID_THEME,
        ID_TIMELINE,
        ID_SUBTITLE_LABEL,
        ID_SUBTITLE,
        ID_OUTPUT_LABEL,
        ID_OUTPUT_MODE,
        ID_OUTPUT_EDIT,
        ID_BROWSE,
        ID_FORMAT_LABEL,
        ID_FORMAT,
        ID_QUALITY_LABEL,
        ID_QUALITY,
        ID_TAB_SINGLE,
        ID_TAB_BATCH,
        ID_TAB,
        ID_CAPTURE_SINGLE,
        ID_AUTO_RADIO,
        ID_COUNT_LABEL,
        ID_COUNT,
        ID_CUSTOM_RADIO,
        ID_TIME_EDIT,
        ID_ADD_TIME,
        ID_ADD_CURRENT,
        ID_PREVIEW_TIME,
        ID_DELETE_TIME,
        ID_TIME_LIST,
        ID_CAPTURE_BATCH,
        ID_CANCEL,
        ID_STATUS,
        ID_PROGRESS,
    };

    static constexpr UINT WM_APP_FILE_LOADED = WM_APP + 1;
    static constexpr UINT WM_APP_END_FILE_ERROR = WM_APP + 2;
    static constexpr UINT WM_APP_CAPTURE_PROGRESS = WM_APP + 3;
    static constexpr UINT WM_APP_CAPTURE_DONE = WM_APP + 4;
    static constexpr UINT WM_APP_OPEN_INITIAL = WM_APP + 5;

    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);

    bool CreateMainWindow(HINSTANCE instance, int showCommand);
    void CreateControls();
    void CreateUiFonts();
    void ApplyControlTheme(HWND control);
    void ApplyVisualTheme();
    void UpdateThemeCombo();
    bool SystemUsesDarkTheme() const;
    const ThemeColors& Colors() const;
    void LayoutControls();
    void PaintBackground();
    void PaintTimeline(HWND control);
    void PaintProgressBar(HWND control);
    void PaintComboBox(HWND control);
    void PaintStatic(HWND control);
    void DrawControlFrame(HWND control);
    void DrawInputBorder(HWND control);
    void DrawOwnerControl(const DRAWITEMSTRUCT* item);
    void DrawRadioButton(const DRAWITEMSTRUCT* item);

    static LRESULT CALLBACK TimelineSubclassProc(HWND hwnd, UINT message, WPARAM wParam,
                                                 LPARAM lParam, UINT_PTR subclassId,
                                                 DWORD_PTR refData);
    static LRESULT CALLBACK ProgressSubclassProc(HWND hwnd, UINT message, WPARAM wParam,
                                                 LPARAM lParam, UINT_PTR subclassId,
                                                 DWORD_PTR refData);
    static LRESULT CALLBACK ComboBoxSubclassProc(HWND hwnd, UINT message, WPARAM wParam,
                                                 LPARAM lParam, UINT_PTR subclassId,
                                                 DWORD_PTR refData);
    static LRESULT CALLBACK EditSubclassProc(HWND hwnd, UINT message, WPARAM wParam,
                                             LPARAM lParam, UINT_PTR subclassId,
                                             DWORD_PTR refData);
    static LRESULT CALLBACK StaticSubclassProc(HWND hwnd, UINT message, WPARAM wParam,
                                               LPARAM lParam, UINT_PTR subclassId,
                                               DWORD_PTR refData);

    void OnCommand(int id, int notificationCode, HWND control);
    void OnNotify(const NMHDR* header);
    void OnTimelineScroll(int code);
    void OnDropFiles(HDROP drop);
    void OnFileLoaded();
    void OnMpvEndFileError();
    void OnCaptureProgress(int completed, int total, double seconds);
    void OnCaptureDone(int success);

    bool EnsurePlayer();
    void ShutdownPlayer();
    void MpvEventLoop();
    bool SetMpvOption(const char* name, const char* value);
    bool SetMpvPropertyString(const char* name, const char* value);
    bool GetMpvDouble(const char* name, double& value) const;
    bool GetMpvFlag(const char* name, bool& value) const;
    int RunMpvCommand(const char* const* args);
    std::wstring MpvErrorText(int code) const;

    void OpenVideo(const std::wstring& path);
    void ShowOpenDialog();
    void ShowOutputFolderDialog();
    void RefreshSubtitleTracks();
    void ApplySubtitleSelection();
    void UpdatePlaybackUi();
    void UpdateTabVisibility();
    void UpdateBatchPreviewList();
    std::vector<double> CurrentBatchTimes() const;
    int CurrentAutoCount() const;
    int CurrentQuality() const;
    ImageFormat CurrentImageFormat() const;
    std::wstring CurrentOutputFolder() const;
    void UpdateOutputModeUi();
    void SeekTo(double seconds, bool exact, bool pauseAfterSeek);
    void TogglePlayPause();
    void Nudge(double deltaSeconds);
    void ToggleMute();

    void AddCustomTimeFromEditor();
    void AddCurrentTimeMarker();
    void PreviewSelectedTime();
    void DeleteSelectedTime();
    void StartSingleCapture();
    void StartBatchCapture();
    void StartCapture(std::vector<double> times, const std::wstring& mode, int autoCount);
    void CaptureWorker(std::vector<double> times, std::wstring mode, int autoCount);
    bool CaptureOne(double seconds, const std::wstring& mode, int index, std::wstring& error);
    bool WaitForSeek(double targetSeconds, std::wstring& error);
    void FinishCaptureThread();
    void SetCaptureBusy(bool busy);
    void SetStatus(const std::wstring& text, bool error = false);
    void SaveSettings();
    void LoadSettings();
    std::wstring SettingsPath() const;

    int Scale(int value) const;
    int CurrentDpi() const;

    HINSTANCE instance_ = nullptr;
    HWND hwnd_ = nullptr;
    HWND preview_ = nullptr;
    HWND openButton_ = nullptr;
    HWND playButton_ = nullptr;
    HWND backButton_ = nullptr;
    HWND forwardButton_ = nullptr;
    HWND muteButton_ = nullptr;
    HWND themeLabel_ = nullptr;
    HWND themeCombo_ = nullptr;
    HWND timeline_ = nullptr;
    HWND timeLabel_ = nullptr;
    HWND subtitleLabel_ = nullptr;
    HWND subtitleCombo_ = nullptr;
    HWND outputLabel_ = nullptr;
    HWND outputModeCombo_ = nullptr;
    HWND outputEdit_ = nullptr;
    HWND browseButton_ = nullptr;
    HWND formatLabel_ = nullptr;
    HWND formatCombo_ = nullptr;
    HWND qualityLabel_ = nullptr;
    HWND qualityEdit_ = nullptr;
    HWND tabSingleButton_ = nullptr;
    HWND tabBatchButton_ = nullptr;
    HWND singleCaptureButton_ = nullptr;
    HWND autoRadio_ = nullptr;
    HWND countLabel_ = nullptr;
    HWND countEdit_ = nullptr;
    HWND customRadio_ = nullptr;
    HWND timeEdit_ = nullptr;
    HWND addTimeButton_ = nullptr;
    HWND addCurrentButton_ = nullptr;
    HWND previewTimeButton_ = nullptr;
    HWND deleteTimeButton_ = nullptr;
    HWND timeList_ = nullptr;
    HWND batchCaptureButton_ = nullptr;
    HWND cancelButton_ = nullptr;
    HWND statusLabel_ = nullptr;
    HWND progressBar_ = nullptr;

    std::vector<HWND> buttons_;
    std::vector<HWND> themedControls_;
    HFONT uiFont_ = nullptr;
    HBRUSH backgroundBrush_ = nullptr;
    HBRUSH inputBrush_ = nullptr;
    HBRUSH listBrush_ = nullptr;
    HBRUSH buttonBrush_ = nullptr;

    ID2D1Factory* d2dFactory_ = nullptr;
    IDWriteFactory* dwriteFactory_ = nullptr;
    ID2D1HwndRenderTarget* renderTarget_ = nullptr;
    ID2D1LinearGradientBrush* backgroundGradient_ = nullptr;
    ID2D1SolidColorBrush* panelBrush_ = nullptr;
    ID2D1SolidColorBrush* panelBorderBrush_ = nullptr;
    ID2D1SolidColorBrush* accentBrush_ = nullptr;
    IDWriteTextFormat* titleFormat_ = nullptr;
    IDWriteTextFormat* subtitleFormat_ = nullptr;

    mpv_handle* mpv_ = nullptr;
    std::atomic<bool> eventThreadRunning_{false};
    std::thread eventThread_;
    std::mutex mpvErrorMutex_;
    std::wstring pendingMpvError_;

    std::wstring initialFile_;
    std::wstring currentVideoPath_;
    std::wstring currentVideoStem_;
    std::wstring outputFolder_;
    std::vector<SubtitleTrack> subtitleTracks_;
    std::vector<double> customTimes_;
    std::vector<double> displayedBatchTimes_;

    double duration_ = 0.0;
    double currentTime_ = 0.0;
    bool playerReady_ = false;
    bool fileLoaded_ = false;
    bool timelineDragging_ = false;
    bool showSubtitles_ = false;
    bool closing_ = false;

    ImageFormat imageFormat_ = ImageFormat::Png;
    ThemeMode themeMode_ = ThemeMode::System;
    OutputMode outputMode_ = OutputMode::CustomDirectory;
    bool darkTheme_ = true;
    bool applyingTheme_ = false;
    int quality_ = 92;
    int autoCount_ = 3;
    BatchMode batchMode_ = BatchMode::Auto;
    int activeTab_ = 0;
    int lastCaptureCompleted_ = 0;
    int lastCaptureTotal_ = 0;
    int subtitleRefreshAttempts_ = 0;

    std::atomic<bool> captureRunning_{false};
    std::atomic<bool> captureCancelRequested_{false};
    std::thread captureThread_;
    std::wstring captureMode_;
    int captureAutoCount_ = 0;
    std::wstring captureError_;
    bool captureSucceeded_ = false;
    bool captureShowSubtitles_ = false;
    int64_t captureSubtitleId_ = 0;
    ImageFormat captureImageFormat_ = ImageFormat::Png;
    int captureQuality_ = 92;
    std::wstring captureOutputFolder_;
    std::wstring captureVideoStem_;

    UINT_PTR timerId_ = 1;
};
