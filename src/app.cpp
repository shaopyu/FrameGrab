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

namespace {
constexpr wchar_t kWindowClass[] = L"VideoAutoScreenshot.MainWindow";
constexpr wchar_t kWindowTitle[] = L"视频自动截图";
constexpr wchar_t kPreviewClass[] = L"VideoAutoScreenshot.Preview";
constexpr COLORREF kBackgroundColor = RGB(15, 18, 25);
constexpr COLORREF kTextColor = RGB(228, 233, 244);
constexpr COLORREF kMutedTextColor = RGB(146, 156, 176);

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

D2D1_COLOR_F Color(float r, float g, float b, float a = 1.0f) {
    return D2D1::ColorF(r, g, b, a);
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
    SafeRelease(accentBrush_);
    SafeRelease(renderTarget_);
    SafeRelease(titleFormat_);
    SafeRelease(subtitleFormat_);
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
    backgroundBrush_ = CreateSolidBrush(kBackgroundColor);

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

    BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd_, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    DwmSetWindowAttribute(hwnd_, DWMWA_USE_IMMERSIVE_DARK_MODE_BEFORE_20H1, &dark, sizeof(dark));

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
        InvalidateRect(hwnd_, nullptr, TRUE);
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

    case WM_CTLCOLORSTATIC: {
        HDC dc = reinterpret_cast<HDC>(wParam);
        SetTextColor(dc, kTextColor);
        SetBkMode(dc, TRANSPARENT);
        return reinterpret_cast<LRESULT>(backgroundBrush_);
    }

    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX: {
        HDC dc = reinterpret_cast<HDC>(wParam);
        SetTextColor(dc, kTextColor);
        SetBkColor(dc, RGB(30, 35, 46));
        return reinterpret_cast<LRESULT>(backgroundBrush_);
    }

    case WM_CTLCOLORBTN: {
        HDC dc = reinterpret_cast<HDC>(wParam);
        SetTextColor(dc, kTextColor);
        SetBkColor(dc, kBackgroundColor);
        return reinterpret_cast<LRESULT>(backgroundBrush_);
    }

    case WM_DRAWITEM:
        DrawOwnerButton(reinterpret_cast<DRAWITEMSTRUCT*>(lParam));
        return TRUE;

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
            ApplyTheme(control);
        }
        return control;
    };

    preview_ = create(kPreviewClass, L"", WS_CLIPSIBLINGS, WS_EX_CLIENTEDGE, 0);
    openButton_ = create(L"BUTTON", L"打开视频", BS_OWNERDRAW, 0, ID_OPEN);
    playButton_ = create(L"BUTTON", L"播放", BS_OWNERDRAW, 0, ID_PLAY);
    backButton_ = create(L"BUTTON", L"-5 秒", BS_OWNERDRAW, 0, ID_BACK);
    forwardButton_ = create(L"BUTTON", L"+5 秒", BS_OWNERDRAW, 0, ID_FORWARD);
    muteButton_ = create(L"BUTTON", L"静音", BS_OWNERDRAW, 0, ID_MUTE);

    timeLabel_ = create(L"STATIC", L"00:00:00 / 00:00:00", SS_LEFT | SS_CENTERIMAGE, 0, 0);
    timeline_ = create(TRACKBAR_CLASSW, L"", TBS_NOTICKS | TBS_HORZ, 0, ID_TIMELINE);

    subtitleLabel_ = create(L"STATIC", L"内嵌字幕", SS_LEFT, 0, ID_SUBTITLE_LABEL);
    subtitleCombo_ = create(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 0, ID_SUBTITLE);
    outputLabel_ = create(L"STATIC", L"输出文件夹", SS_LEFT, 0, ID_OUTPUT_LABEL);
    outputEdit_ = create(L"EDIT", L"", ES_AUTOHSCROLL | ES_READONLY, WS_EX_CLIENTEDGE, ID_OUTPUT_EDIT);
    browseButton_ = create(L"BUTTON", L"选择", BS_OWNERDRAW, 0, ID_BROWSE);
    formatLabel_ = create(L"STATIC", L"图片格式", SS_LEFT, 0, ID_FORMAT_LABEL);
    formatCombo_ = create(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 0, ID_FORMAT);
    qualityLabel_ = create(L"STATIC", L"质量", SS_LEFT, 0, ID_QUALITY_LABEL);
    qualityEdit_ = create(L"EDIT", L"92", ES_AUTOHSCROLL | ES_NUMBER, WS_EX_CLIENTEDGE, ID_QUALITY);

    tabSingleButton_ = create(L"BUTTON", L"单张截图", BS_OWNERDRAW, 0, ID_TAB_SINGLE);
    tabBatchButton_ = create(L"BUTTON", L"多张截图", BS_OWNERDRAW, 0, ID_TAB_BATCH);
    singleCaptureButton_ = create(L"BUTTON", L"截取当前帧", BS_OWNERDRAW, 0, ID_CAPTURE_SINGLE);

    autoRadio_ = create(L"BUTTON", L"按数量自动均分", BS_AUTORADIOBUTTON | WS_GROUP, 0, ID_AUTO_RADIO);
    countLabel_ = create(L"STATIC", L"张数", SS_LEFT, 0, ID_COUNT_LABEL);
    countEdit_ = create(L"EDIT", L"3", ES_AUTOHSCROLL | ES_NUMBER, WS_EX_CLIENTEDGE, ID_COUNT);
    customRadio_ = create(L"BUTTON", L"自定义时间点", BS_AUTORADIOBUTTON, 0, ID_CUSTOM_RADIO);


    timeEdit_ = create(L"EDIT", L"", ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, ID_TIME_EDIT);
    addTimeButton_ = create(L"BUTTON", L"添加", BS_OWNERDRAW, 0, ID_ADD_TIME);
    addCurrentButton_ = create(L"BUTTON", L"添加当前位置", BS_OWNERDRAW, 0, ID_ADD_CURRENT);
    previewTimeButton_ = create(L"BUTTON", L"预览", BS_OWNERDRAW, 0, ID_PREVIEW_TIME);
    deleteTimeButton_ = create(L"BUTTON", L"删除", BS_OWNERDRAW, 0, ID_DELETE_TIME);
    timeList_ = create(L"LISTBOX", L"", WS_BORDER | WS_VSCROLL | LBS_NOTIFY | WS_HSCROLL,
                       0, ID_TIME_LIST);
    batchCaptureButton_ = create(L"BUTTON", L"开始批量截图", BS_OWNERDRAW, 0, ID_CAPTURE_BATCH);
    cancelButton_ = create(L"BUTTON", L"取消", BS_OWNERDRAW, 0, ID_CANCEL);
    statusLabel_ = create(L"STATIC", L"拖放视频文件，或点击“打开视频”", SS_LEFT | SS_ENDELLIPSIS, 0, ID_STATUS);
    progressBar_ = create(PROGRESS_CLASSW, L"", PBS_SMOOTH, 0, ID_PROGRESS);

    SendMessageW(progressBar_, PBM_SETRANGE32, 0, 100);
    SendMessageW(progressBar_, PBM_SETPOS, 0, 0);
    SendMessageW(timeEdit_, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"例如 00:25:00.000"));
    SendMessageW(countEdit_, EM_SETLIMITTEXT, 3, 0);
    SendMessageW(qualityEdit_, EM_SETLIMITTEXT, 3, 0);
    SendMessageW(formatCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"PNG"));
    SendMessageW(formatCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"JPEG"));
    SendMessageW(formatCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"WebP"));
    SendMessageW(formatCombo_, CB_SETCURSEL, 0, 0);



    subtitleTracks_.clear();
    RefreshSubtitleTracks();

    SendMessageW(autoRadio_, BM_SETCHECK, BST_CHECKED, 0);
    SendMessageW(customRadio_, BM_SETCHECK, BST_UNCHECKED, 0);

    for (HWND button : buttons_) {
        SetControlFont(button, uiFont_);
    }
    CreateUiFonts();

    outputFolder_ = GetDefaultOutputDir();
    SetWindowTextW(outputEdit_, outputFolder_.c_str());
    LoadSettings();
    SetWindowTextW(qualityEdit_, std::to_wstring(quality_).c_str());
    SetWindowTextW(countEdit_, std::to_wstring(autoCount_).c_str());
    SetWindowTextW(outputEdit_, outputFolder_.c_str());

    DragAcceptFiles(hwnd_, TRUE);
    UpdateTabVisibility();
    LayoutControls();
    UpdatePlaybackUi();
    SetCaptureBusy(false);
}

void App::ApplyTheme(HWND control) {
    if (!control) {
        return;
    }
    themedControls_.push_back(control);
    SetWindowTheme(control, L"DarkMode_Explorer", nullptr);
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
    SetControlFont(preview_, uiFont_);
    SetControlFont(timeLabel_, uiFont_);
    SetControlFont(statusLabel_, uiFont_);

    if (!dwriteFactory_) {
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                            reinterpret_cast<IUnknown**>(&dwriteFactory_));
    }
    if (dwriteFactory_) {
        SafeRelease(titleFormat_);
        SafeRelease(subtitleFormat_);
        dwriteFactory_->CreateTextFormat(
            L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL, 23.0f, L"zh-CN", &titleFormat_);
        dwriteFactory_->CreateTextFormat(
            L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL, 11.0f, L"zh-CN", &subtitleFormat_);
        if (titleFormat_ && accentBrush_) {
            titleFormat_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
        if (subtitleFormat_ && accentBrush_) {
            subtitleFormat_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
    }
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
    const int previewWidth = std::max(Scale(430), width - (margin * 2) - rightWidth - gap);
    const int previewHeight = std::max(Scale(260), height - top - transportHeight - bottomMargin - Scale(8));
    const int rightX = margin + previewWidth + gap;
    const int rightHeight = std::max(Scale(420), height - top - bottomMargin);
    const int transportY = top + previewHeight + Scale(6);

    auto move = [](HWND control, int x, int y, int w, int h) {
        if (control) {
            MoveWindow(control, x, y, std::max(1, w), std::max(1, h), TRUE);
        }
    };

    move(openButton_, width - margin - Scale(120), Scale(13), Scale(120), Scale(34));
    move(preview_, margin, top, previewWidth, previewHeight);

    const int rowY = transportY + Scale(8);
    int x = margin;
    move(backButton_, x, rowY, Scale(72), Scale(30)); x += Scale(78);
    move(playButton_, x, rowY, Scale(82), Scale(30)); x += Scale(88);
    move(forwardButton_, x, rowY, Scale(72), Scale(30)); x += Scale(78);
    move(muteButton_, x, rowY, Scale(68), Scale(30)); x += Scale(76);
    move(timeLabel_, x, rowY, previewWidth - (x - margin) - Scale(8), Scale(30));
    move(timeline_, margin, rowY + Scale(38), previewWidth, Scale(34));

    move(subtitleLabel_, rightX, top + Scale(6), rightWidth, Scale(22));
    move(subtitleCombo_, rightX, top + Scale(28), rightWidth, Scale(250));
    move(outputLabel_, rightX, top + Scale(68), rightWidth, Scale(22));
    move(outputEdit_, rightX, top + Scale(90), rightWidth - Scale(82), Scale(28));
    move(browseButton_, rightX + rightWidth - Scale(74), top + Scale(90), Scale(74), Scale(28));
    move(formatLabel_, rightX, top + Scale(132), Scale(88), Scale(22));
    move(formatCombo_, rightX, top + Scale(154), Scale(112), Scale(240));
    move(qualityLabel_, rightX + Scale(132), top + Scale(132), Scale(54), Scale(22));
    move(qualityEdit_, rightX + Scale(188), top + Scale(154), Scale(64), Scale(28));

    const int tabY = top + Scale(202);
    const int tabButtonWidth = (rightWidth - Scale(8)) / 2;
    move(tabSingleButton_, rightX + Scale(4), tabY, tabButtonWidth, Scale(34));
    move(tabBatchButton_, rightX + Scale(4) + tabButtonWidth, tabY, tabButtonWidth, Scale(34));

    const int innerX = rightX + Scale(8);
    const int innerY = tabY + Scale(42);
    const int innerWidth = rightWidth - Scale(16);
    const int innerHeight = std::max(Scale(150), rightHeight - Scale(330));
    const int innerBottom = innerY + innerHeight;

    move(singleCaptureButton_, innerX + Scale(8), innerBottom - Scale(52), innerWidth - Scale(16), Scale(40));

    move(autoRadio_, innerX + Scale(8), innerY + Scale(8), Scale(155), Scale(26));
    move(countLabel_, innerX + Scale(172), innerY + Scale(10), Scale(48), Scale(22));
    move(countEdit_, innerX + Scale(222), innerY + Scale(6), Scale(58), Scale(28));
    move(customRadio_, innerX + Scale(8), innerY + Scale(42), Scale(155), Scale(26));
    move(timeEdit_, innerX + Scale(8), innerY + Scale(76), innerWidth - Scale(96), Scale(28));
    move(addTimeButton_, innerX + innerWidth - Scale(80), innerY + Scale(76), Scale(72), Scale(28));
    move(addCurrentButton_, innerX + Scale(8), innerY + Scale(112), Scale(108), Scale(28));
    move(previewTimeButton_, innerX + Scale(122), innerY + Scale(112), Scale(70), Scale(28));
    move(deleteTimeButton_, innerX + Scale(198), innerY + Scale(112), Scale(70), Scale(28));
    move(timeList_, innerX + Scale(8), innerY + Scale(150), innerWidth - Scale(16),
         std::max(Scale(52), innerHeight - Scale(206)));
    move(batchCaptureButton_, innerX + Scale(8), innerBottom - Scale(52), innerWidth - Scale(16), Scale(40));

    move(statusLabel_, rightX, top + rightHeight - Scale(78), rightWidth - Scale(88), Scale(36));
    move(progressBar_, rightX, top + rightHeight - Scale(38), rightWidth - Scale(88), Scale(16));
    move(cancelButton_, rightX + rightWidth - Scale(80), top + rightHeight - Scale(44), Scale(80), Scale(28));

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
    if (!backgroundGradient_) {
        const D2D1_GRADIENT_STOP stops[] = {
            {0.0f, Color(0.035f, 0.052f, 0.090f)},
            {0.55f, Color(0.050f, 0.066f, 0.105f)},
            {1.0f, Color(0.026f, 0.032f, 0.047f)},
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
        renderTarget_->CreateSolidColorBrush(Color(0.075f, 0.090f, 0.125f, 0.96f), &panelBrush_);
    }
    if (!accentBrush_) {
        renderTarget_->CreateSolidColorBrush(Color(0.145f, 0.430f, 1.0f), &accentBrush_);
    }

    renderTarget_->BeginDraw();
    renderTarget_->Clear(Color(0.026f, 0.032f, 0.047f));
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
        renderTarget_->FillRoundedRectangle(
            D2D1::RoundedRect(
                D2D1::RectF(widthDip - margin - rightWidth, top, widthDip - margin, heightDip - margin),
                9.0f, 9.0f),
            panelBrush_);
        if (accentBrush_) {
            renderTarget_->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(widthDip - margin - rightWidth, top,
                                               widthDip - margin, top + 2.0f), 1.0f, 1.0f),
                accentBrush_);
        }
    }
    if (titleFormat_ && accentBrush_) {
        const std::wstring title = L"视频自动截图";
        renderTarget_->DrawTextW(title.c_str(), static_cast<UINT32>(title.size()), titleFormat_,
                                 D2D1::RectF(18, 8, 460, 38), accentBrush_);
    }
    if (subtitleFormat_ && accentBrush_) {
        const std::wstring subtitle = L"AVC / HEVC / HDR / Dolby Vision · 原生视频截帧";
        renderTarget_->DrawTextW(subtitle.c_str(), static_cast<UINT32>(subtitle.size()), subtitleFormat_,
                                 D2D1::RectF(19, 35, 600, 54),
                                 accentBrush_);
    }
    const HRESULT result = renderTarget_->EndDraw();
    if (result == D2DERR_RECREATE_TARGET) {
        SafeRelease(backgroundGradient_);
        SafeRelease(panelBrush_);
        SafeRelease(accentBrush_);
        SafeRelease(renderTarget_);
    }
}

void App::DrawOwnerButton(const DRAWITEMSTRUCT* item) {
    if (!item || item->CtlType != ODT_BUTTON) {
        return;
    }
    const int id = static_cast<int>(item->CtlID);
    const bool tabButton = id == ID_TAB_SINGLE || id == ID_TAB_BATCH;
    const bool tabActive = (id == ID_TAB_SINGLE && activeTab_ == 0) ||
                           (id == ID_TAB_BATCH && activeTab_ == 1);
    const bool accent = id == ID_OPEN || id == ID_CAPTURE_SINGLE || id == ID_CAPTURE_BATCH || tabActive;
    const bool danger = id == ID_CANCEL;
    const bool disabled = (item->itemState & ODS_DISABLED) != 0;
    const bool selected = (item->itemState & ODS_SELECTED) != 0;

    COLORREF background = RGB(38, 45, 59);
    COLORREF border = RGB(67, 78, 100);
    COLORREF text = RGB(232, 237, 247);
    if (tabButton && !tabActive) {
        background = RGB(30, 36, 48);
        border = RGB(55, 64, 81);
    } else if (accent) {
        background = RGB(34, 103, 238);
        border = RGB(64, 137, 255);
    }
    if (danger) {
        background = RGB(104, 47, 60);
        border = RGB(152, 75, 93);
    }
    if (disabled) {
        background = RGB(31, 35, 44);
        border = RGB(48, 54, 66);
        text = RGB(113, 121, 137);
    } else if (selected) {
        background = accent ? RGB(23, 76, 194) : (danger ? RGB(77, 35, 45) : RGB(29, 35, 47));
    }

    HDC dc = item->hDC;
    RECT rect = item->rcItem;
    HBRUSH brush = CreateSolidBrush(background);
    HPEN pen = CreatePen(PS_SOLID, 1, border);
    HBRUSH oldBrush = static_cast<HBRUSH>(SelectObject(dc, brush));
    HPEN oldPen = static_cast<HPEN>(SelectObject(dc, pen));
    RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom, 8, 8);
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
    if (item->itemState & ODS_FOCUS) {
        RECT focus = rect;
        InflateRect(&focus, -3, -3);
        DrawFocusRect(dc, &focus);
    }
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
                SetWindowTextW(outputEdit_, outputFolder_.c_str());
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
                    L"视频自动截图", MB_ICONERROR | MB_OK);
        return;
    }

    currentVideoPath_ = path;
    currentVideoStem_ = std::filesystem::path(path).stem().wstring();
    if (currentVideoStem_.empty()) {
        currentVideoStem_ = std::filesystem::path(path).filename().wstring();
    }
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
    case ID_SUBTITLE:
        if (notificationCode == CBN_SELCHANGE) {
            ApplySubtitleSelection();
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
        if (notificationCode == CBN_SELCHANGE) {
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
            SendMessageW(autoRadio_, BM_SETCHECK, BST_CHECKED, 0);
            SendMessageW(customRadio_, BM_SETCHECK, BST_UNCHECKED, 0);
            UpdateTabVisibility();
            SaveSettings();
        }
        break;
    case ID_CUSTOM_RADIO:
        if (notificationCode == BN_CLICKED) {
            batchMode_ = BatchMode::Custom;
            SendMessageW(autoRadio_, BM_SETCHECK, BST_UNCHECKED, 0);
            SendMessageW(customRadio_, BM_SETCHECK, BST_CHECKED, 0);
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
    return JoinPath(JoinPath(GetLocalAppDataDir(), L"VideoAutoScreenshot"), L"settings.ini");
}

void App::LoadSettings() {
    const std::wstring path = SettingsPath();
    outputFolder_ = GetDefaultOutputDir();
    imageFormat_ = ImageFormat::Png;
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
        }
    }
    quality_ = std::clamp(quality_, 1, 100);
    autoCount_ = std::clamp(autoCount_, 1, 999);

    if (outputEdit_) SetWindowTextW(outputEdit_, outputFolder_.c_str());
    if (formatCombo_) {
        SendMessageW(formatCombo_, CB_SETCURSEL,
                     imageFormat_ == ImageFormat::Jpeg ? 1 : imageFormat_ == ImageFormat::Webp ? 2 : 0, 0);
    }
    if (qualityEdit_) SetWindowTextW(qualityEdit_, std::to_wstring(quality_).c_str());
    if (countEdit_) SetWindowTextW(countEdit_, std::to_wstring(autoCount_).c_str());
    if (autoRadio_ && customRadio_) {
        SendMessageW(autoRadio_, BM_SETCHECK, batchMode_ == BatchMode::Auto ? BST_CHECKED : BST_UNCHECKED, 0);
        SendMessageW(customRadio_, BM_SETCHECK, batchMode_ == BatchMode::Custom ? BST_CHECKED : BST_UNCHECKED, 0);
    }
}

void App::SaveSettings() {
    const std::wstring path = SettingsPath();
    EnsureDirectory(std::filesystem::path(path).parent_path().wstring());
    SetWindowTextW(outputEdit_, outputFolder_.c_str());

    std::ostringstream output;
    output << "outputFolder=" << NarrowUtf8(outputFolder_) << "\n";
    output << "format=" << NarrowUtf8(DisplayNameForFormat(imageFormat_)) << "\n";
    output << "quality=" << quality_ << "\n";
    output << "autoCount=" << autoCount_ << "\n";
    output << "batchMode=" << (batchMode_ == BatchMode::Custom ? 1 : 0) << "\n";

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
    if (outputFolder_.empty()) {
        outputFolder_ = GetDefaultOutputDir();
    }
    if (!EnsureDirectory(outputFolder_)) {
        SetStatus(L"无法创建输出文件夹：" + outputFolder_, true);
        ShowOutputFolderDialog();
        return;
    }

    captureOutputFolder_ = outputFolder_;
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
    EnableWindow(browseButton_, !running);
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















