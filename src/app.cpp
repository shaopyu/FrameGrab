#include "app.h"

#include <windowsx.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <uxtheme.h>
#include <dwmapi.h>
#include <d2d1helper.h>
#include <dwrite.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <climits>
#include <sstream>
#include <system_error>

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE_BEFORE_20H1
#define DWMWA_USE_IMMERSIVE_DARK_MODE_BEFORE_20H1 19
#endif
#ifndef DWMWA_BORDER_COLOR
#define DWMWA_BORDER_COLOR 34
#endif
#ifndef DWMWA_CAPTION_COLOR
#define DWMWA_CAPTION_COLOR 35
#endif
#ifndef DWMWA_TEXT_COLOR
#define DWMWA_TEXT_COLOR 36
#endif

struct App::ThemeColors {
    COLORREF window;
    COLORREF panel;
    COLORREF panelBorder;
    COLORREF text;
    COLORREF mutedText;
    COLORREF disabledText;
    COLORREF inputBackground;
    COLORREF inputBorder;
    COLORREF inputFocusBorder;
    COLORREF listBackground;
    COLORREF buttonBackground;
    COLORREF buttonBorder;
    COLORREF buttonPressed;
    COLORREF tabInactiveBackground;
    COLORREF tabInactiveBorder;
    COLORREF accent;
    COLORREF accentBorder;
    COLORREF accentPressed;
    COLORREF accentText;
    COLORREF dangerBackground;
    COLORREF dangerBorder;
    COLORREF dangerPressed;
    COLORREF dangerText;
    COLORREF disabledBackground;
    COLORREF disabledBorder;
    COLORREF trackBackground;
    COLORREF trackDisabled;
    D2D1_COLOR_F gradientStart;
    D2D1_COLOR_F gradientMiddle;
    D2D1_COLOR_F gradientEnd;
    D2D1_COLOR_F d2dPanel;
    D2D1_COLOR_F d2dPanelBorder;
    D2D1_COLOR_F d2dAccent;
};

namespace {
constexpr wchar_t kWindowClass[] = L"FrameGrab.MainWindow";
constexpr wchar_t kWindowTitle[] = L"帧取 FrameGrab";
constexpr wchar_t kPreviewClass[] = L"FrameGrab.Preview";

constexpr UINT_PTR kTimelineSubclassId = 1;
constexpr UINT_PTR kProgressSubclassId = 2;
constexpr UINT_PTR kComboSubclassId = 3;
constexpr UINT_PTR kEditSubclassId = 4;
constexpr UINT_PTR kStaticSubclassId = 5;

constexpr DWORD kComboControlStyle = CBS_DROPDOWNLIST | WS_VSCROLL | WS_BORDER;
// Single-line EDIT controls top-align text; use a multiline control with a centered format rect.
constexpr DWORD kCenteredEditStyle = ES_MULTILINE | ES_AUTOHSCROLL | ES_NOHIDESEL | WS_BORDER;

bool ReadSystemDarkTheme() {
    DWORD lightTheme = 1;
    DWORD size = sizeof(lightTheme);
    DWORD type = 0;
    const LSTATUS status = RegGetValueW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"AppsUseLightTheme", RRF_RT_REG_DWORD, &type,
        &lightTheme, &size);
    return status == ERROR_SUCCESS && type == REG_DWORD && lightTheme == 0;
}

D2D1_COLOR_F D2DColor(COLORREF color, float alpha = 1.0f) {
    return D2D1::ColorF(GetRValue(color) / 255.0f, GetGValue(color) / 255.0f,
                        GetBValue(color) / 255.0f, alpha);
}

template <typename T>
void SafeRelease(T*& value) {
    if (value) {
        value->Release();
        value = nullptr;
    }
}

std::wstring WindowText(HWND hwnd) {
    const int length = GetWindowTextLengthW(hwnd);
    std::wstring result(static_cast<size_t>(length + 1), L'\0');
    if (length > 0) {
        GetWindowTextW(hwnd, result.data(), length + 1);
    }
    result.resize(static_cast<size_t>(length));
    return result;
}

void SetControlFont(HWND control, HFONT font) {
    if (control && font) {
        SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    }
}

const mpv_node* MapValue(const mpv_node& node, const char* key) {
    if (node.format != MPV_FORMAT_NODE_MAP || !node.u.list) {
        return nullptr;
    }
    for (int i = 0; i < node.u.list->num; ++i) {
        if (node.u.list->keys[i] && std::string(node.u.list->keys[i]) == key) {
            return &node.u.list->values[i];
        }
    }
    return nullptr;
}

std::string NodeString(const mpv_node& node, const char* key) {
    const mpv_node* value = MapValue(node, key);
    if (!value || value->format != MPV_FORMAT_STRING || !value->u.string) {
        return {};
    }
    return value->u.string;
}

int64_t NodeInt64(const mpv_node& node, const char* key, int64_t fallback = 0) {
    const mpv_node* value = MapValue(node, key);
    if (!value || value->format != MPV_FORMAT_INT64) {
        return fallback;
    }
    return value->u.int64;
}

bool NodeFlag(const mpv_node& node, const char* key, bool fallback = false) {
    const mpv_node* value = MapValue(node, key);
    if (!value) {
        return fallback;
    }
    if (value->format == MPV_FORMAT_FLAG) {
        return value->u.flag != 0;
    }
    if (value->format == MPV_FORMAT_INT64) {
        return value->u.int64 != 0;
    }
    return fallback;
}

LRESULT CALLBACK PreviewWindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(hwnd, &paint);
        RECT rect{};
        GetClientRect(hwnd, &rect);
        FillRect(dc, &rect, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(115, 125, 145));
        DrawTextW(dc, L"拖放视频文件到此处", -1, &rect,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        EndPaint(hwnd, &paint);
        return 0;
    }
    default:
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }
}

std::wstring FormatDuration(double seconds) {
    return FormatTime(seconds, false);
}
}

App::~App() {
    FinishCaptureThread();
    ShutdownPlayer();

    if (timerId_ && hwnd_) {
        KillTimer(hwnd_, timerId_);
    }
    SafeRelease(backgroundGradient_);
    SafeRelease(panelBrush_);
    SafeRelease(panelBorderBrush_);
    SafeRelease(accentBrush_);
    SafeRelease(renderTarget_);
    SafeRelease(titleFormat_);
    SafeRelease(d2dFactory_);
    SafeRelease(dwriteFactory_);

    if (uiFont_) {
        DeleteObject(uiFont_);
        uiFont_ = nullptr;
    }
    if (backgroundBrush_) {
        DeleteObject(backgroundBrush_);
        backgroundBrush_ = nullptr;
    }
    if (inputBrush_) {
        DeleteObject(inputBrush_);
        inputBrush_ = nullptr;
    }
    if (listBrush_) {
        DeleteObject(listBrush_);
        listBrush_ = nullptr;
    }
    if (buttonBrush_) {
        DeleteObject(buttonBrush_);
        buttonBrush_ = nullptr;
    }
}

void App::SetInitialFile(std::wstring path) {
    initialFile_ = std::move(path);
}

int App::Run(HINSTANCE instance, int showCommand, std::wstring initialFile) {
    instance_ = instance;
    initialFile_ = std::move(initialFile);
    if (!CreateMainWindow(instance_, showCommand)) {
        return 1;
    }

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return static_cast<int>(message.wParam);
}

bool App::CreateMainWindow(HINSTANCE instance, int showCommand) {
    LoadSettings();
    darkTheme_ = themeMode_ == ThemeMode::Dark ||
                 (themeMode_ == ThemeMode::System && ReadSystemDarkTheme());
    backgroundBrush_ = CreateSolidBrush(Colors().window);

    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    windowClass.lpfnWndProc = &App::WindowProc;
    windowClass.hInstance = instance;
    windowClass.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
    windowClass.hIconSm = LoadIconW(instance, MAKEINTRESOURCEW(1));
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.lpszClassName = kWindowClass;
    windowClass.hbrBackground = nullptr;
    RegisterClassExW(&windowClass);

    WNDCLASSEXW previewClass{};
    previewClass.cbSize = sizeof(previewClass);
    previewClass.style = CS_HREDRAW | CS_VREDRAW;
    previewClass.lpfnWndProc = &PreviewWindowProc;
    previewClass.hInstance = instance;
    previewClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    previewClass.lpszClassName = kPreviewClass;
    previewClass.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    RegisterClassExW(&previewClass);

    D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &d2dFactory_);

    const UINT dpi = GetDpiForSystem();
    RECT workArea{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);
    const int width = std::min(static_cast<int>((workArea.right - workArea.left) * 0.86),
                               MulDiv(1280, static_cast<int>(dpi), 96));
    const int height = std::min(static_cast<int>((workArea.bottom - workArea.top) * 0.88),
                                MulDiv(820, static_cast<int>(dpi), 96));
    const int x = workArea.left + ((workArea.right - workArea.left) - width) / 2;
    const int y = workArea.top + ((workArea.bottom - workArea.top) - height) / 2;

    hwnd_ = CreateWindowExW(
        0, kWindowClass, kWindowTitle,
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        x, y, width, height, nullptr, nullptr, instance, this);
    if (!hwnd_) {
        return false;
    }

    ApplyVisualTheme();

    ShowWindow(hwnd_, showCommand);
    UpdateWindow(hwnd_);
    SetTimer(hwnd_, timerId_, 100, nullptr);

    if (!initialFile_.empty()) {
        PostMessageW(hwnd_, WM_APP_OPEN_INITIAL, 0, 0);
    }
    return true;
}

LRESULT CALLBACK App::WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    App* app = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        app = static_cast<App*>(create->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
        app->hwnd_ = hwnd;
    }
    if (app) {
        return app->HandleMessage(message, wParam, lParam);
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

LRESULT App::HandleMessage(UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_CREATE:
        CreateControls();
        return 0;

    case WM_SIZE:
        if (renderTarget_) {
            renderTarget_->Resize(D2D1::SizeU(LOWORD(lParam), HIWORD(lParam)));
        }
        LayoutControls();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return 0;

    case WM_DPICHANGED: {
        const RECT* suggested = reinterpret_cast<const RECT*>(lParam);
        SetWindowPos(hwnd_, nullptr, suggested->left, suggested->top,
                     suggested->right - suggested->left, suggested->bottom - suggested->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        CreateUiFonts();
        LayoutControls();
        RedrawWindow(hwnd_, nullptr, nullptr,
                     RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
        return 0;
    }

    case WM_GETMINMAXINFO: {
        auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
        info->ptMinTrackSize.x = Scale(900);
        info->ptMinTrackSize.y = Scale(600);
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT: {
        PAINTSTRUCT paint{};
        BeginPaint(hwnd_, &paint);
        PaintBackground();
        EndPaint(hwnd_, &paint);
        return 0;
    }

    case WM_SETTINGCHANGE:
    case WM_SYSCOLORCHANGE:
    case WM_THEMECHANGED:
        if (themeMode_ == ThemeMode::System) {
            ApplyVisualTheme();
        } else if (message == WM_THEMECHANGED) {
            ApplyVisualTheme();
        }
        return 0;

    case WM_CTLCOLORSTATIC: {
        HDC dc = reinterpret_cast<HDC>(wParam);
        HWND control = reinterpret_cast<HWND>(lParam);
        const ThemeColors& colors = Colors();
        const bool input = control == outputEdit_ || control == subtitleCombo_ ||
                           control == formatCombo_ || control == themeCombo_ ||
                           control == outputModeCombo_;
        SetTextColor(dc, IsWindowEnabled(control) ? colors.text : colors.disabledText);
        SetBkColor(dc, input ? colors.inputBackground : colors.window);
        SetBkMode(dc, TRANSPARENT);
        return reinterpret_cast<LRESULT>(input ? inputBrush_ : backgroundBrush_);
    }

    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX: {
        HDC dc = reinterpret_cast<HDC>(wParam);
        HWND control = reinterpret_cast<HWND>(lParam);
        const ThemeColors& colors = Colors();
        SetTextColor(dc, IsWindowEnabled(control) ? colors.text : colors.disabledText);
        SetBkColor(dc, message == WM_CTLCOLORLISTBOX ? colors.listBackground
                                                     : colors.inputBackground);
        return reinterpret_cast<LRESULT>(message == WM_CTLCOLORLISTBOX
                                             ? listBrush_ : inputBrush_);
    }

    case WM_CTLCOLORBTN: {
        HDC dc = reinterpret_cast<HDC>(wParam);
        const ThemeColors& colors = Colors();
        SetTextColor(dc, colors.text);
        SetBkColor(dc, colors.window);
        return reinterpret_cast<LRESULT>(buttonBrush_);
    }

    case WM_DRAWITEM:
        DrawOwnerControl(reinterpret_cast<DRAWITEMSTRUCT*>(lParam));
        return TRUE;

    case WM_MEASUREITEM: {
        auto* measure = reinterpret_cast<MEASUREITEMSTRUCT*>(lParam);
        if (measure && measure->CtlType == ODT_COMBOBOX) {
            measure->itemHeight = static_cast<UINT>(Scale(26));
            return TRUE;
        }
        return 0;
    }

    case WM_COMMAND:
        OnCommand(LOWORD(wParam), HIWORD(wParam), reinterpret_cast<HWND>(lParam));
        return 0;

    case WM_NOTIFY:
        OnNotify(reinterpret_cast<NMHDR*>(lParam));
        return 0;

    case WM_HSCROLL:
        if (reinterpret_cast<HWND>(lParam) == timeline_) {
            OnTimelineScroll(LOWORD(wParam));
        }
        return 0;

    case WM_DROPFILES:
        OnDropFiles(reinterpret_cast<HDROP>(wParam));
        return 0;

    case WM_TIMER:
        if (wParam == timerId_) {
            UpdatePlaybackUi();
        } else if (wParam == 2 && fileLoaded_) {
            if (subtitleTracks_.empty() && subtitleRefreshAttempts_ < 20) {
                ++subtitleRefreshAttempts_;
                RefreshSubtitleTracks();
                if (!subtitleTracks_.empty()) {
                    KillTimer(hwnd_, 2);
                    SetMpvPropertyString("sid", "no");
                    SetMpvPropertyString("sub-visibility", "no");
                }
            } else {
                KillTimer(hwnd_, 2);
            }
        }
        return 0;

    case WM_APP_FILE_LOADED:
        OnFileLoaded();
        return 0;

    case WM_APP_END_FILE_ERROR:
        OnMpvEndFileError();
        return 0;

    case WM_APP_CAPTURE_PROGRESS:
        OnCaptureProgress(static_cast<int>(wParam), lastCaptureTotal_,
                          static_cast<double>(static_cast<int64_t>(lParam)) / 1000.0);
        return 0;

    case WM_APP_CAPTURE_DONE:
        OnCaptureDone(static_cast<int>(wParam));
        return 0;

    case WM_APP_OPEN_INITIAL:
        if (!initialFile_.empty()) {
            std::wstring path = std::move(initialFile_);
            initialFile_.clear();
            OpenVideo(path);
        }
        return 0;

    case WM_CLOSE:
        if (!closing_) {
            closing_ = true;
            captureCancelRequested_.store(true);
            FinishCaptureThread();
            SaveSettings();
            ShutdownPlayer();
            DestroyWindow(hwnd_);
        }
        return 0;

    case WM_DESTROY:
        KillTimer(hwnd_, timerId_);
        KillTimer(hwnd_, 2);
        timerId_ = 0;
        DragAcceptFiles(hwnd_, FALSE);
        PostQuitMessage(0);
        return 0;

    default:
        return DefWindowProcW(hwnd_, message, wParam, lParam);
    }
}
void App::CreateControls() {
    auto create = [this](const wchar_t* className, const wchar_t* text, DWORD style,
                         DWORD exStyle, int id) -> HWND {
        HWND control = CreateWindowExW(
            exStyle, className, text, WS_CHILD | WS_VISIBLE | style,
            0, 0, 10, 10, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
            instance_, nullptr);
        if (control) {
            ApplyControlTheme(control);
        }
        return control;
    };

    preview_ = create(kPreviewClass, L"", WS_CLIPSIBLINGS, 0, 0);
    openButton_ = create(L"BUTTON", L"打开视频", BS_OWNERDRAW, 0, ID_OPEN);
    playButton_ = create(L"BUTTON", L"播放", BS_OWNERDRAW, 0, ID_PLAY);
    backButton_ = create(L"BUTTON", L"-5 秒", BS_OWNERDRAW, 0, ID_BACK);
    forwardButton_ = create(L"BUTTON", L"+5 秒", BS_OWNERDRAW, 0, ID_FORWARD);
    muteButton_ = create(L"BUTTON", L"静音", BS_OWNERDRAW, 0, ID_MUTE);
    themeLabel_ = create(L"STATIC", L"主题", SS_OWNERDRAW | SS_CENTERIMAGE, 0, ID_THEME_LABEL);
    themeCombo_ = create(L"COMBOBOX", L"", kComboControlStyle, 0, ID_THEME);

    timeLabel_ = create(L"STATIC", L"00:00:00 / 00:00:00", SS_OWNERDRAW | SS_CENTERIMAGE, 0, 0);
    timeline_ = create(TRACKBAR_CLASSW, L"", TBS_NOTICKS | TBS_HORZ, 0, ID_TIMELINE);

    subtitleLabel_ = create(L"STATIC", L"内嵌字幕", SS_OWNERDRAW, 0, ID_SUBTITLE_LABEL);
    subtitleCombo_ = create(L"COMBOBOX", L"", kComboControlStyle, 0, ID_SUBTITLE);
    outputLabel_ = create(L"STATIC", L"输出文件夹", SS_OWNERDRAW, 0, ID_OUTPUT_LABEL);
    outputModeCombo_ = create(L"COMBOBOX", L"", kComboControlStyle, 0, ID_OUTPUT_MODE);
    outputEdit_ = create(L"EDIT", L"", kCenteredEditStyle | ES_READONLY, 0, ID_OUTPUT_EDIT);
    browseButton_ = create(L"BUTTON", L"选择", BS_OWNERDRAW, 0, ID_BROWSE);
    formatLabel_ = create(L"STATIC", L"图片格式", SS_OWNERDRAW, 0, ID_FORMAT_LABEL);
    formatCombo_ = create(L"COMBOBOX", L"", kComboControlStyle, 0, ID_FORMAT);
    qualityLabel_ = create(L"STATIC", L"质量", SS_OWNERDRAW, 0, ID_QUALITY_LABEL);
    qualityEdit_ = create(L"EDIT", L"92", kCenteredEditStyle | ES_NUMBER, 0, ID_QUALITY);

    tabSingleButton_ = create(L"BUTTON", L"单张截图", BS_OWNERDRAW, 0, ID_TAB_SINGLE);
    tabBatchButton_ = create(L"BUTTON", L"多张截图", BS_OWNERDRAW, 0, ID_TAB_BATCH);
    singleCaptureButton_ = create(L"BUTTON", L"截取当前帧", BS_OWNERDRAW, 0, ID_CAPTURE_SINGLE);

    autoRadio_ = create(L"BUTTON", L"按数量自动均分", BS_OWNERDRAW | WS_GROUP, 0, ID_AUTO_RADIO);
    countLabel_ = create(L"STATIC", L"张数", SS_OWNERDRAW, 0, ID_COUNT_LABEL);
    countEdit_ = create(L"EDIT", L"3", kCenteredEditStyle | ES_NUMBER, 0, ID_COUNT);
    customRadio_ = create(L"BUTTON", L"自定义时间点", BS_OWNERDRAW, 0, ID_CUSTOM_RADIO);


    timeEdit_ = create(L"EDIT", L"", kCenteredEditStyle, 0, ID_TIME_EDIT);
    addTimeButton_ = create(L"BUTTON", L"添加", BS_OWNERDRAW, 0, ID_ADD_TIME);
    addCurrentButton_ = create(L"BUTTON", L"添加当前位置", BS_OWNERDRAW, 0, ID_ADD_CURRENT);
    previewTimeButton_ = create(L"BUTTON", L"预览", BS_OWNERDRAW, 0, ID_PREVIEW_TIME);
    deleteTimeButton_ = create(L"BUTTON", L"删除", BS_OWNERDRAW, 0, ID_DELETE_TIME);
    timeList_ = create(L"LISTBOX", L"",
                       WS_BORDER | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | WS_HSCROLL,
                       0, ID_TIME_LIST);
    batchCaptureButton_ = create(L"BUTTON", L"开始批量截图", BS_OWNERDRAW, 0, ID_CAPTURE_BATCH);
    cancelButton_ = create(L"BUTTON", L"取消", BS_OWNERDRAW, 0, ID_CANCEL);
    statusLabel_ = create(L"STATIC", L"拖放视频文件，或点击“打开视频”", SS_OWNERDRAW | SS_ENDELLIPSIS, 0, ID_STATUS);
    progressBar_ = create(PROGRESS_CLASSW, L"", PBS_SMOOTH, 0, ID_PROGRESS);
    const LONG_PTR progressExStyle = GetWindowLongPtrW(progressBar_, GWL_EXSTYLE);
    SetWindowLongPtrW(progressBar_, GWL_EXSTYLE, progressExStyle & ~WS_EX_STATICEDGE);
    SetWindowPos(progressBar_, nullptr, 0, 0, 0, 0,
                 SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);

    SetWindowSubclass(timeline_, &App::TimelineSubclassProc, kTimelineSubclassId,
                      reinterpret_cast<DWORD_PTR>(this));
    SetWindowSubclass(progressBar_, &App::ProgressSubclassProc, kProgressSubclassId,
                      reinterpret_cast<DWORD_PTR>(this));
    for (HWND combo : {subtitleCombo_, outputModeCombo_, formatCombo_, themeCombo_}) {
        SetWindowSubclass(combo, &App::ComboBoxSubclassProc, kComboSubclassId,
                          reinterpret_cast<DWORD_PTR>(this));
    }
    for (HWND edit : {outputEdit_, qualityEdit_, countEdit_, timeEdit_}) {
        SetWindowSubclass(edit, &App::EditSubclassProc, kEditSubclassId,
                          reinterpret_cast<DWORD_PTR>(this));
    }
    SetWindowSubclass(timeList_, &App::EditSubclassProc, kEditSubclassId,
                      reinterpret_cast<DWORD_PTR>(this));

    SendMessageW(progressBar_, PBM_SETRANGE32, 0, 100);
    SendMessageW(progressBar_, PBM_SETPOS, 0, 0);
    SendMessageW(timeEdit_, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"例如 00:25:00.000"));
    SendMessageW(countEdit_, EM_SETLIMITTEXT, 3, 0);
    SendMessageW(qualityEdit_, EM_SETLIMITTEXT, 3, 0);
    SendMessageW(outputModeCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"指定文件夹"));
    SendMessageW(outputModeCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"源视频目录"));
    SendMessageW(formatCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"PNG"));
    SendMessageW(formatCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"JPEG"));
    SendMessageW(formatCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"WebP"));
    SendMessageW(themeCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"跟随系统"));
    SendMessageW(themeCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"深色"));
    SendMessageW(themeCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"浅色"));
    SendMessageW(outputModeCombo_, CB_SETCURSEL,
                 outputMode_ == OutputMode::SourceDirectory ? 1 : 0, 0);
    SendMessageW(formatCombo_, CB_SETCURSEL,
                 imageFormat_ == ImageFormat::Jpeg ? 1 : imageFormat_ == ImageFormat::Webp ? 2 : 0, 0);
    SendMessageW(themeCombo_, CB_SETCURSEL, static_cast<WPARAM>(themeMode_), 0);



    subtitleTracks_.clear();
    RefreshSubtitleTracks();

    for (HWND button : buttons_) {
        SetControlFont(button, uiFont_);
    }
    CreateUiFonts();

    SetWindowTextW(qualityEdit_, std::to_wstring(quality_).c_str());
    SetWindowTextW(countEdit_, std::to_wstring(autoCount_).c_str());
    UpdateOutputModeUi();

    DragAcceptFiles(hwnd_, TRUE);
    UpdateTabVisibility();
    LayoutControls();
    UpdatePlaybackUi();
    SetCaptureBusy(false);
}

const App::ThemeColors& App::Colors() const {
    static const ThemeColors dark{
        RGB(15, 18, 25), RGB(19, 23, 32), RGB(39, 48, 64),
        RGB(228, 233, 244), RGB(146, 156, 176), RGB(113, 121, 137),
        RGB(30, 35, 46), RGB(67, 78, 100), RGB(64, 137, 255),
        RGB(22, 27, 36), RGB(38, 45, 59), RGB(67, 78, 100), RGB(29, 35, 47),
        RGB(30, 36, 48), RGB(55, 64, 81), RGB(34, 103, 238), RGB(64, 137, 255),
        RGB(23, 76, 194), RGB(255, 255, 255), RGB(104, 47, 60), RGB(152, 75, 93),
        RGB(77, 35, 45), RGB(255, 235, 239), RGB(31, 35, 44), RGB(48, 54, 66),
        RGB(57, 66, 84), RGB(42, 49, 62),
        D2DColor(RGB(9, 13, 23)), D2DColor(RGB(13, 17, 27)), D2DColor(RGB(7, 8, 12)),
        D2DColor(RGB(19, 23, 32), 0.96f), D2DColor(RGB(40, 49, 66), 0.92f),
        D2DColor(RGB(37, 110, 255)),
    };
    static const ThemeColors light{
        RGB(242, 245, 250), RGB(255, 255, 255), RGB(210, 218, 231),
        RGB(31, 38, 52), RGB(91, 103, 123), RGB(151, 160, 176),
        RGB(255, 255, 255), RGB(196, 205, 219), RGB(32, 99, 220),
        RGB(255, 255, 255), RGB(236, 241, 248), RGB(198, 207, 221), RGB(223, 230, 240),
        RGB(240, 244, 249), RGB(203, 212, 225), RGB(32, 99, 220), RGB(73, 132, 236),
        RGB(24, 80, 190), RGB(255, 255, 255), RGB(253, 235, 238), RGB(229, 167, 176),
        RGB(248, 218, 223), RGB(151, 32, 47), RGB(234, 238, 244), RGB(214, 221, 231),
        RGB(213, 220, 231), RGB(228, 233, 240),
        D2DColor(RGB(244, 248, 254)), D2DColor(RGB(236, 242, 250)), D2DColor(RGB(248, 250, 253)),
        D2DColor(RGB(255, 255, 255), 0.97f), D2DColor(RGB(210, 218, 231), 0.90f),
        D2DColor(RGB(32, 99, 220)),
    };
    return darkTheme_ ? dark : light;
}

bool App::SystemUsesDarkTheme() const {
    return ReadSystemDarkTheme();
}

void App::ApplyControlTheme(HWND control) {
    if (!control) {
        return;
    }
    if (std::find(themedControls_.begin(), themedControls_.end(), control) == themedControls_.end()) {
        themedControls_.push_back(control);
    }
    SetWindowTheme(control, L"", L"");
    if (uiFont_) {
        SetControlFont(control, uiFont_);
    }
    wchar_t className[64]{};
    if (GetClassNameW(control, className, ARRAYSIZE(className)) > 0 &&
        _wcsicmp(className, L"Static") == 0) {
        SetWindowSubclass(control, &App::StaticSubclassProc, kStaticSubclassId,
                          reinterpret_cast<DWORD_PTR>(this));
    }
    COMBOBOXINFO info{};
    info.cbSize = sizeof(info);
    if (GetComboBoxInfo(control, &info) && info.hwndList) {
        SetWindowTheme(info.hwndList, L"", L"");
    }
}

void App::ApplyVisualTheme() {
    if (applyingTheme_) {
        return;
    }
    applyingTheme_ = true;
    darkTheme_ = themeMode_ == ThemeMode::Dark ||
                 (themeMode_ == ThemeMode::System && SystemUsesDarkTheme());
    const ThemeColors& colors = Colors();

    if (backgroundBrush_) DeleteObject(backgroundBrush_);
    if (inputBrush_) DeleteObject(inputBrush_);
    if (listBrush_) DeleteObject(listBrush_);
    if (buttonBrush_) DeleteObject(buttonBrush_);
    backgroundBrush_ = CreateSolidBrush(colors.window);
    inputBrush_ = CreateSolidBrush(colors.inputBackground);
    listBrush_ = CreateSolidBrush(colors.listBackground);
    buttonBrush_ = CreateSolidBrush(colors.window);

    SafeRelease(backgroundGradient_);
    SafeRelease(panelBrush_);
    SafeRelease(panelBorderBrush_);
    SafeRelease(accentBrush_);

    if (hwnd_) {
        const BOOL dark = darkTheme_ ? TRUE : FALSE;
        DwmSetWindowAttribute(hwnd_, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
        DwmSetWindowAttribute(hwnd_, DWMWA_USE_IMMERSIVE_DARK_MODE_BEFORE_20H1,
                              &dark, sizeof(dark));
        COLORREF caption = darkTheme_ ? RGB(20, 24, 32) : RGB(246, 248, 252);
        COLORREF text = colors.text;
        COLORREF border = colors.panelBorder;
        DwmSetWindowAttribute(hwnd_, DWMWA_CAPTION_COLOR, &caption, sizeof(caption));
        DwmSetWindowAttribute(hwnd_, DWMWA_TEXT_COLOR, &text, sizeof(text));
        DwmSetWindowAttribute(hwnd_, DWMWA_BORDER_COLOR, &border, sizeof(border));
    }

    for (HWND control : themedControls_) {
        ApplyControlTheme(control);
        RedrawWindow(control, nullptr, nullptr,
                     RDW_INVALIDATE | RDW_ERASE | RDW_FRAME);
    }
    UpdateThemeCombo();

    if (progressBar_) {
        SendMessageW(progressBar_, PBM_SETBKCOLOR, 0, static_cast<LPARAM>(colors.inputBackground));
        SendMessageW(progressBar_, PBM_SETBARCOLOR, 0, static_cast<LPARAM>(colors.accent));
    }
    if (hwnd_) {
        RedrawWindow(hwnd_, nullptr, nullptr,
                     RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
    }
    applyingTheme_ = false;
}

void App::UpdateThemeCombo() {
    if (!themeCombo_) {
        return;
    }
    SendMessageW(themeCombo_, CB_SETCURSEL, static_cast<WPARAM>(themeMode_), 0);
    InvalidateRect(themeCombo_, nullptr, FALSE);
}

void App::CreateUiFonts() {
    if (uiFont_) {
        DeleteObject(uiFont_);
        uiFont_ = nullptr;
    }
    const int dpi = CurrentDpi();
    uiFont_ = CreateFontW(
        -MulDiv(10, dpi, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");

    for (HWND control : themedControls_) {
        SetControlFont(control, uiFont_);
    }
    for (HWND edit : {outputEdit_, qualityEdit_, countEdit_, timeEdit_}) {
        if (edit) {
            SendMessageW(edit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN,
                         MAKELPARAM(Scale(5), Scale(5)));
        }
    }
    SetControlFont(preview_, uiFont_);
    SetControlFont(timeLabel_, uiFont_);
    SetControlFont(statusLabel_, uiFont_);

    if (!dwriteFactory_) {
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                            reinterpret_cast<IUnknown**>(&dwriteFactory_));
    }
    if (dwriteFactory_) {
        SafeRelease(titleFormat_);
        dwriteFactory_->CreateTextFormat(
            L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL, 23.0f, L"zh-CN", &titleFormat_);
        if (titleFormat_ && accentBrush_) {
            titleFormat_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
    }
}

void App::CenterEditText(HWND control) {
    if (!control || (GetWindowLongPtrW(control, GWL_STYLE) & ES_MULTILINE) == 0) {
        return;
    }
    RECT client{};
    GetClientRect(control, &client);
    if (client.right <= client.left || client.bottom <= client.top) {
        return;
    }

    HDC dc = GetDC(control);
    if (!dc) {
        return;
    }
    HFONT font = uiFont_ ? uiFont_ : static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
    HGDIOBJ oldFont = SelectObject(dc, font);
    TEXTMETRICW metrics{};
    GetTextMetricsW(dc, &metrics);
    if (oldFont) {
        SelectObject(dc, oldFont);
    }
    ReleaseDC(control, dc);

    const int clientHeight = client.bottom - client.top;
    const int lineHeight = std::max(1, static_cast<int>(metrics.tmHeight));
    const int top = std::max(0, (clientHeight - lineHeight) / 2);
    RECT formatRect{
        Scale(5),
        top,
        std::max(Scale(6), static_cast<int>(client.right) - Scale(4)),
        std::min(static_cast<int>(client.bottom), top + lineHeight + Scale(2)),
    };
    SendMessageW(control, EM_SETRECTNP, 0, reinterpret_cast<LPARAM>(&formatRect));
}

int App::CurrentDpi() const {
    return hwnd_ ? static_cast<int>(GetDpiForWindow(hwnd_)) : 96;
}

int App::Scale(int value) const {
    return MulDiv(value, CurrentDpi(), 96);
}

void App::LayoutControls() {
    if (!hwnd_) {
        return;
    }
    RECT client{};
    GetClientRect(hwnd_, &client);
    const int width = client.right - client.left;
    const int height = client.bottom - client.top;
    const int margin = Scale(18);
    const int top = Scale(58);
    const int gap = Scale(14);
    const int rightWidth = Scale(360);
    const int bottomMargin = Scale(18);
    const int transportHeight = Scale(94);
    const int panelPadding = Scale(16);
    const int inputHeight = Scale(25);
    const int previewWidth = std::max(Scale(430), width - (margin * 2) - rightWidth - gap);
    const int previewHeight = std::max(Scale(260), height - top - transportHeight - bottomMargin - Scale(8));
    const int rightX = margin + previewWidth + gap;
    const int rightHeight = std::max(Scale(420), height - top - bottomMargin);
    const int transportY = top + previewHeight + Scale(6);
    const int rightInnerX = rightX + panelPadding;
    const int rightInnerWidth = std::max(Scale(1), rightWidth - (panelPadding * 2));
    const int rightInnerTop = top + panelPadding;
    const int rightInnerBottom = top + rightHeight - panelPadding;

    auto move = [](HWND control, int x, int y, int w, int h) {
        if (control) {
            MoveWindow(control, x, y, std::max(1, w), std::max(1, h), TRUE);
        }
    };

    const int openX = width - margin - Scale(120);
    const int themeWidth = Scale(112);
    const int themeX = openX - Scale(12) - themeWidth;
    move(themeLabel_, themeX - Scale(42), Scale(16), Scale(36), Scale(28));
    move(themeCombo_, themeX, Scale(16), themeWidth, Scale(142));
    move(openButton_, openX, Scale(13), Scale(120), Scale(34));
    move(preview_, margin, top, previewWidth, previewHeight);

    const int rowY = transportY + Scale(8);
    int x = margin;
    move(backButton_, x, rowY, Scale(72), Scale(30)); x += Scale(78);
    move(playButton_, x, rowY, Scale(82), Scale(30)); x += Scale(88);
    move(forwardButton_, x, rowY, Scale(72), Scale(30)); x += Scale(78);
    move(muteButton_, x, rowY, Scale(68), Scale(30)); x += Scale(76);
    move(timeLabel_, x, rowY, previewWidth - (x - margin) - Scale(8), Scale(30));
    move(timeline_, margin, rowY + Scale(38), previewWidth, Scale(34));

    move(subtitleLabel_, rightInnerX, rightInnerTop, rightInnerWidth, Scale(22));
    move(subtitleCombo_, rightInnerX, rightInnerTop + Scale(22), rightInnerWidth, Scale(250));
    move(outputLabel_, rightInnerX, rightInnerTop + Scale(62),
         rightInnerWidth - Scale(120), Scale(22));
    move(outputModeCombo_, rightInnerX + rightInnerWidth - Scale(112),
         rightInnerTop + Scale(56), Scale(112), Scale(142));
    move(outputEdit_, rightInnerX, rightInnerTop + Scale(84),
         rightInnerWidth - Scale(82), inputHeight);
    move(browseButton_, rightInnerX + rightInnerWidth - Scale(74),
         rightInnerTop + Scale(84), Scale(74), Scale(28));
    move(formatLabel_, rightInnerX, rightInnerTop + Scale(126), Scale(88), Scale(22));
    move(formatCombo_, rightInnerX, rightInnerTop + Scale(148), Scale(112), Scale(240));
    const int qualityX = rightInnerX + Scale(132);
    move(qualityLabel_, qualityX, rightInnerTop + Scale(126), Scale(54), Scale(22));
    move(qualityEdit_, qualityX, rightInnerTop + Scale(148), Scale(64), inputHeight);

    const int tabY = rightInnerTop + Scale(196);
    const int tabGap = Scale(6);
    const int tabButtonWidth = (rightInnerWidth - tabGap) / 2;
    move(tabSingleButton_, rightInnerX, tabY, tabButtonWidth, Scale(34));
    move(tabBatchButton_, rightInnerX + tabButtonWidth + tabGap, tabY,
         tabButtonWidth, Scale(34));

    const int innerX = rightInnerX;
    const int innerY = tabY + Scale(34);
    const int innerWidth = rightInnerWidth;
    const int captureButtonY = rightInnerBottom - Scale(114);

    move(singleCaptureButton_, innerX, captureButtonY, innerWidth, Scale(40));

    move(autoRadio_, innerX, innerY + Scale(8), Scale(155), Scale(26));
    move(countLabel_, innerX + Scale(164), innerY + Scale(10), Scale(48), Scale(22));
    move(countEdit_, innerX + Scale(214), innerY + Scale(6), Scale(58), inputHeight);
    move(customRadio_, innerX, innerY + Scale(42), Scale(155), Scale(26));
    move(timeEdit_, innerX, innerY + Scale(76), innerWidth - Scale(88), inputHeight);
    move(addTimeButton_, innerX + innerWidth - Scale(80), innerY + Scale(76),
         Scale(72), Scale(28));
    move(addCurrentButton_, innerX, innerY + Scale(112), Scale(108), Scale(28));
    move(previewTimeButton_, innerX + Scale(114), innerY + Scale(112), Scale(70), Scale(28));
    move(deleteTimeButton_, innerX + Scale(190), innerY + Scale(112), Scale(70), Scale(28));
    const int timeListY = innerY + Scale(150);
    const int timeListHeight = std::max(Scale(1), captureButtonY - Scale(8) - timeListY);
    move(timeList_, innerX, timeListY, innerWidth, timeListHeight);
    move(batchCaptureButton_, innerX, captureButtonY, innerWidth, Scale(40));

    move(statusLabel_, rightInnerX, rightInnerBottom - Scale(62),
         rightInnerWidth - Scale(88), Scale(36));
    move(progressBar_, rightInnerX, rightInnerBottom - Scale(22),
         rightInnerWidth - Scale(88), Scale(16));
    move(cancelButton_, rightInnerX + rightInnerWidth - Scale(80),
         rightInnerBottom - Scale(28), Scale(80), Scale(28));

    CreateUiFonts();
}

void App::UpdateTabVisibility() {
    InvalidateRect(tabSingleButton_, nullptr, TRUE);
    InvalidateRect(tabBatchButton_, nullptr, TRUE);
    const bool single = activeTab_ == 0;
    ShowWindow(singleCaptureButton_, single ? SW_SHOW : SW_HIDE);
    for (HWND control : {autoRadio_, countLabel_, countEdit_, customRadio_, timeEdit_,
                         addTimeButton_, addCurrentButton_, previewTimeButton_, deleteTimeButton_,
                         timeList_, batchCaptureButton_}) {
        ShowWindow(control, single ? SW_HIDE : SW_SHOW);
    }

    const bool autoMode = batchMode_ == BatchMode::Auto;
    EnableWindow(countEdit_, autoMode);
    EnableWindow(timeEdit_, !autoMode);
    EnableWindow(addTimeButton_, !autoMode);
    EnableWindow(addCurrentButton_, !autoMode);
    EnableWindow(deleteTimeButton_, !autoMode);
    InvalidateRect(autoRadio_, nullptr, TRUE);
    InvalidateRect(customRadio_, nullptr, TRUE);
    UpdateBatchPreviewList();
}

void App::PaintBackground() {
    if (!d2dFactory_ || !hwnd_) {
        HDC dc = GetDC(hwnd_);
        RECT rect{};
        GetClientRect(hwnd_, &rect);
        FillRect(dc, &rect, backgroundBrush_);
        ReleaseDC(hwnd_, dc);
        return;
    }

    RECT client{};
    GetClientRect(hwnd_, &client);
    const UINT width = static_cast<UINT>(std::max(1L, client.right - client.left));
    const UINT height = static_cast<UINT>(std::max(1L, client.bottom - client.top));
    if (!renderTarget_) {
        d2dFactory_->CreateHwndRenderTarget(
            D2D1::RenderTargetProperties(),
            D2D1::HwndRenderTargetProperties(hwnd_, D2D1::SizeU(width, height)),
            &renderTarget_);
        if (renderTarget_) {
            renderTarget_->SetDpi(static_cast<float>(CurrentDpi()), static_cast<float>(CurrentDpi()));
        }
    } else {
        const auto size = renderTarget_->GetPixelSize();
        if (size.width != width || size.height != height) {
            renderTarget_->Resize(D2D1::SizeU(width, height));
        }
    }
    if (!renderTarget_) {
        return;
    }
    const ThemeColors& colors = Colors();
    if (!backgroundGradient_) {
        const D2D1_GRADIENT_STOP stops[] = {
            {0.0f, colors.gradientStart},
            {0.55f, colors.gradientMiddle},
            {1.0f, colors.gradientEnd},
        };
        ID2D1GradientStopCollection* collection = nullptr;
        renderTarget_->CreateGradientStopCollection(stops, ARRAYSIZE(stops), &collection);
        if (collection) {
            renderTarget_->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(
                    D2D1::Point2F(0, 0), D2D1::Point2F(static_cast<float>(width), static_cast<float>(height))),
                collection, &backgroundGradient_);
            collection->Release();
        }
    }
    if (!panelBrush_) {
        renderTarget_->CreateSolidColorBrush(colors.d2dPanel, &panelBrush_);
    }
    if (!panelBorderBrush_) {
        renderTarget_->CreateSolidColorBrush(colors.d2dPanelBorder, &panelBorderBrush_);
    }
    if (!accentBrush_) {
        renderTarget_->CreateSolidColorBrush(colors.d2dAccent, &accentBrush_);
    }

    renderTarget_->BeginDraw();
    renderTarget_->Clear(D2DColor(colors.window));
    if (backgroundGradient_) {
        renderTarget_->FillRectangle(
            D2D1::RectF(0, 0, static_cast<float>(width), static_cast<float>(height)),
            backgroundGradient_);
    }
    if (panelBrush_) {
        const float dpiScale = static_cast<float>(CurrentDpi()) / 96.0f;
        const float widthDip = static_cast<float>(width) / dpiScale;
        const float heightDip = static_cast<float>(height) / dpiScale;
        const float margin = 18.0f;
        const float rightWidth = 360.0f;
        const float top = 58.0f;
        const D2D1_ROUNDED_RECT panel = D2D1::RoundedRect(
            D2D1::RectF(widthDip - margin - rightWidth, top, widthDip - margin, heightDip - margin),
            9.0f, 9.0f);
        renderTarget_->FillRoundedRectangle(panel, panelBrush_);
        if (panelBorderBrush_) {
            renderTarget_->DrawRoundedRectangle(panel, panelBorderBrush_, 1.0f);
        }
        if (accentBrush_) {
            renderTarget_->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(widthDip - margin - rightWidth, top,
                                               widthDip - margin, top + 2.0f), 1.0f, 1.0f),
                accentBrush_);
        }
    }
    if (titleFormat_ && accentBrush_) {
        const std::wstring title = L"帧取";
        renderTarget_->DrawTextW(title.c_str(), static_cast<UINT32>(title.size()), titleFormat_,
                                 D2D1::RectF(18, 8, 460, 38), accentBrush_);
    }
    const HRESULT result = renderTarget_->EndDraw();
    if (result == D2DERR_RECREATE_TARGET) {
        SafeRelease(backgroundGradient_);
        SafeRelease(panelBrush_);
        SafeRelease(panelBorderBrush_);
        SafeRelease(accentBrush_);
        SafeRelease(renderTarget_);
    }
}

void App::DrawRadioButton(const DRAWITEMSTRUCT* item) {
    if (!item) {
        return;
    }
    const ThemeColors& colors = Colors();
    HDC dc = item->hDC;
    RECT rect = item->rcItem;
    const bool disabled = (item->itemState & ODS_DISABLED) != 0 ||
                          !IsWindowEnabled(item->hwndItem);
    const bool checked = item->CtlID == ID_AUTO_RADIO ? batchMode_ == BatchMode::Auto
                                                      : batchMode_ == BatchMode::Custom;

    HBRUSH background = CreateSolidBrush(colors.panel);
    FillRect(dc, &rect, background);
    DeleteObject(background);

    const int diameter = Scale(14);
    const int left = rect.left + Scale(4);
    const int top = rect.top + (rect.bottom - rect.top - diameter) / 2;
    RECT circle{left, top, left + diameter, top + diameter};
    HBRUSH circleBrush = CreateSolidBrush(colors.panel);
    HPEN circlePen = CreatePen(PS_SOLID, 1,
                               disabled ? colors.disabledBorder : (checked ? colors.accent : colors.mutedText));
    HBRUSH oldBrush = static_cast<HBRUSH>(SelectObject(dc, circleBrush));
    HPEN oldPen = static_cast<HPEN>(SelectObject(dc, circlePen));
    Ellipse(dc, circle.left, circle.top, circle.right, circle.bottom);
    SelectObject(dc, oldBrush);
    SelectObject(dc, oldPen);
    DeleteObject(circleBrush);
    DeleteObject(circlePen);

    if (checked) {
        const int inset = Scale(4);
        HBRUSH dotBrush = CreateSolidBrush(disabled ? colors.disabledText : colors.accent);
        HPEN dotPen = CreatePen(PS_SOLID, 1, disabled ? colors.disabledText : colors.accent);
        oldBrush = static_cast<HBRUSH>(SelectObject(dc, dotBrush));
        oldPen = static_cast<HPEN>(SelectObject(dc, dotPen));
        Ellipse(dc, circle.left + inset, circle.top + inset,
                circle.right - inset, circle.bottom - inset);
        SelectObject(dc, oldBrush);
        SelectObject(dc, oldPen);
        DeleteObject(dotBrush);
        DeleteObject(dotPen);
    }

    RECT textRect = rect;
    textRect.left = circle.right + Scale(7);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, disabled ? colors.disabledText : colors.text);
    HFONT oldFont = static_cast<HFONT>(SelectObject(dc, uiFont_));
    const std::wstring label = WindowText(item->hwndItem);
    DrawTextW(dc, label.c_str(), static_cast<int>(label.size()), &textRect,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    SelectObject(dc, oldFont);
    if ((item->itemState & ODS_FOCUS) != 0) {
        RECT focus = rect;
        InflateRect(&focus, -1, -1);
        DrawFocusRect(dc, &focus);
    }
}

void App::DrawOwnerControl(const DRAWITEMSTRUCT* item) {
    if (!item) {
        return;
    }
    const ThemeColors& colors = Colors();
    if (item->CtlType == ODT_STATIC) {
        const bool onPanel = item->hwndItem == subtitleLabel_ || item->hwndItem == outputLabel_ ||
                             item->hwndItem == formatLabel_ || item->hwndItem == qualityLabel_ ||
                             item->hwndItem == countLabel_ || item->hwndItem == statusLabel_;
        HBRUSH background = CreateSolidBrush(onPanel ? colors.panel : colors.window);
        FillRect(item->hDC, &item->rcItem, background);
        DeleteObject(background);

        RECT rect = item->rcItem;
        const std::wstring label = WindowText(item->hwndItem);
        const UINT flags = DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS;
        SetBkMode(item->hDC, TRANSPARENT);
        SetTextColor(item->hDC, (item->itemState & ODS_DISABLED) != 0
                                    ? colors.disabledText : colors.text);
        HFONT oldFont = static_cast<HFONT>(SelectObject(item->hDC, uiFont_));
        DrawTextW(item->hDC, label.c_str(), static_cast<int>(label.size()), &rect, flags);
        SelectObject(item->hDC, oldFont);
        return;
    }
    if (item->CtlType == ODT_COMBOBOX || item->CtlType == ODT_LISTBOX) {
        HDC dc = item->hDC;
        RECT rect = item->rcItem;
        const bool selected = (item->itemState & ODS_SELECTED) != 0;
        const bool disabled = (item->itemState & ODS_DISABLED) != 0 ||
                              !IsWindowEnabled(item->hwndItem);
        HBRUSH background = CreateSolidBrush(selected ? colors.accent : colors.listBackground);
        FillRect(dc, &rect, background);
        DeleteObject(background);

        std::wstring label;
        if (item->CtlType == ODT_LISTBOX && item->itemID != static_cast<UINT>(-1)) {
            wchar_t buffer[1024]{};
            HWND combo = item->hwndItem;
            wchar_t className[64]{};
            if (GetClassNameW(combo, className, ARRAYSIZE(className)) == 0 ||
                _wcsicmp(className, L"ComboBox") != 0) {
                if (HWND candidate = GetDlgItem(hwnd_, static_cast<int>(item->CtlID))) {
                    combo = candidate;
                }
            }
            LRESULT length = SendMessageW(combo, CB_GETLBTEXT,
                                          static_cast<WPARAM>(item->itemID),
                                          reinterpret_cast<LPARAM>(buffer));
            if (length < 0) {
                length = SendMessageW(item->hwndItem, LB_GETTEXT,
                                      static_cast<WPARAM>(item->itemID),
                                      reinterpret_cast<LPARAM>(buffer));
            }
            if (length >= 0) {
                label.assign(buffer, static_cast<size_t>(length));
            }
        }
        rect.left += Scale(7);
        rect.right -= Scale(7);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, disabled ? colors.disabledText
                                  : (selected ? colors.accentText : colors.text));
        HFONT oldFont = static_cast<HFONT>(SelectObject(dc, uiFont_));
        DrawTextW(dc, label.c_str(), static_cast<int>(label.size()), &rect,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        SelectObject(dc, oldFont);
        return;
    }
    if (item->CtlType != ODT_BUTTON) {
        return;
    }

    const int id = static_cast<int>(item->CtlID);
    if (id == ID_AUTO_RADIO || id == ID_CUSTOM_RADIO) {
        DrawRadioButton(item);
        return;
    }
    const bool tabButton = id == ID_TAB_SINGLE || id == ID_TAB_BATCH;
    const bool tabActive = (id == ID_TAB_SINGLE && activeTab_ == 0) ||
                           (id == ID_TAB_BATCH && activeTab_ == 1);
    const bool accent = id == ID_OPEN || id == ID_CAPTURE_SINGLE || id == ID_CAPTURE_BATCH || tabActive;
    const bool danger = id == ID_CANCEL;
    const bool disabled = (item->itemState & ODS_DISABLED) != 0;
    const bool selected = (item->itemState & ODS_SELECTED) != 0;

    COLORREF background = colors.buttonBackground;
    COLORREF border = colors.buttonBorder;
    COLORREF text = colors.text;
    if (tabButton && !tabActive) {
        background = colors.tabInactiveBackground;
        border = colors.tabInactiveBorder;
    } else if (accent) {
        background = colors.accent;
        border = colors.accentBorder;
        text = colors.accentText;
    }
    if (danger) {
        background = colors.dangerBackground;
        border = colors.dangerBorder;
        text = colors.dangerText;
    }
    if (disabled) {
        background = colors.disabledBackground;
        border = colors.disabledBorder;
        text = colors.disabledText;
    } else if (selected) {
        background = accent ? colors.accentPressed
                            : (danger ? colors.dangerPressed : colors.buttonPressed);
    }

    HDC dc = item->hDC;
    RECT rect = item->rcItem;
    HBRUSH brush = CreateSolidBrush(background);
    HPEN pen = CreatePen(PS_SOLID, 1, border);
    HBRUSH oldBrush = static_cast<HBRUSH>(SelectObject(dc, brush));
    HPEN oldPen = static_cast<HPEN>(SelectObject(dc, pen));
    RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom, Scale(8), Scale(8));
    SelectObject(dc, oldBrush);
    SelectObject(dc, oldPen);
    DeleteObject(brush);
    DeleteObject(pen);

    const std::wstring label = WindowText(item->hwndItem);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, text);
    HFONT oldFont = static_cast<HFONT>(SelectObject(dc, uiFont_));
    DrawTextW(dc, label.c_str(), static_cast<int>(label.size()), &rect,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    SelectObject(dc, oldFont);
    if ((item->itemState & ODS_FOCUS) != 0) {
        RECT focus = rect;
        InflateRect(&focus, -3, -3);
        DrawFocusRect(dc, &focus);
    }
}

LRESULT CALLBACK App::EditSubclassProc(HWND hwnd, UINT message, WPARAM wParam,
                                       LPARAM lParam, UINT_PTR subclassId,
                                       DWORD_PTR refData) {
    (void)subclassId;
    App* app = reinterpret_cast<App*>(refData);
    if (!app) {
        return DefSubclassProc(hwnd, message, wParam, lParam);
    }
    switch (message) {
    case WM_NCPAINT: {
        const LRESULT result = DefSubclassProc(hwnd, message, wParam, lParam);
        app->DrawControlFrame(hwnd);
        return result;
    }
    case WM_PAINT: {
        const LRESULT result = DefSubclassProc(hwnd, message, wParam, lParam);
        app->DrawControlFrame(hwnd);
        if (hwnd == app->timeEdit_ && GetWindowTextLengthW(hwnd) == 0 &&
            GetFocus() != hwnd) {
            HDC dc = GetDC(hwnd);
            if (dc) {
                RECT rect{};
                GetClientRect(hwnd, &rect);
                rect.left += app->Scale(8);
                rect.right -= app->Scale(8);
                SetBkMode(dc, TRANSPARENT);
                SetTextColor(dc, app->Colors().mutedText);
                HFONT oldFont = static_cast<HFONT>(SelectObject(dc, app->uiFont_));
                DrawTextW(dc, L"例如 00:25:00.000", -1, &rect,
                          DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                SelectObject(dc, oldFont);
                ReleaseDC(hwnd, dc);
            }
        }
        return result;
    }
    case WM_SETFONT:
    case WM_SIZE: {
        const LRESULT result = DefSubclassProc(hwnd, message, wParam, lParam);
        app->CenterEditText(hwnd);
        return result;
    }
    case WM_CHAR:
        if (wParam == VK_RETURN && (GetWindowLongPtrW(hwnd, GWL_STYLE) & ES_MULTILINE) != 0) {
            return 0;
        }
        return DefSubclassProc(hwnd, message, wParam, lParam);
    case WM_SETFOCUS:
    case WM_KILLFOCUS: {
        const LRESULT result = DefSubclassProc(hwnd, message, wParam, lParam);
        RedrawWindow(hwnd, nullptr, nullptr, RDW_FRAME | RDW_INVALIDATE | RDW_ERASE);
        app->DrawControlFrame(hwnd);
        return result;
    }
    default:
        return DefSubclassProc(hwnd, message, wParam, lParam);
    }
}

void App::DrawControlFrame(HWND control) {
    const ThemeColors& colors = Colors();
    HDC dc = GetWindowDC(control);
    if (!dc) {
        return;
    }
    RECT window{};
    GetWindowRect(control, &window);
    RECT frame{0, 0, window.right - window.left, window.bottom - window.top};
    HBRUSH brush = CreateSolidBrush(GetFocus() == control ? colors.inputFocusBorder : colors.inputBorder);
    FrameRect(dc, &frame, brush);
    DeleteObject(brush);
    ReleaseDC(control, dc);
}

LRESULT CALLBACK App::StaticSubclassProc(HWND hwnd, UINT message, WPARAM wParam,
                                         LPARAM lParam, UINT_PTR subclassId,
                                         DWORD_PTR refData) {
    (void)subclassId;
    App* app = reinterpret_cast<App*>(refData);
    if (!app) {
        return DefSubclassProc(hwnd, message, wParam, lParam);
    }
    switch (message) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        app->PaintStatic(hwnd);
        return 0;
    default:
        return DefSubclassProc(hwnd, message, wParam, lParam);
    }
}

void App::PaintStatic(HWND control) {
    PAINTSTRUCT paint{};
    HDC dc = BeginPaint(control, &paint);
    RECT client{};
    GetClientRect(control, &client);
    const ThemeColors& colors = Colors();
    const bool onPanel = control == subtitleLabel_ || control == outputLabel_ ||
                         control == formatLabel_ || control == qualityLabel_ ||
                         control == countLabel_ || control == statusLabel_;
    HBRUSH background = CreateSolidBrush(onPanel ? colors.panel : colors.window);
    FillRect(dc, &client, background);
    DeleteObject(background);

    const std::wstring text = WindowText(control);
    const UINT flags = DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS;
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, IsWindowEnabled(control) ? colors.text : colors.disabledText);
    HFONT oldFont = static_cast<HFONT>(SelectObject(dc, uiFont_));
    DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &client, flags);
    SelectObject(dc, oldFont);
    EndPaint(control, &paint);
}

LRESULT CALLBACK App::ComboBoxSubclassProc(HWND hwnd, UINT message, WPARAM wParam,
                                           LPARAM lParam, UINT_PTR subclassId,
                                           DWORD_PTR refData) {
    (void)subclassId;
    App* app = reinterpret_cast<App*>(refData);
    if (!app) {
        return DefSubclassProc(hwnd, message, wParam, lParam);
    }
    switch (message) {
    case WM_NCPAINT: {
        const LRESULT result = DefSubclassProc(hwnd, message, wParam, lParam);
        app->DrawControlFrame(hwnd);
        return result;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        app->PaintComboBox(hwnd);
        app->DrawControlFrame(hwnd);
        return 0;
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
    case WM_ENABLE: {
        const LRESULT result = DefSubclassProc(hwnd, message, wParam, lParam);
        RedrawWindow(hwnd, nullptr, nullptr, RDW_FRAME | RDW_INVALIDATE | RDW_ERASE);
        app->DrawControlFrame(hwnd);
        return result;
    }
    default:
        return DefSubclassProc(hwnd, message, wParam, lParam);
    }
}

void App::PaintComboBox(HWND control) {
    PAINTSTRUCT paint{};
    HDC dc = BeginPaint(control, &paint);
    RECT client{};
    GetClientRect(control, &client);
    const ThemeColors& colors = Colors();
    const bool enabled = IsWindowEnabled(control);

    HBRUSH background = CreateSolidBrush(enabled ? colors.inputBackground
                                                 : colors.disabledBackground);
    FillRect(dc, &client, background);
    DeleteObject(background);

    int arrowLeft = client.right - Scale(28);
    COMBOBOXINFO info{};
    info.cbSize = sizeof(info);
    if (GetComboBoxInfo(control, &info) && info.rcButton.right > info.rcButton.left) {
        arrowLeft = std::clamp(static_cast<int>(info.rcButton.left), 0,
                               std::max(0, static_cast<int>(client.right) - Scale(1)));
    }

    const int cx = (arrowLeft + client.right) / 2;
    const int cy = (client.top + client.bottom) / 2;
    const int half = Scale(4);
    HPEN arrow = CreatePen(PS_SOLID, std::max(1, Scale(2)),
                           enabled ? colors.mutedText : colors.disabledText);
    HPEN oldPen = static_cast<HPEN>(SelectObject(dc, arrow));
    POINT points[] = {{cx - half, cy - Scale(2)}, {cx, cy + Scale(2)},
                      {cx + half, cy - Scale(2)}};
    Polyline(dc, points, ARRAYSIZE(points));
    SelectObject(dc, oldPen);
    DeleteObject(arrow);

    const LRESULT selection = SendMessageW(control, CB_GETCURSEL, 0, 0);
    std::wstring label;
    if (selection >= 0) {
        wchar_t buffer[1024]{};
        const LRESULT length = SendMessageW(control, CB_GETLBTEXT,
                                            static_cast<WPARAM>(selection),
                                            reinterpret_cast<LPARAM>(buffer));
        if (length >= 0) {
            label.assign(buffer, static_cast<size_t>(length));
        }
    }
    RECT textRect = client;
    textRect.left += Scale(8);
    textRect.right = std::max(static_cast<int>(textRect.left), arrowLeft - Scale(6));
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, enabled ? colors.text : colors.disabledText);
    HFONT oldFont = static_cast<HFONT>(SelectObject(dc, uiFont_));
    DrawTextW(dc, label.c_str(), static_cast<int>(label.size()), &textRect,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    SelectObject(dc, oldFont);
    EndPaint(control, &paint);
}

LRESULT CALLBACK App::TimelineSubclassProc(HWND hwnd, UINT message, WPARAM wParam,
                                           LPARAM lParam, UINT_PTR subclassId,
                                           DWORD_PTR refData) {
    (void)subclassId;
    App* app = reinterpret_cast<App*>(refData);
    if (!app) {
        return DefSubclassProc(hwnd, message, wParam, lParam);
    }
    switch (message) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        app->PaintTimeline(hwnd);
        return 0;
    case WM_LBUTTONDOWN:
        if (!IsWindowEnabled(hwnd)) {
            return DefSubclassProc(hwnd, message, wParam, lParam);
        }
        SetFocus(hwnd);
        SetCapture(hwnd);
        app->SeekTimelineFromX(GET_X_LPARAM(lParam), false);
        return 0;
    case WM_MOUSEMOVE:
        if (GetCapture() == hwnd && app->timelineDragging_) {
            app->SeekTimelineFromX(GET_X_LPARAM(lParam), false);
            return 0;
        }
        return DefSubclassProc(hwnd, message, wParam, lParam);
    case WM_MOUSEWHEEL: {
        if (!IsWindowEnabled(hwnd) || !app->fileLoaded_ || app->duration_ <= 0.0 ||
            app->timelineDragging_) {
            return 0;
        }
        const int steps = GET_WHEEL_DELTA_WPARAM(wParam) / WHEEL_DELTA;
        if (steps == 0) {
            return 0;
        }
        double position = app->currentTime_;
        app->GetMpvDouble("time-pos", position);
        const double target = std::clamp(position + 5.0 * steps, 0.0, app->duration_);
        app->SeekTo(target, true, false);
        SetWindowTextW(app->timeLabel_, (FormatTime(target, false) + L" / " +
                                        FormatTime(app->duration_, false)).c_str());
        RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
        return 0;
    }
    case WM_LBUTTONUP: {
        const bool wasDragging = app->timelineDragging_;
        if (wasDragging) {
            app->SeekTimelineFromX(GET_X_LPARAM(lParam), true);
        }
        if (GetCapture() == hwnd) {
            ReleaseCapture();
        }
        return 0;
    }
    case WM_CAPTURECHANGED:
        if (app->timelineDragging_) {
            app->timelineDragging_ = false;
            RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
        }
        return 0;
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
    case WM_ENABLE: {
        const LRESULT result = DefSubclassProc(hwnd, message, wParam, lParam);
        InvalidateRect(hwnd, nullptr, FALSE);
        return result;
    }
    default:
        return DefSubclassProc(hwnd, message, wParam, lParam);
    }
}

void App::PaintTimeline(HWND control) {
    PAINTSTRUCT paint{};
    HDC dc = BeginPaint(control, &paint);
    RECT client{};
    GetClientRect(control, &client);
    const ThemeColors& colors = Colors();
    HBRUSH background = CreateSolidBrush(colors.window);
    FillRect(dc, &client, background);
    DeleteObject(background);

    const int margin = Scale(9);
    const int trackHeight = Scale(5);
    const int centerY = (client.top + client.bottom) / 2;
    const int left = client.left + margin;
    const int right = client.right - margin;
    const int top = centerY - trackHeight / 2;
    const int bottom = top + trackHeight;
    const bool enabled = IsWindowEnabled(control);
    const int minimum = static_cast<int>(SendMessageW(control, TBM_GETRANGEMIN, 0, 0));
    const int maximum = static_cast<int>(SendMessageW(control, TBM_GETRANGEMAX, 0, 0));
    const int position = static_cast<int>(SendMessageW(control, TBM_GETPOS, 0, 0));
    const double ratio = maximum > minimum
        ? std::clamp(static_cast<double>(position - minimum) / (maximum - minimum), 0.0, 1.0)
        : 0.0;
    const int thumbX = left + static_cast<int>((right - left) * ratio);

    auto paintBar = [&](int barLeft, int barRight, COLORREF color) {
        if (barRight <= barLeft) return;
        HBRUSH brush = CreateSolidBrush(color);
        HPEN pen = CreatePen(PS_SOLID, 1, color);
        HBRUSH oldBrush = static_cast<HBRUSH>(SelectObject(dc, brush));
        HPEN oldPen = static_cast<HPEN>(SelectObject(dc, pen));
        RoundRect(dc, barLeft, top, barRight, bottom, trackHeight, trackHeight);
        SelectObject(dc, oldBrush);
        SelectObject(dc, oldPen);
        DeleteObject(brush);
        DeleteObject(pen);
    };
    paintBar(left, right, enabled ? colors.trackBackground : colors.trackDisabled);
    paintBar(left, thumbX, enabled ? colors.accent : colors.disabledBorder);

    const int thumbSize = Scale(16);
    const int thumbTop = centerY - thumbSize / 2;
    HBRUSH thumbBrush = CreateSolidBrush(enabled ? colors.accent : colors.disabledBorder);
    HPEN thumbPen = CreatePen(PS_SOLID, std::max(1, Scale(2)), colors.panel);
    HBRUSH oldBrush = static_cast<HBRUSH>(SelectObject(dc, thumbBrush));
    HPEN oldPen = static_cast<HPEN>(SelectObject(dc, thumbPen));
    Ellipse(dc, thumbX - thumbSize / 2, thumbTop,
            thumbX + thumbSize / 2, thumbTop + thumbSize);
    SelectObject(dc, oldBrush);
    SelectObject(dc, oldPen);
    DeleteObject(thumbBrush);
    DeleteObject(thumbPen);

    if (GetFocus() == control) {
        RECT focus = client;
        InflateRect(&focus, -1, -1);
        DrawFocusRect(dc, &focus);
    }
    EndPaint(control, &paint);
}

LRESULT CALLBACK App::ProgressSubclassProc(HWND hwnd, UINT message, WPARAM wParam,
                                           LPARAM lParam, UINT_PTR subclassId,
                                           DWORD_PTR refData) {
    (void)subclassId;
    App* app = reinterpret_cast<App*>(refData);
    if (!app) {
        return DefSubclassProc(hwnd, message, wParam, lParam);
    }
    switch (message) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        app->PaintProgressBar(hwnd);
        return 0;
    case WM_ENABLE:
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    default:
        return DefSubclassProc(hwnd, message, wParam, lParam);
    }
}

void App::PaintProgressBar(HWND control) {
    PAINTSTRUCT paint{};
    HDC dc = BeginPaint(control, &paint);
    RECT client{};
    GetClientRect(control, &client);
    const ThemeColors& colors = Colors();
    HBRUSH background = CreateSolidBrush(colors.panel);
    FillRect(dc, &client, background);
    DeleteObject(background);

    const int radius = std::max(1L, client.bottom - client.top);
    HBRUSH track = CreateSolidBrush(colors.trackBackground);
    HBRUSH oldBrush = static_cast<HBRUSH>(SelectObject(dc, track));
    HPEN oldPen = static_cast<HPEN>(SelectObject(dc, GetStockObject(NULL_PEN)));
    RoundRect(dc, client.left, client.top, client.right, client.bottom, radius, radius);
    SelectObject(dc, oldBrush);
    SelectObject(dc, oldPen);
    DeleteObject(track);

    PBRANGE range{};
    SendMessageW(control, PBM_GETRANGE, FALSE, reinterpret_cast<LPARAM>(&range));
    const int position = static_cast<int>(SendMessageW(control, PBM_GETPOS, 0, 0));
    const double ratio = range.iHigh > range.iLow
        ? std::clamp(static_cast<double>(position - range.iLow) /
                         static_cast<double>(range.iHigh - range.iLow), 0.0, 1.0)
        : 0.0;
    if (ratio > 0.0) {
        const int fillRight = client.left + std::max(1L, static_cast<long>(client.right * ratio));
        HBRUSH fill = CreateSolidBrush(colors.accent);
        HPEN fillPen = CreatePen(PS_SOLID, 1, colors.accent);
        oldBrush = static_cast<HBRUSH>(SelectObject(dc, fill));
        oldPen = static_cast<HPEN>(SelectObject(dc, fillPen));
        RoundRect(dc, client.left, client.top, fillRight, client.bottom, radius, radius);
        SelectObject(dc, oldBrush);
        SelectObject(dc, oldPen);
        DeleteObject(fill);
        DeleteObject(fillPen);
    }
    EndPaint(control, &paint);
}
bool App::EnsurePlayer() {
    if (mpv_) {
        return playerReady_;
    }
    mpv_ = mpv_create();
    if (!mpv_) {
        SetStatus(L"无法创建 libmpv 播放器", true);
        return false;
    }

    SetMpvOption("config", "no");
    SetMpvOption("terminal", "no");
    SetMpvOption("idle", "yes");
    SetMpvOption("force-window", "yes");
    SetMpvOption("keep-open", "yes");
    SetMpvOption("input-default-bindings", "no");
    SetMpvOption("input-vo-keyboard", "no");
    SetMpvOption("input-cursor", "no");
    SetMpvOption("osc", "no");
    SetMpvOption("osd-level", "0");
    SetMpvOption("osd-on-seek", "no");
    SetMpvOption("border", "no");
    SetMpvOption("cursor-autohide", "no");
    SetMpvOption("sub-auto", "no");
    SetMpvOption("audio-file-auto", "no");
    SetMpvOption("load-scripts", "no");
    SetMpvOption("ytdl", "no");
    SetMpvOption("pause", "yes");
    SetMpvOption("volume", "70");
    SetMpvOption("sid", "no");
    SetMpvOption("sub-visibility", "no");
    SetMpvOption("vo", "gpu-next");
    SetMpvOption("gpu-api", "d3d11");
    SetMpvOption("gpu-context", "d3d11");
    SetMpvOption("hwdec", "auto-safe");
    SetMpvOption("target-colorspace-hint", "auto");
    SetMpvOption("hdr-compute-peak", "auto");
    SetMpvOption("screenshot-sw", "no");
    SetMpvOption("screenshot-format", "png");
    SetMpvOption("screenshot-tag-colorspace", "no");
    SetMpvOption("screenshot-high-bit-depth", "no");
    SetMpvOption("screenshot-jpeg-quality", "92");
    SetMpvOption("screenshot-webp-quality", "90");
    SetMpvOption("screenshot-jpeg-source-chroma", "no");

    const std::string windowId = std::to_string(reinterpret_cast<uintptr_t>(preview_));
    if (!SetMpvOption("wid", windowId.c_str())) {
        SetStatus(L"无法把 libmpv 绑定到预览窗口", true);
        mpv_terminate_destroy(mpv_);
        mpv_ = nullptr;
        return false;
    }

    const int initResult = mpv_initialize(mpv_);
    if (initResult < 0) {
        SetStatus(L"libmpv 初始化失败：" + MpvErrorText(initResult), true);
        mpv_terminate_destroy(mpv_);
        mpv_ = nullptr;
        return false;
    }

    eventThreadRunning_.store(true);
    eventThread_ = std::thread(&App::MpvEventLoop, this);
    playerReady_ = true;
    SetMpvPropertyString("pause", "yes");
    return true;
}

void App::ShutdownPlayer() {
    if (!mpv_) {
        return;
    }
    eventThreadRunning_.store(false);
    mpv_wakeup(mpv_);
    if (eventThread_.joinable()) {
        eventThread_.join();
    }
    mpv_terminate_destroy(mpv_);
    mpv_ = nullptr;
    playerReady_ = false;
    fileLoaded_ = false;
}

void App::MpvEventLoop() {
    while (eventThreadRunning_.load()) {
        mpv_event* event = mpv_wait_event(mpv_, 0.20);
        if (!event) {
            continue;
        }
        if (event->event_id == MPV_EVENT_FILE_LOADED) {
            PostMessageW(hwnd_, WM_APP_FILE_LOADED, 0, 0);
        } else if (event->event_id == MPV_EVENT_END_FILE) {
            const auto* end = static_cast<mpv_event_end_file*>(event->data);
            if (end && end->reason == MPV_END_FILE_REASON_ERROR && end->error < 0) {
                const char* raw = mpv_error_string(end->error);
                {
                    std::lock_guard<std::mutex> lock(mpvErrorMutex_);
                    pendingMpvError_ = raw ? WidenUtf8(raw) : L"未知播放错误";
                }
                PostMessageW(hwnd_, WM_APP_END_FILE_ERROR, 0, 0);
            }
        } else if (event->event_id == MPV_EVENT_SHUTDOWN) {
            break;
        }
    }
}

bool App::SetMpvOption(const char* name, const char* value) {
    return mpv_ && mpv_set_option_string(mpv_, name, value) >= 0;
}

bool App::SetMpvPropertyString(const char* name, const char* value) {
    return mpv_ && mpv_set_property_string(mpv_, name, value) >= 0;
}

bool App::GetMpvDouble(const char* name, double& value) const {
    if (!mpv_) {
        return false;
    }
    double temp = 0.0;
    if (mpv_get_property(mpv_, name, MPV_FORMAT_DOUBLE, &temp) < 0) {
        return false;
    }
    value = temp;
    return true;
}

bool App::GetMpvFlag(const char* name, bool& value) const {
    if (!mpv_) {
        return false;
    }
    int temp = 0;
    if (mpv_get_property(mpv_, name, MPV_FORMAT_FLAG, &temp) < 0) {
        return false;
    }
    value = temp != 0;
    return true;
}

int App::RunMpvCommand(const char* const* args) {
    if (!mpv_) {
        return MPV_ERROR_UNINITIALIZED;
    }
    std::vector<const char*> copy;
    for (size_t i = 0; args[i] != nullptr; ++i) {
        copy.push_back(args[i]);
    }
    copy.push_back(nullptr);
    return mpv_command(mpv_, copy.data());
}

std::wstring App::MpvErrorText(int code) const {
    const char* text = mpv_error_string(code);
    return text ? WidenUtf8(text) : L"未知错误";
}

void App::ShowOpenDialog() {
    IFileOpenDialog* dialog = nullptr;
    const HRESULT created = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                             IID_PPV_ARGS(&dialog));
    if (FAILED(created) || !dialog) {
        SetStatus(L"无法打开文件选择窗口", true);
        return;
    }
    COMDLG_FILTERSPEC filters[] = {
        {L"视频文件", L"*.mp4;*.mkv;*.mov;*.m4v;*.ts;*.m2ts;*.mts;*.webm;*.avi;*.wmv;*.flv;*.mpg;*.mpeg"},
        {L"所有文件", L"*.*"},
    };
    dialog->SetFileTypes(ARRAYSIZE(filters), filters);
    DWORD options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_FILEMUSTEXIST | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    const HRESULT shown = dialog->Show(hwnd_);
    if (SUCCEEDED(shown)) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dialog->GetResult(&item)) && item) {
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
                OpenVideo(path);
                CoTaskMemFree(path);
            }
            item->Release();
        }
    }
    dialog->Release();
}

void App::ShowOutputFolderDialog() {
    if (outputMode_ == OutputMode::SourceDirectory) {
        return;
    }
    IFileOpenDialog* dialog = nullptr;
    const HRESULT created = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                             IID_PPV_ARGS(&dialog));
    if (FAILED(created) || !dialog) {
        SetStatus(L"无法打开文件夹选择窗口", true);
        return;
    }
    DWORD options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    const HRESULT shown = dialog->Show(hwnd_);
    if (SUCCEEDED(shown)) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dialog->GetResult(&item)) && item) {
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
                outputFolder_ = path;
                UpdateOutputModeUi();
                SaveSettings();
                CoTaskMemFree(path);
            }
            item->Release();
        }
    }
    dialog->Release();
}

void App::OpenVideo(const std::wstring& path) {
    if (path.empty()) {
        return;
    }
    if (!EnsurePlayer()) {
        MessageBoxW(hwnd_, L"libmpv 初始化失败，请确认 libmpv-2.dll 与程序位于同一目录。",
                    L"帧取 FrameGrab", MB_ICONERROR | MB_OK);
        return;
    }

    currentVideoPath_ = path;
    currentVideoStem_ = std::filesystem::path(path).stem().wstring();
    if (currentVideoStem_.empty()) {
        currentVideoStem_ = std::filesystem::path(path).filename().wstring();
    }
    UpdateOutputModeUi();
    fileLoaded_ = false;
    duration_ = 0.0;
    currentTime_ = 0.0;
    showSubtitles_ = false;
    subtitleTracks_.clear();
    customTimes_.clear();
    displayedBatchTimes_.clear();
    SendMessageW(timeList_, LB_RESETCONTENT, 0, 0);

    SetWindowTextW(hwnd_, (std::wstring(kWindowTitle) + L" - " +
                          std::filesystem::path(path).filename().wstring()).c_str());
    SetStatus(L"正在加载视频...");
    SetMpvPropertyString("pause", "yes");
    SetMpvPropertyString("sid", "no");
    SetMpvPropertyString("sub-visibility", "no");

    const std::string utf8Path = NarrowUtf8(path);
    const char* command[] = {"loadfile", utf8Path.c_str(), "replace", nullptr};
    const int result = RunMpvCommand(command);
    if (result < 0) {
        SetStatus(L"打开视频失败：" + MpvErrorText(result), true);
        return;
    }
    UpdatePlaybackUi();
}

void App::OnFileLoaded() {
    fileLoaded_ = true;
    if (!GetMpvDouble("duration", duration_) || duration_ < 0.0) {
        duration_ = 0.0;
    }
    GetMpvDouble("time-pos", currentTime_);
    SetMpvPropertyString("pause", "yes");
    SetMpvPropertyString("sid", "no");
    SetMpvPropertyString("sub-visibility", "no");
    subtitleRefreshAttempts_ = 0;
    RefreshSubtitleTracks();
    if (subtitleTracks_.empty()) {
        SetTimer(hwnd_, 2, 150, nullptr);
    }
    UpdatePlaybackUi();
    UpdateBatchPreviewList();
    SetCaptureBusy(false);

    std::wstring format;
    char* formatRaw = mpv_get_property_string(mpv_, "video-format");
    if (formatRaw) {
        format = WidenUtf8(formatRaw);
        mpv_free(formatRaw);
    }
    std::wstring status = L"已加载：" + currentVideoStem_;
    if (duration_ > 0.0) {
        status += L" · " + FormatDuration(duration_);
    }
    if (!format.empty()) {
        status += L" · " + format;
    }
    SetStatus(status);
}

void App::OnMpvEndFileError() {
    std::wstring error;
    {
        std::lock_guard<std::mutex> lock(mpvErrorMutex_);
        error = pendingMpvError_;
        pendingMpvError_.clear();
    }
    fileLoaded_ = false;
    UpdatePlaybackUi();
    SetStatus(L"播放或解码失败：" + (error.empty() ? L"未知错误" : error), true);
}

void App::RefreshSubtitleTracks() {
    subtitleTracks_.clear();
    SendMessageW(subtitleCombo_, CB_RESETCONTENT, 0, 0);
    const int offIndex = static_cast<int>(SendMessageW(
        subtitleCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"关闭")));
    if (offIndex >= 0) {
        SendMessageW(subtitleCombo_, CB_SETITEMDATA, offIndex, 0);
    }
    if (!mpv_) {
        SendMessageW(subtitleCombo_, CB_SETCURSEL, 0, 0);
        return;
    }

    mpv_node node{};
    if (mpv_get_property(mpv_, "track-list", MPV_FORMAT_NODE, &node) < 0) {
        SendMessageW(subtitleCombo_, CB_SETCURSEL, 0, 0);
        return;
    }
    if ((node.format == MPV_FORMAT_NODE_MAP || node.format == MPV_FORMAT_NODE_ARRAY) && node.u.list) {
        for (int i = 0; i < node.u.list->num; ++i) {
            const mpv_node& item = node.u.list->values[i];
            if (item.format != MPV_FORMAT_NODE_MAP || NodeString(item, "type") != "sub") {
                continue;
            }
            SubtitleTrack track;
            track.id = NodeInt64(item, "id", 0);
            track.language = WidenUtf8(NodeString(item, "lang"));
            track.title = WidenUtf8(NodeString(item, "title"));
            track.codec = WidenUtf8(NodeString(item, "codec"));
            track.image = NodeFlag(item, "image", false);
            subtitleTracks_.push_back(track);

            std::wostringstream label;
            label << L"#" << track.id << L"  " << track.DisplayLabel();
            const std::wstring text = label.str();
            const int index = static_cast<int>(SendMessageW(
                subtitleCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text.c_str())));
            if (index >= 0) {
                SendMessageW(subtitleCombo_, CB_SETITEMDATA, index,
                             static_cast<LPARAM>(subtitleTracks_.size()));
            }
        }
    }
    mpv_free_node_contents(&node);
    SendMessageW(subtitleCombo_, CB_SETCURSEL, 0, 0);
    showSubtitles_ = false;
    EnableWindow(subtitleCombo_, !subtitleTracks_.empty());
}

void App::ApplySubtitleSelection() {
    if (!mpv_) {
        return;
    }
    const int selection = static_cast<int>(SendMessageW(subtitleCombo_, CB_GETCURSEL, 0, 0));
    if (selection <= 0) {
        showSubtitles_ = false;
        SetMpvPropertyString("sub-visibility", "no");
        SetMpvPropertyString("sid", "no");
        return;
    }
    const LRESULT data = SendMessageW(subtitleCombo_, CB_GETITEMDATA, selection, 0);
    if (data <= 0 || static_cast<size_t>(data) > subtitleTracks_.size()) {
        return;
    }
    const SubtitleTrack& track = subtitleTracks_[static_cast<size_t>(data - 1)];
    showSubtitles_ = true;
    SetMpvPropertyString("sid", std::to_string(track.id).c_str());
    SetMpvPropertyString("sub-visibility", "yes");
    SetStatus(L"字幕预览：" + track.DisplayLabel());
}

void App::UpdatePlaybackUi() {
    if (!mpv_ || !fileLoaded_) {
        SetWindowTextW(timeLabel_, L"00:00:00 / 00:00:00");
        SendMessageW(timeline_, TBM_SETPOS, TRUE, 0);
        SetWindowTextW(playButton_, L"播放");
        EnableWindow(playButton_, FALSE);
        EnableWindow(backButton_, FALSE);
        EnableWindow(forwardButton_, FALSE);
        EnableWindow(muteButton_, FALSE);
        EnableWindow(timeline_, FALSE);
        return;
    }

    double duration = 0.0;
    double position = 0.0;
    GetMpvDouble("duration", duration);
    GetMpvDouble("time-pos", position);
    if (duration > 0.0) {
        duration_ = duration;
    }
    if (position >= 0.0) {
        currentTime_ = position;
    }
    bool paused = true;
    bool muted = false;
    GetMpvFlag("pause", paused);
    GetMpvFlag("mute", muted);
    SetWindowTextW(playButton_, paused ? L"播放" : L"暂停");
    SetWindowTextW(muteButton_, muted ? L"取消静音" : L"静音");

    const std::wstring label = FormatTime(currentTime_, false) + L" / " + FormatTime(duration_, false);
    SetWindowTextW(timeLabel_, label.c_str());
    if (!timelineDragging_) {
        const int max = 10000;
        SendMessageW(timeline_, TBM_SETRANGE, TRUE, MAKELPARAM(0, max));
        const int pos = duration_ > 0.0
            ? static_cast<int>(std::clamp(currentTime_ / duration_, 0.0, 1.0) * max)
            : 0;
        SendMessageW(timeline_, TBM_SETPOS, TRUE, pos);
    }

    const BOOL enabled = fileLoaded_ && !captureRunning_.load();
    EnableWindow(playButton_, enabled);
    EnableWindow(backButton_, enabled);
    EnableWindow(forwardButton_, enabled);
    EnableWindow(muteButton_, enabled);
    EnableWindow(timeline_, enabled);
    EnableWindow(subtitleCombo_, enabled && !subtitleTracks_.empty());
}

void App::SeekTo(double seconds, bool exact, bool pauseAfterSeek) {
    if (!mpv_ || !fileLoaded_) {
        return;
    }
    const double target = std::clamp(seconds, 0.0, duration_ > 0.0 ? duration_ : seconds);
    if (pauseAfterSeek) {
        SetMpvPropertyString("pause", "yes");
    }
    std::ostringstream value;
    value << std::fixed << std::setprecision(3) << target;
    const std::string timeText = value.str();
    const char* command[] = {"seek", timeText.c_str(), exact ? "absolute+exact" : "absolute", nullptr};
    const int result = RunMpvCommand(command);
    if (result < 0) {
        SetStatus(L"跳转失败：" + MpvErrorText(result), true);
        return;
    }
    currentTime_ = target;
    if (!timelineDragging_) {
        const int pos = duration_ > 0.0
            ? static_cast<int>(std::clamp(target / duration_, 0.0, 1.0) * 10000)
            : 0;
        SendMessageW(timeline_, TBM_SETPOS, TRUE, pos);
    }
}

void App::TogglePlayPause() {
    if (!mpv_ || !fileLoaded_) {
        return;
    }
    bool paused = true;
    GetMpvFlag("pause", paused);
    SetMpvPropertyString("pause", paused ? "no" : "yes");
    UpdatePlaybackUi();
}

void App::Nudge(double deltaSeconds) {
    if (!fileLoaded_) {
        return;
    }
    double position = 0.0;
    if (!GetMpvDouble("time-pos", position)) {
        position = currentTime_;
    }
    SeekTo(position + deltaSeconds, true, false);
}

void App::ToggleMute() {
    if (!mpv_) {
        return;
    }
    bool muted = false;
    GetMpvFlag("mute", muted);
    SetMpvPropertyString("mute", muted ? "no" : "yes");
    UpdatePlaybackUi();
}

void App::OnCommand(int id, int notificationCode, HWND control) {
    (void)control;
    switch (id) {
    case ID_OPEN:
        if (notificationCode == BN_CLICKED) {
            ShowOpenDialog();
        }
        break;
    case ID_PLAY:
        if (notificationCode == BN_CLICKED) {
            TogglePlayPause();
        }
        break;
    case ID_BACK:
        if (notificationCode == BN_CLICKED) {
            Nudge(-5.0);
        }
        break;
    case ID_FORWARD:
        if (notificationCode == BN_CLICKED) {
            Nudge(5.0);
        }
        break;
    case ID_MUTE:
        if (notificationCode == BN_CLICKED) {
            ToggleMute();
        }
        break;
    case ID_THEME:
        if (notificationCode == CBN_SELCHANGE || notificationCode == CBN_SELENDOK) {
            const int selection = static_cast<int>(SendMessageW(themeCombo_, CB_GETCURSEL, 0, 0));
            themeMode_ = selection == 1 ? ThemeMode::Dark
                       : selection == 2 ? ThemeMode::Light : ThemeMode::System;
            ApplyVisualTheme();
            SaveSettings();
        }
        break;
    case ID_SUBTITLE:
        if (notificationCode == CBN_SELCHANGE || notificationCode == CBN_SELENDOK) {
            ApplySubtitleSelection();
        }
        break;
    case ID_OUTPUT_MODE:
        if (notificationCode == CBN_SELCHANGE || notificationCode == CBN_SELENDOK) {
            const int selection = static_cast<int>(SendMessageW(outputModeCombo_, CB_GETCURSEL, 0, 0));
            outputMode_ = selection == 1 ? OutputMode::SourceDirectory
                                         : OutputMode::CustomDirectory;
            UpdateOutputModeUi();
            SaveSettings();
        }
        break;
    case ID_BROWSE:
        if (notificationCode == BN_CLICKED) {
            ShowOutputFolderDialog();
        }
        break;
    case ID_TAB_SINGLE:
        if (notificationCode == BN_CLICKED) {
            activeTab_ = 0;
            UpdateTabVisibility();
            LayoutControls();
        }
        break;
    case ID_TAB_BATCH:
        if (notificationCode == BN_CLICKED) {
            activeTab_ = 1;
            UpdateTabVisibility();
            LayoutControls();
        }
        break;
    case ID_FORMAT:
        if (notificationCode == CBN_SELCHANGE || notificationCode == CBN_SELENDOK) {
            const int selection = static_cast<int>(SendMessageW(formatCombo_, CB_GETCURSEL, 0, 0));
            imageFormat_ = selection == 1 ? ImageFormat::Jpeg
                         : selection == 2 ? ImageFormat::Webp : ImageFormat::Png;
            if (imageFormat_ == ImageFormat::Webp && quality_ > 100) {
                quality_ = 90;
            }
            SaveSettings();
        }
        break;
    case ID_QUALITY:
        if (notificationCode == EN_KILLFOCUS || notificationCode == EN_CHANGE) {
            BOOL translated = FALSE;
            const UINT value = GetDlgItemInt(hwnd_, ID_QUALITY, &translated, FALSE);
            if (translated) {
                quality_ = std::clamp(static_cast<int>(value), 1, 100);
                if (notificationCode == EN_KILLFOCUS) {
                    SetWindowTextW(qualityEdit_, std::to_wstring(quality_).c_str());
                    SaveSettings();
                }
            }
        }
        break;
    case ID_AUTO_RADIO:
        if (notificationCode == BN_CLICKED) {
            batchMode_ = BatchMode::Auto;
            InvalidateRect(autoRadio_, nullptr, TRUE);
            InvalidateRect(customRadio_, nullptr, TRUE);
            UpdateTabVisibility();
            SaveSettings();
        }
        break;
    case ID_CUSTOM_RADIO:
        if (notificationCode == BN_CLICKED) {
            batchMode_ = BatchMode::Custom;
            InvalidateRect(autoRadio_, nullptr, TRUE);
            InvalidateRect(customRadio_, nullptr, TRUE);
            UpdateTabVisibility();
            SaveSettings();
        }
        break;
    case ID_COUNT:
        if (notificationCode == EN_CHANGE) {
            BOOL translated = FALSE;
            const UINT value = GetDlgItemInt(hwnd_, ID_COUNT, &translated, FALSE);
            if (translated && value > 0) {
                autoCount_ = std::clamp(static_cast<int>(value), 1, 999);
                UpdateBatchPreviewList();
            }
        } else if (notificationCode == EN_KILLFOCUS) {
            SetWindowTextW(countEdit_, std::to_wstring(autoCount_).c_str());
            SaveSettings();
        }
        break;
    case ID_ADD_TIME:
        if (notificationCode == BN_CLICKED) {
            AddCustomTimeFromEditor();
        }
        break;
    case ID_ADD_CURRENT:
        if (notificationCode == BN_CLICKED) {
            AddCurrentTimeMarker();
        }
        break;
    case ID_PREVIEW_TIME:
        if (notificationCode == BN_CLICKED) {
            PreviewSelectedTime();
        }
        break;
    case ID_DELETE_TIME:
        if (notificationCode == BN_CLICKED) {
            DeleteSelectedTime();
        }
        break;
    case ID_TIME_LIST:
        if (notificationCode == LBN_SELCHANGE || notificationCode == LBN_DBLCLK) {
            PreviewSelectedTime();
        }
        break;
    case ID_CAPTURE_SINGLE:
        if (notificationCode == BN_CLICKED) {
            StartSingleCapture();
        }
        break;
    case ID_CAPTURE_BATCH:
        if (notificationCode == BN_CLICKED) {
            StartBatchCapture();
        }
        break;
    case ID_CANCEL:
        if (notificationCode == BN_CLICKED && captureRunning_.load()) {
            captureCancelRequested_.store(true);
            SetStatus(L"正在取消截图任务...");
        }
        break;
    default:
        break;
    }
}

void App::OnNotify(const NMHDR* header) {
    if (!header) {
        return;
    }

}

void App::SeekTimelineFromX(int x, bool exact) {
    if (!timeline_ || !fileLoaded_ || duration_ <= 0.0) {
        return;
    }

    RECT client{};
    GetClientRect(timeline_, &client);
    const int left = client.left + Scale(9);
    const int right = client.right - Scale(9);
    if (right <= left) {
        return;
    }

    const int clampedX = std::clamp(x, left, right);
    const double ratio = static_cast<double>(clampedX - left) / static_cast<double>(right - left);
    const int value = static_cast<int>(std::lround(ratio * 10000.0));
    const double target = std::clamp(duration_ * static_cast<double>(value) / 10000.0,
                                     0.0, duration_);

    SendMessageW(timeline_, TBM_SETPOS, TRUE, value);
    timelineDragging_ = !exact;
    SetWindowTextW(timeLabel_, (FormatTime(target, false) + L" / " +
                                FormatTime(duration_, false)).c_str());
    SeekTo(target, exact, false);
    RedrawWindow(timeline_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
}

void App::OnTimelineScroll(int code) {
    if (!fileLoaded_ || duration_ <= 0.0) {
        return;
    }
    const int value = static_cast<int>(SendMessageW(timeline_, TBM_GETPOS, 0, 0));
    const double target = duration_ * static_cast<double>(value) / 10000.0;
    timelineDragging_ = code != TB_ENDTRACK;
    SeekTo(target, code == TB_ENDTRACK, false);
}

void App::OnDropFiles(HDROP drop) {
    if (!drop) {
        return;
    }
    const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
    if (count > 0) {
        const UINT length = DragQueryFileW(drop, 0, nullptr, 0);
        std::wstring path(static_cast<size_t>(length + 1), L'\0');
        if (length > 0 && DragQueryFileW(drop, 0, path.data(), length + 1) == length) {
            path.resize(length);
            OpenVideo(path);
        }
    }
    DragFinish(drop);
}

void App::SetStatus(const std::wstring& text, bool error) {
    if (statusLabel_) {
        SetWindowTextW(statusLabel_, ((error ? L"错误：" : L"") + text).c_str());
        InvalidateRect(statusLabel_, nullptr, TRUE);
    }
}

std::wstring App::SettingsPath() const {
    return JoinPath(JoinPath(GetLocalAppDataDir(), L"FrameGrab"), L"settings.ini");
}

void App::LoadSettings() {
    const std::wstring path = SettingsPath();
    outputFolder_ = GetDefaultOutputDir();
    imageFormat_ = ImageFormat::Png;
    themeMode_ = ThemeMode::System;
    outputMode_ = OutputMode::CustomDirectory;
    quality_ = 92;
    autoCount_ = 3;
    batchMode_ = BatchMode::Auto;

    std::ifstream input(std::filesystem::path(path), std::ios::binary);
    std::string line;
    while (std::getline(input, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        const size_t separator = line.find('=');
        if (separator == std::string::npos) {
            continue;
        }
        const std::string key = line.substr(0, separator);
        const std::string value = line.substr(separator + 1);
        if (key == "outputFolder") {
            const std::wstring decoded = WidenUtf8(value);
            if (!decoded.empty()) {
                outputFolder_ = decoded;
            }
        } else if (key == "format") {
            imageFormat_ = FormatFromDisplayName(WidenUtf8(value));
        } else if (key == "quality") {
            try { quality_ = std::stoi(value); } catch (...) {}
        } else if (key == "autoCount") {
            try { autoCount_ = std::stoi(value); } catch (...) {}
        } else if (key == "batchMode") {
            batchMode_ = value == "1" ? BatchMode::Custom : BatchMode::Auto;
        } else if (key == "theme") {
            themeMode_ = ThemeModeFromSettingValue(value);
        } else if (key == "outputMode") {
            outputMode_ = OutputModeFromSettingValue(value);
        }
    }
    quality_ = std::clamp(quality_, 1, 100);
    autoCount_ = std::clamp(autoCount_, 1, 999);

    if (outputModeCombo_) {
        SendMessageW(outputModeCombo_, CB_SETCURSEL,
                     outputMode_ == OutputMode::SourceDirectory ? 1 : 0, 0);
    }
    if (formatCombo_) {
        SendMessageW(formatCombo_, CB_SETCURSEL,
                     imageFormat_ == ImageFormat::Jpeg ? 1 : imageFormat_ == ImageFormat::Webp ? 2 : 0, 0);
    }
    if (qualityEdit_) SetWindowTextW(qualityEdit_, std::to_wstring(quality_).c_str());
    if (countEdit_) SetWindowTextW(countEdit_, std::to_wstring(autoCount_).c_str());
    UpdateOutputModeUi();
    UpdateThemeCombo();
}

void App::SaveSettings() {
    const std::wstring path = SettingsPath();
    EnsureDirectory(std::filesystem::path(path).parent_path().wstring());
    UpdateOutputModeUi();

    std::ostringstream output;
    output << "outputFolder=" << NarrowUtf8(outputFolder_) << "\n";
    output << "format=" << NarrowUtf8(DisplayNameForFormat(imageFormat_)) << "\n";
    output << "quality=" << quality_ << "\n";
    output << "autoCount=" << autoCount_ << "\n";
    output << "batchMode=" << (batchMode_ == BatchMode::Custom ? 1 : 0) << "\n";
    output << "theme=" << ThemeModeSettingValue(themeMode_) << "\n";
    output << "outputMode=" << OutputModeSettingValue(outputMode_) << "\n";

    const std::wstring tempPath = path + L".tmp";
    {
        std::ofstream file(std::filesystem::path(tempPath), std::ios::binary | std::ios::trunc);
        const std::string contents = output.str();
        file.write(contents.data(), static_cast<std::streamsize>(contents.size()));
        if (!file) {
            return;
        }
    }
    MoveFileExW(tempPath.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
}
int App::CurrentAutoCount() const {
    BOOL translated = FALSE;
    const UINT value = GetDlgItemInt(hwnd_, ID_COUNT, &translated, FALSE);
    if (translated && value > 0) {
        return std::clamp(static_cast<int>(value), 1, 999);
    }
    return std::clamp(autoCount_, 1, 999);
}

int App::CurrentQuality() const {
    BOOL translated = FALSE;
    const UINT value = GetDlgItemInt(hwnd_, ID_QUALITY, &translated, FALSE);
    if (translated) {
        return std::clamp(static_cast<int>(value), 1, 100);
    }
    return std::clamp(quality_, 1, 100);
}

ImageFormat App::CurrentImageFormat() const {
    const int selection = static_cast<int>(SendMessageW(
        const_cast<App*>(this)->formatCombo_, CB_GETCURSEL, 0, 0));
    if (selection == 1) {
        return ImageFormat::Jpeg;
    }
    if (selection == 2) {
        return ImageFormat::Webp;
    }
    return ImageFormat::Png;
}

std::wstring App::CurrentOutputFolder() const {
    if (outputMode_ == OutputMode::SourceDirectory) {
        return ContainingDirectory(currentVideoPath_);
    }
    return outputFolder_;
}

void App::UpdateOutputModeUi() {
    if (!outputEdit_) {
        return;
    }
    const bool source = outputMode_ == OutputMode::SourceDirectory;
    std::wstring display = CurrentOutputFolder();
    if (source && display.empty()) {
        display = L"选择视频后使用源视频目录";
    }
    SetWindowTextW(outputEdit_, display.c_str());
    EnableWindow(browseButton_, !captureRunning_.load() && !source);
    InvalidateRect(outputEdit_, nullptr, TRUE);
}

std::vector<double> App::CurrentBatchTimes() const {
    if (batchMode_ == BatchMode::Auto) {
        return CalculateAutoTimes(duration_, CurrentAutoCount());
    }
    std::vector<double> result = customTimes_;
    std::sort(result.begin(), result.end());
    result.erase(std::unique(result.begin(), result.end(), [](double a, double b) {
        return std::fabs(a - b) < 0.001;
    }), result.end());
    return result;
}

void App::UpdateBatchPreviewList() {
    if (!timeList_) {
        return;
    }
    displayedBatchTimes_ = CurrentBatchTimes();
    SendMessageW(timeList_, LB_RESETCONTENT, 0, 0);
    for (size_t i = 0; i < displayedBatchTimes_.size(); ++i) {
        std::wostringstream line;
        line << std::setfill(L'0') << std::setw(2) << (i + 1) << L"   "
             << FormatTime(displayedBatchTimes_[i], true);
        const std::wstring text = line.str();
        SendMessageW(timeList_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text.c_str()));
    }
}

void App::AddCustomTimeFromEditor() {
    if (!fileLoaded_ || duration_ <= 0.0) {
        SetStatus(L"请先加载视频", true);
        return;
    }
    const std::wstring text = WindowText(timeEdit_);
    const auto parsed = ParseTime(text);
    if (!parsed) {
        SetStatus(L"时间格式无效，请输入 HH:MM:SS.mmm、MM:SS 或秒数", true);
        return;
    }
    if (*parsed > duration_ + 0.0005) {
        SetStatus(L"时间点超过视频时长", true);
        return;
    }
    if (std::any_of(customTimes_.begin(), customTimes_.end(), [&](double value) {
            return std::fabs(value - *parsed) < 0.001;
        })) {
        SetStatus(L"该时间点已存在", true);
        return;
    }
    customTimes_.push_back(*parsed);
    std::sort(customTimes_.begin(), customTimes_.end());
    SetWindowTextW(timeEdit_, L"");
    UpdateBatchPreviewList();
    SetStatus(L"已添加时间点：" + FormatTime(*parsed, true));
}

void App::AddCurrentTimeMarker() {
    if (!fileLoaded_) {
        SetStatus(L"请先加载视频", true);
        return;
    }
    double position = currentTime_;
    GetMpvDouble("time-pos", position);
    if (std::any_of(customTimes_.begin(), customTimes_.end(), [&](double value) {
            return std::fabs(value - position) < 0.001;
        })) {
        SetStatus(L"当前位置已经添加", true);
        return;
    }
    customTimes_.push_back(std::max(0.0, position));
    std::sort(customTimes_.begin(), customTimes_.end());
    UpdateBatchPreviewList();
    SetStatus(L"已添加当前位置：" + FormatTime(position, true));
}

void App::PreviewSelectedTime() {
    if (!fileLoaded_ || displayedBatchTimes_.empty()) {
        return;
    }
    const int index = static_cast<int>(SendMessageW(timeList_, LB_GETCURSEL, 0, 0));
    if (index < 0 || static_cast<size_t>(index) >= displayedBatchTimes_.size()) {
        SetStatus(L"请选择要预览的时间点");
        return;
    }
    const double target = displayedBatchTimes_[static_cast<size_t>(index)];
    SeekTo(target, true, true);
    SetStatus(L"预览：" + FormatTime(target, true));
}

void App::DeleteSelectedTime() {
    if (batchMode_ != BatchMode::Custom) {
        return;
    }
    const int index = static_cast<int>(SendMessageW(timeList_, LB_GETCURSEL, 0, 0));
    if (index < 0 || static_cast<size_t>(index) >= customTimes_.size()) {
        return;
    }
    customTimes_.erase(customTimes_.begin() + index);
    UpdateBatchPreviewList();
    SetStatus(L"已删除时间点");
}

void App::StartSingleCapture() {
    if (!fileLoaded_) {
        SetStatus(L"请先加载视频", true);
        return;
    }
    double position = currentTime_;
    GetMpvDouble("time-pos", position);
    StartCapture({position}, L"single", 0);
}

void App::StartBatchCapture() {
    if (!fileLoaded_) {
        SetStatus(L"请先加载视频", true);
        return;
    }
    auto times = CurrentBatchTimes();
    if (times.empty()) {
        SetStatus(batchMode_ == BatchMode::Auto
                      ? L"请输入有效的截图数量"
                      : L"请至少添加一个自定义时间点", true);
        return;
    }
    std::sort(times.begin(), times.end());
    const size_t before = times.size();
    times.erase(std::unique(times.begin(), times.end(), [](double a, double b) {
        return std::fabs(a - b) < 0.001;
    }), times.end());
    if (times.size() != before) {
        SetStatus(L"已合并同一帧上的重复时间点");
    }
    StartCapture(std::move(times), batchMode_ == BatchMode::Auto ? L"auto" : L"custom",
                 batchMode_ == BatchMode::Auto ? CurrentAutoCount() : 0);
}

void App::StartCapture(std::vector<double> times, const std::wstring& mode, int autoCount) {
    if (captureRunning_.load()) {
        return;
    }
    if (times.empty()) {
        SetStatus(L"没有可截取的时间点", true);
        return;
    }
    const std::wstring targetFolder = CurrentOutputFolder();
    if (targetFolder.empty()) {
        SetStatus(outputMode_ == OutputMode::SourceDirectory
                      ? L"无法确定源视频所在目录，请重新打开视频"
                      : L"请选择输出文件夹", true);
        return;
    }
    if (!EnsureDirectory(targetFolder)) {
        SetStatus(L"无法创建输出文件夹：" + targetFolder, true);
        if (outputMode_ == OutputMode::CustomDirectory) {
            ShowOutputFolderDialog();
        }
        return;
    }

    captureOutputFolder_ = targetFolder;
    captureVideoStem_ = currentVideoStem_;
    captureImageFormat_ = CurrentImageFormat();
    captureQuality_ = CurrentQuality();
    captureShowSubtitles_ = false;
    captureSubtitleId_ = 0;
    const int selection = static_cast<int>(SendMessageW(subtitleCombo_, CB_GETCURSEL, 0, 0));
    if (selection > 0) {
        const LRESULT data = SendMessageW(subtitleCombo_, CB_GETITEMDATA, selection, 0);
        if (data > 0 && static_cast<size_t>(data) <= subtitleTracks_.size()) {
            captureShowSubtitles_ = true;
            captureSubtitleId_ = subtitleTracks_[static_cast<size_t>(data - 1)].id;
        }
    }

    captureMode_ = mode;
    captureAutoCount_ = autoCount;
    captureCancelRequested_.store(false);
    captureSucceeded_ = false;
    captureError_.clear();
    lastCaptureCompleted_ = 0;
    lastCaptureTotal_ = static_cast<int>(times.size());
    SendMessageW(progressBar_, PBM_SETRANGE32, 0, std::max(1, lastCaptureTotal_));
    SendMessageW(progressBar_, PBM_SETPOS, 0, 0);
    SetCaptureBusy(true);
    SetStatus(L"准备截图：共 " + std::to_wstring(lastCaptureTotal_) + L" 张");
    if (captureThread_.joinable()) {
        captureThread_.join();
    }
    captureRunning_.store(true);
    captureThread_ = std::thread(&App::CaptureWorker, this, std::move(times), mode, autoCount);
}

void App::CaptureWorker(std::vector<double> times, std::wstring mode, int autoCount) {
    (void)autoCount;
    bool success = true;
    std::wstring error;

    bool originalMuted = false;
    GetMpvFlag("mute", originalMuted);
    SetMpvPropertyString("mute", "yes");
    SetMpvPropertyString("pause", "yes");

    for (size_t i = 0; i < times.size(); ++i) {
        if (captureCancelRequested_.load()) {
            success = false;
            error = L"任务已取消";
            break;
        }
        const double seconds = times[i];
        if (!CaptureOne(seconds, mode, static_cast<int>(i + 1), error)) {
            success = false;
            break;
        }
        lastCaptureCompleted_ = static_cast<int>(i + 1);
        PostMessageW(hwnd_, WM_APP_CAPTURE_PROGRESS, static_cast<WPARAM>(i + 1),
                     static_cast<LPARAM>(std::llround(seconds * 1000.0)));
    }

    SetMpvPropertyString("mute", originalMuted ? "yes" : "no");
    SetMpvPropertyString("pause", "yes");
    captureError_ = error;
    captureSucceeded_ = success;
    PostMessageW(hwnd_, WM_APP_CAPTURE_DONE, success ? 1 : 0, 0);
}

bool App::CaptureOne(double seconds, const std::wstring& mode, int index, std::wstring& error) {
    if (!WaitForSeek(seconds, error)) {
        return false;
    }
    if (captureCancelRequested_.load()) {
        error = L"任务已取消";
        return false;
    }

    if (captureShowSubtitles_ && captureSubtitleId_ > 0) {
        SetMpvPropertyString("sid", std::to_string(captureSubtitleId_).c_str());
        SetMpvPropertyString("sub-visibility", "yes");
    } else {
        SetMpvPropertyString("sid", "no");
        SetMpvPropertyString("sub-visibility", "no");
    }

    const std::wstring extension = ExtensionForFormat(captureImageFormat_);
    SetMpvPropertyString("screenshot-format", NarrowUtf8(extension).c_str());
    SetMpvPropertyString("screenshot-jpeg-quality", std::to_string(captureQuality_).c_str());
    SetMpvPropertyString("screenshot-webp-quality", std::to_string(captureQuality_).c_str());

    const std::wstring path = MakeCapturePath(
        captureOutputFolder_, captureVideoStem_, mode, index, seconds, captureImageFormat_);
    const std::string utf8Path = NarrowUtf8(path);
    const char* command[] = {
        "screenshot-to-file",
        utf8Path.c_str(),
        captureShowSubtitles_ ? "subtitles" : "video",
        nullptr,
    };
    const int result = RunMpvCommand(command);
    if (result < 0) {
        error = L"截图命令失败：" + MpvErrorText(result);
        return false;
    }
    std::error_code fsError;
    if (!std::filesystem::exists(std::filesystem::path(path), fsError) || fsError) {
        error = L"截图文件未生成：" + path;
        return false;
    }
    return true;
}

bool App::WaitForSeek(double targetSeconds, std::wstring& error) {
    if (!mpv_) {
        error = L"播放器尚未初始化";
        return false;
    }

    std::string previousFrameInfo;
    if (char* raw = mpv_get_property_string(mpv_, "video-frame-info")) {
        previousFrameInfo = raw;
        mpv_free(raw);
    }

    std::ostringstream value;
    value << std::fixed << std::setprecision(3) << targetSeconds;
    const std::string timeText = value.str();
    const char* command[] = {"seek", timeText.c_str(), "absolute+exact", nullptr};
    const int result = RunMpvCommand(command);
    if (result < 0) {
        error = L"跳转失败：" + MpvErrorText(result);
        return false;
    }

    const auto seekStarted = std::chrono::steady_clock::now();
    const auto deadline = seekStarted + std::chrono::seconds(30);
    while (std::chrono::steady_clock::now() < deadline) {
        if (captureCancelRequested_.load()) {
            error = L"任务已取消";
            return false;
        }
        bool seeking = true;
        GetMpvFlag("seeking", seeking);
        double position = -1.0;
        GetMpvDouble("time-pos", position);

        std::string currentFrameInfo;
        if (char* raw = mpv_get_property_string(mpv_, "video-frame-info")) {
            currentFrameInfo = raw;
            mpv_free(raw);
        }
        const bool frameChanged = !currentFrameInfo.empty() && currentFrameInfo != previousFrameInfo;
        const bool frameSettled = std::chrono::steady_clock::now() - seekStarted > std::chrono::milliseconds(1200);
        if (!seeking && position >= 0.0 && std::fabs(position - targetSeconds) <= 0.25 &&
            (frameChanged || frameSettled)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(180));
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
    }
    error = L"等待目标帧超时：" + FormatTime(targetSeconds, true);
    return false;
}

void App::OnCaptureProgress(int completed, int total, double seconds) {
    lastCaptureCompleted_ = completed;
    lastCaptureTotal_ = total;
    SendMessageW(progressBar_, PBM_SETRANGE32, 0, std::max(1, total));
    SendMessageW(progressBar_, PBM_SETPOS, completed, 0);
    std::wostringstream status;
    status << L"正在截图 " << completed << L"/" << total << L" · " << FormatTime(seconds, true);
    SetStatus(status.str());
}

void App::OnCaptureDone(int success) {
    FinishCaptureThread();
    SetCaptureBusy(false);
    if (success) {
        SendMessageW(progressBar_, PBM_SETPOS, lastCaptureTotal_, 0);
        SetStatus(L"截图完成：已保存 " + std::to_wstring(lastCaptureCompleted_) + L" 张");
    } else {
        SetStatus(captureError_.empty() ? L"截图任务失败" : captureError_, true);
    }
}

void App::FinishCaptureThread() {
    captureRunning_.store(false);
    if (captureThread_.joinable()) {
        captureThread_.join();
    }
}

void App::SetCaptureBusy(bool busy) {
    const bool running = busy;
    EnableWindow(openButton_, !running);
    EnableWindow(playButton_, !running && fileLoaded_);
    EnableWindow(backButton_, !running && fileLoaded_);
    EnableWindow(forwardButton_, !running && fileLoaded_);
    EnableWindow(muteButton_, !running && fileLoaded_);
    EnableWindow(timeline_, !running && fileLoaded_);
    EnableWindow(subtitleCombo_, !running && fileLoaded_ && !subtitleTracks_.empty());
    EnableWindow(outputModeCombo_, !running);
    EnableWindow(browseButton_, !running && outputMode_ == OutputMode::CustomDirectory);
    EnableWindow(formatCombo_, !running);
    EnableWindow(qualityEdit_, !running);
    EnableWindow(tabSingleButton_, !running);
    EnableWindow(tabBatchButton_, !running);
    EnableWindow(singleCaptureButton_, !running && fileLoaded_);
    EnableWindow(autoRadio_, !running);
    EnableWindow(customRadio_, !running);
    EnableWindow(timeList_, !running);
    EnableWindow(batchCaptureButton_, !running && fileLoaded_);
    EnableWindow(cancelButton_, running);
    const bool custom = batchMode_ == BatchMode::Custom;
    EnableWindow(countEdit_, !running && !custom);
    EnableWindow(timeEdit_, !running && custom);
    EnableWindow(addTimeButton_, !running && custom);
    EnableWindow(addCurrentButton_, !running && custom);
    EnableWindow(previewTimeButton_, !running);
    EnableWindow(deleteTimeButton_, !running && custom);
    if (!running) {
        UpdatePlaybackUi();
    }
}
