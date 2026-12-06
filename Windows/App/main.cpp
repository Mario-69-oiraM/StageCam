// StageCam for Windows: entry point, main window, controls and notification-area icon.
// The counterpart of StageCamApp.swift, AppModel.swift and ContentView.swift.

#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <windowsx.h>
#include <mfapi.h>

#include <winrt/base.h>

#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "../Shared/StageCamShared.h"
#include "Pipeline.h"
#include "PreviewView.h"
#include "RegionSelector.h"
#include "Settings.h"
#include "VirtualCameraInstaller.h"

namespace {

constexpr wchar_t kWindowClass[] = L"StageCamMainWindow";
constexpr wchar_t kInstanceMutex[] = L"Local\\StageCamSingleInstance";

enum : UINT {
    WM_APP_PREVIEW = WM_APP + 1,
    WM_APP_STATS,
    WM_APP_CAMERA_ERROR,  // lParam: std::wstring*
    WM_APP_SCREEN_ERROR,  // lParam: std::wstring*
    WM_APP_TRAY,
    WM_APP_SHOW,
};

enum : UINT_PTR { kPollTimer = 1, kSaveTimer = 2 };

enum ControlId : int {
    IDC_INSTALL = 100,
    IDC_REMOVE,
    IDC_CAMERA,
    IDC_MIRROR,
    IDC_REFRESH_CAMERAS,
    IDC_BACKGROUND,
    IDC_BLUR,
    IDC_COLOR,
    IDC_IMAGE,
    IDC_SHARE,
    IDC_SELECT_REGION,
    IDC_WHOLE_DISPLAY,
    IDC_REFRESH_WINDOWS,
    IDC_STYLE_CUTOUT,
    IDC_STYLE_BOX,
    IDC_STYLE_BUBBLE,
    IDC_PERSON_SIZE,
    IDC_SOFTNESS,
    IDC_QUALITY,
    IDC_PRESET_FIRST = 150,  // + LayoutPreset index

    IDM_BACKGROUND_FIRST = 300,
    IDM_PRESET_FIRST = 400,
    IDM_OPEN = 500,
    IDM_QUIT,
};

constexpr int kPanelWidth = 340;  // DIPs

std::wstring* NewString(const std::wstring& s) { return new std::wstring(s); }

class App {
public:
    int Run(HINSTANCE instance, int show);

private:
    static LRESULT CALLBACK WndProc(HWND, UINT, WPARAM, LPARAM);
    LRESULT HandleMessage(UINT, WPARAM, LPARAM);

    // Setup
    void CreateControls();
    HWND Make(const wchar_t* cls, const wchar_t* text, DWORD style, int id = 0, DWORD exStyle = 0);
    HWND Label(const wchar_t* text) { return Make(WC_STATICW, text, SS_LEFT | SS_NOPREFIX); }
    HWND Button(const wchar_t* text, int id, DWORD extra = 0) { return Make(WC_BUTTONW, text, BS_PUSHBUTTON | extra, id); }
    HWND Slider(int id, int lo, int hi);
    void UpdateFonts();
    void Start();

    // Layout and state → controls
    int S(int dips) const { return MulDiv(dips, dpi_, 96); }
    void Layout();
    void SyncLists();     // camera and screen-source lists
    void SyncControls();  // everything that mirrors settings_
    void UpdateVirtualCameraStatus();
    void PaintStatus(HDC dc);

    // Actions
    template <typename F> void ChangeSettings(F&& change);
    void OnCommand(int id, int code, HWND control);
    void OnSlider(HWND slider);
    void RefreshCameras();
    void RefreshScreenSources();
    void UpdateScreenCapture();
    void PickColor();
    void ChooseImage();
    void SelectRegionOnDisplay();
    void Apply(LayoutPreset preset);
    void Move(double dx, double dy);
    void Zoom(double factor);

    // Notification area
    void AddTrayIcon();
    void ShowTrayMenu();
    void ShowWindowFromTray();

    HINSTANCE instance_ = nullptr;
    HWND hwnd_ = nullptr;
    UINT dpi_ = 96;
    HFONT font_ = nullptr, boldFont_ = nullptr, smallFont_ = nullptr;
    HBRUSH swatchBrush_ = nullptr;
    HICON icon_ = nullptr;
    bool trayHintShown_ = false;

    std::unique_ptr<Pipeline> pipeline_;
    PreviewView preview_;
    CompositionSettings settings_;
    bool settingsDirty_ = false;

    std::vector<CameraInfo> cameras_;
    std::wstring selectedCameraId_;
    std::wstring cameraError_;

    std::vector<ScreenSourceInfo> screenSources_;
    int screenSourceIndex_ = -1;
    std::optional<RECT> screenRegion_;
    std::wstring screenError_;

    double outputFps_ = 0;
    bool installed_ = false;
    bool cameraInUse_ = false;
    bool installing_ = false;
    std::wstring installerMessage_;
    std::wstring virtualCameraStatus_;

    // Controls
    HWND hdrVirtual_{}, txtStatus_{}, btnInstall_{}, btnRemove_{};
    HWND hdrWebcam_{}, lblCamera_{}, cmbCamera_{}, chkMirror_{}, btnRefreshCameras_{};
    HWND hdrBackground_{}, lblBackground_{}, cmbBackground_{};
    HWND lblBlur_{}, trkBlur_{};
    HWND lblColor_{}, btnColor_{}, swatch_{};
    HWND btnImage_{}, txtImage_{};
    HWND lblShare_{}, cmbShare_{}, btnSelectRegion_{}, btnWholeDisplay_{}, txtRegion_{}, btnRefreshWindows_{},
        txtScreenError_{};
    HWND hdrYou_{}, lblStyle_{}, btnStyle_[3]{}, lblSize_{}, trkSize_{}, lblPosition_{}, btnPreset_[5]{};
    HWND lblSoftness_{}, trkSoftness_{}, lblQuality_{}, cmbQuality_{}, txtSegError_{};
    std::vector<HWND> allControls_;
    RECT statusRect_{};
};

// =============================================================================================
// Startup
// =============================================================================================

int App::Run(HINSTANCE instance, int show) {
    instance_ = instance;
    icon_ = LoadIconW(instance, MAKEINTRESOURCEW(1));
    if (!icon_) icon_ = LoadIconW(nullptr, IDI_APPLICATION);

    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES | ICC_BAR_CLASSES};
    InitCommonControlsEx(&icc);
    PreviewView::Register(instance);

    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = instance;
    wc.hIcon = icon_;
    wc.hIconSm = icon_;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = kWindowClass;
    RegisterClassExW(&wc);

    settings_ = CompositionSettings::Load();
    selectedCameraId_ = LoadPref(L"camera");
    pipeline_ = std::make_unique<Pipeline>();
    pipeline_->SetSettings(settings_);

    const UINT systemDpi = GetDpiForSystem();
    hwnd_ = CreateWindowExW(0, kWindowClass, L"StageCam", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT,
                            CW_USEDEFAULT, MulDiv(1100, systemDpi, 96), MulDiv(720, systemDpi, 96), nullptr, nullptr,
                            instance, this);
    if (!hwnd_) return 1;

    // Keep StageCam's own window out of screen captures, so sharing a display can't show the preview.
    SetWindowDisplayAffinity(hwnd_, WDA_EXCLUDEFROMCAPTURE);

    ShowWindow(hwnd_, show);
    UpdateWindow(hwnd_);
    AddTrayIcon();
    Start();

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(hwnd_, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    if (settingsDirty_) settings_.Save();
    pipeline_.reset();
    return static_cast<int>(msg.wParam);
}

void App::Start() {
    Pipeline& p = *pipeline_;
    p.onPreview = [hwnd = hwnd_] { PostMessageW(hwnd, WM_APP_PREVIEW, 0, 0); };
    p.onStats = [hwnd = hwnd_](double fps) { PostMessageW(hwnd, WM_APP_STATS, static_cast<WPARAM>(fps * 10), 0); };
    p.onDeviceLost = [hwnd = hwnd_] {
        PostMessageW(hwnd, WM_APP_CAMERA_ERROR, 1,
                     reinterpret_cast<LPARAM>(NewString(L"The graphics driver was reset. Quit and reopen StageCam.")));
    };
    p.camera.onError = [hwnd = hwnd_](const std::wstring& e) { PostMessageW(hwnd, WM_APP_CAMERA_ERROR, 0, reinterpret_cast<LPARAM>(NewString(e))); };
    p.screen.onError = [hwnd = hwnd_](const std::wstring& e) { PostMessageW(hwnd, WM_APP_SCREEN_ERROR, 0, reinterpret_cast<LPARAM>(NewString(e))); };

    if (!p.compositor.IsReady()) cameraError_ = L"StageCam couldn't start the graphics device.";
    RefreshCameras();
    p.camera.Start(selectedCameraId_);
    ScreenCapture::RequestBorderlessAccess();
    RefreshScreenSources();
    UpdateScreenCapture();
    UpdateVirtualCameraStatus();
    SetTimer(hwnd_, kPollTimer, 2000, nullptr);
    SyncLists();
    SyncControls();
    Layout();
    if (!cameraError_.empty()) preview_.SetMessage(cameraError_);
}

HWND App::Make(const wchar_t* cls, const wchar_t* text, DWORD style, int id, DWORD exStyle) {
    HWND h = CreateWindowExW(exStyle, cls, text, WS_CHILD | style, 0, 0, 10, 10, hwnd_,
                             reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance_, nullptr);
    allControls_.push_back(h);
    return h;
}

HWND App::Slider(int id, int lo, int hi) {
    HWND h = Make(TRACKBAR_CLASSW, L"", TBS_HORIZONTAL | TBS_NOTICKS | WS_TABSTOP, id);
    SendMessageW(h, TBM_SETRANGEMIN, FALSE, lo);
    SendMessageW(h, TBM_SETRANGEMAX, TRUE, hi);
    return h;
}

void App::CreateControls() {
    hdrVirtual_ = Label(L"Virtual camera");
    txtStatus_ = Label(L"");
    btnInstall_ = Button(L"Install", IDC_INSTALL, WS_TABSTOP);
    btnRemove_ = Button(L"Remove", IDC_REMOVE, WS_TABSTOP);

    hdrWebcam_ = Label(L"Webcam");
    lblCamera_ = Label(L"Camera");
    cmbCamera_ = Make(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, IDC_CAMERA);
    chkMirror_ = Make(WC_BUTTONW, L"Mirror output", BS_AUTOCHECKBOX | WS_TABSTOP, IDC_MIRROR);
    btnRefreshCameras_ = Button(L"Refresh cameras", IDC_REFRESH_CAMERAS, WS_TABSTOP);

    hdrBackground_ = Label(L"Background");
    lblBackground_ = Label(L"Background");
    cmbBackground_ = Make(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_TABSTOP, IDC_BACKGROUND);
    for (auto kind : kAllBackgrounds) SendMessageW(cmbBackground_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(::Label(kind)));
    lblBlur_ = Label(L"Blur");
    trkBlur_ = Slider(IDC_BLUR, 4, 40);
    lblColor_ = Label(L"Color");
    btnColor_ = Button(L"Choose color…", IDC_COLOR, WS_TABSTOP);
    swatch_ = Make(WC_STATICW, L"", SS_LEFT | WS_BORDER);
    btnImage_ = Button(L"Choose image…", IDC_IMAGE, WS_TABSTOP);
    txtImage_ = Label(L"");
    lblShare_ = Label(L"Share");
    cmbShare_ = Make(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, IDC_SHARE);
    btnSelectRegion_ = Button(L"Select region…", IDC_SELECT_REGION, WS_TABSTOP);
    btnWholeDisplay_ = Button(L"Whole display", IDC_WHOLE_DISPLAY, WS_TABSTOP);
    txtRegion_ = Label(L"");
    btnRefreshWindows_ = Button(L"Refresh windows", IDC_REFRESH_WINDOWS, WS_TABSTOP);
    txtScreenError_ = Label(L"");

    hdrYou_ = Label(L"You");
    lblStyle_ = Label(L"Style");
    const PersonStyle styles[] = {PersonStyle::Cutout, PersonStyle::Box, PersonStyle::Bubble};
    for (int i = 0; i < 3; ++i) {
        btnStyle_[i] = Make(WC_BUTTONW, ::Label(styles[i]),
                            BS_AUTORADIOBUTTON | BS_PUSHLIKE | WS_TABSTOP | (i == 0 ? WS_GROUP : 0), IDC_STYLE_CUTOUT + i);
    }
    lblSize_ = Label(L"Size");
    trkSize_ = Slider(IDC_PERSON_SIZE, 12, 160);
    lblPosition_ = Label(L"Position");
    for (int i = 0; i < 5; ++i) {
        btnPreset_[i] = Button(ShortLabel(kAllPresets[i]), IDC_PRESET_FIRST + i, WS_TABSTOP | (i == 0 ? WS_GROUP : 0));
    }
    lblSoftness_ = Label(L"Edge softness");
    trkSoftness_ = Slider(IDC_SOFTNESS, 0, 120);
    lblQuality_ = Label(L"Cut-out quality");
    cmbQuality_ = Make(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_TABSTOP, IDC_QUALITY);
    for (auto q : {SegmentationQuality::Fast, SegmentationQuality::Balanced, SegmentationQuality::Accurate}) {
        SendMessageW(cmbQuality_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(::Label(q)));
    }
    txtSegError_ = Label(L"");

    UpdateFonts();
}

void App::UpdateFonts() {
    NONCLIENTMETRICSW metrics{sizeof(metrics)};
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, dpi_);
    LOGFONTW lf = metrics.lfMessageFont;
    for (HFONT f : {font_, boldFont_, smallFont_}) {
        if (f) DeleteObject(f);
    }
    font_ = CreateFontIndirectW(&lf);
    lf.lfWeight = FW_SEMIBOLD;
    boldFont_ = CreateFontIndirectW(&lf);
    lf.lfWeight = FW_NORMAL;
    lf.lfHeight = lf.lfHeight * 9 / 10;
    smallFont_ = CreateFontIndirectW(&lf);

    for (HWND h : allControls_) SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(font_), FALSE);
    for (HWND h : {hdrVirtual_, hdrWebcam_, hdrBackground_, hdrYou_}) {
        SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(boldFont_), FALSE);
    }
    for (HWND h : {txtImage_, txtRegion_, txtScreenError_, txtSegError_}) {
        SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(smallFont_), FALSE);
    }
}

// =============================================================================================
// Layout
// =============================================================================================

void App::Layout() {
    if (!hwnd_ || !txtStatus_) return;
    RECT client;
    GetClientRect(hwnd_, &client);
    const int W = client.right, H = client.bottom;
    const int panelX = W - S(kPanelWidth);

    // ---- Preview pane ----
    const int pad = S(16);
    const int paneW = (std::max)(S(200), panelX - 2 * pad);
    const int footer = S(52);
    int previewH = (std::min)(paneW * 9 / 16, (std::max)(S(120), H - 2 * pad - footer));
    SetWindowPos(preview_.Handle(), nullptr, pad, pad, paneW, previewH, SWP_NOZORDER | SWP_NOACTIVATE);
    statusRect_ = RECT{pad, pad + previewH + S(8), pad + paneW, pad + previewH + footer};

    // ---- Controls panel ----
    SendMessageW(hwnd_, WM_SETREDRAW, FALSE, 0);
    for (HWND h : allControls_) ShowWindow(h, SW_HIDE);

    const int x0 = panelX + S(16);
    const int fullW = S(kPanelWidth) - S(32);
    const int labelW = S(112);
    const int cx = x0 + labelW + S(8);
    const int cw = fullW - labelW - S(8);
    const int rowH = S(26);
    const int gap = S(6);
    int y = S(14);

    auto place = [&](HWND h, int x, int yy, int w, int hh) {
        SetWindowPos(h, nullptr, x, yy, w, hh, SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    };
    auto header = [&](HWND h) {
        if (y > S(14)) y += S(12);
        place(h, x0, y, fullW, S(20));
        y += S(24);
    };
    auto row = [&](HWND label, HWND control, int dropHeight = 0) {
        place(label, x0, y + S(4), labelW, S(20));
        place(control, cx, y, cw, dropHeight ? dropHeight : rowH);
        y += rowH + gap;
    };
    auto full = [&](HWND h, int hh = 0) {
        place(h, x0, y, fullW, hh ? hh : rowH);
        y += (hh ? hh : rowH) + gap;
    };
    // Multi-line text sized to its content.
    auto text = [&](HWND h, const std::wstring& s) {
        if (s.empty()) return;
        HDC dc = GetDC(h);
        HGDIOBJ old = SelectObject(dc, reinterpret_cast<HFONT>(SendMessageW(h, WM_GETFONT, 0, 0)));
        RECT r{0, 0, fullW, 0};
        DrawTextW(dc, s.c_str(), -1, &r, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
        SelectObject(dc, old);
        ReleaseDC(h, dc);
        full(h, r.bottom + S(2));
    };

    // Virtual camera
    header(hdrVirtual_);
    text(txtStatus_, virtualCameraStatus_);
    place(btnInstall_, x0, y, S(110), rowH);
    place(btnRemove_, x0 + S(118), y, S(110), rowH);
    y += rowH + gap;

    // Webcam
    header(hdrWebcam_);
    row(lblCamera_, cmbCamera_, S(240));
    full(chkMirror_, S(22));
    place(btnRefreshCameras_, x0, y, S(140), rowH);
    y += rowH + gap;

    // Background
    header(hdrBackground_);
    row(lblBackground_, cmbBackground_, S(200));
    switch (settings_.background) {
    case BackgroundKind::Blur:
        row(lblBlur_, trkBlur_);
        break;
    case BackgroundKind::Color:
        place(lblColor_, x0, y + S(4), labelW, S(20));
        place(btnColor_, cx, y, cw - S(34), rowH);
        place(swatch_, cx + cw - S(26), y + S(1), S(26), rowH - S(2));
        y += rowH + gap;
        break;
    case BackgroundKind::Image:
        place(btnImage_, x0, y, S(140), rowH);
        y += rowH + gap;
        text(txtImage_, settings_.backgroundImagePath.empty()
                            ? std::wstring()
                            : settings_.backgroundImagePath.substr(settings_.backgroundImagePath.find_last_of(L"\\/") + 1));
        break;
    case BackgroundKind::Screen: {
        row(lblShare_, cmbShare_, S(320));
        const bool display = screenSourceIndex_ >= 0 &&
                             screenSources_[screenSourceIndex_].id.kind == ScreenSourceId::Kind::Display;
        if (display) {
            place(btnSelectRegion_, x0, y, S(140), rowH);
            if (screenRegion_) place(btnWholeDisplay_, x0 + S(148), y, S(130), rowH);
            y += rowH + gap;
            if (screenRegion_) {
                const RECT& r = *screenRegion_;
                text(txtRegion_, L"Region: " + std::to_wstring(r.right - r.left) + L" × " +
                                     std::to_wstring(r.bottom - r.top) + L" at (" + std::to_wstring(r.left) + L", " +
                                     std::to_wstring(r.top) + L")");
            }
        }
        place(btnRefreshWindows_, x0, y, S(140), rowH);
        y += rowH + gap;
        text(txtScreenError_, screenError_);
        break;
    }
    case BackgroundKind::Original:
        break;
    }

    // You
    if (settings_.background != BackgroundKind::Original) {
        header(hdrYou_);
        place(lblStyle_, x0, y + S(4), labelW, S(20));
        const int segW = cw / 3;
        for (int i = 0; i < 3; ++i) place(btnStyle_[i], cx + i * segW, y, segW - (i < 2 ? S(2) : 0), rowH);
        y += rowH + gap;
        row(lblSize_, trkSize_);
        place(lblPosition_, x0, y + S(4), labelW, S(20));
        const int presetW = cw / 5;
        for (int i = 0; i < 5; ++i) place(btnPreset_[i], cx + i * presetW, y, presetW - S(2), rowH);
        y += rowH + gap;
        if (settings_.personStyle == PersonStyle::Cutout) {
            row(lblSoftness_, trkSoftness_);
            row(lblQuality_, cmbQuality_, S(120));
            text(txtSegError_, pipeline_->segmenter.Error());
        }
    }

    SendMessageW(hwnd_, WM_SETREDRAW, TRUE, 0);
    RedrawWindow(hwnd_, nullptr, nullptr, RDW_ERASE | RDW_FRAME | RDW_INVALIDATE | RDW_ALLCHILDREN);
}

void App::SyncLists() {
    SendMessageW(cmbCamera_, CB_RESETCONTENT, 0, 0);
    SendMessageW(cmbCamera_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"System default"));
    int cameraIndex = 0;
    for (size_t i = 0; i < cameras_.size(); ++i) {
        SendMessageW(cmbCamera_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(cameras_[i].name.c_str()));
        if (cameras_[i].id == selectedCameraId_) cameraIndex = static_cast<int>(i) + 1;
    }
    SendMessageW(cmbCamera_, CB_SETCURSEL, cameraIndex, 0);

    SendMessageW(cmbShare_, CB_RESETCONTENT, 0, 0);
    for (const auto& s : screenSources_) SendMessageW(cmbShare_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(s.name.c_str()));
    SendMessageW(cmbShare_, CB_SETCURSEL, screenSourceIndex_, 0);
}

void App::SyncControls() {
    Button_SetCheck(chkMirror_, settings_.mirror ? BST_CHECKED : BST_UNCHECKED);

    // Background
    SendMessageW(cmbBackground_, CB_SETCURSEL, static_cast<int>(settings_.background), 0);
    SendMessageW(trkBlur_, TBM_SETPOS, TRUE, static_cast<LPARAM>(settings_.blurRadius + 0.5));
    if (swatchBrush_) DeleteObject(swatchBrush_);
    swatchBrush_ = CreateSolidBrush(RGB(settings_.backgroundColor.r * 255, settings_.backgroundColor.g * 255,
                                        settings_.backgroundColor.b * 255));
    InvalidateRect(swatch_, nullptr, TRUE);

    // You
    for (int i = 0; i < 3; ++i) {
        Button_SetCheck(btnStyle_[i], static_cast<int>(settings_.personStyle) == i ? BST_CHECKED : BST_UNCHECKED);
    }
    SendMessageW(trkSize_, TBM_SETPOS, TRUE, static_cast<LPARAM>(settings_.personScale * 100 + 0.5));
    SendMessageW(trkSoftness_, TBM_SETPOS, TRUE, static_cast<LPARAM>(settings_.edgeSoftness * 10 + 0.5));
    SendMessageW(cmbQuality_, CB_SETCURSEL, static_cast<int>(settings_.quality), 0);
}

void App::UpdateVirtualCameraStatus() {
    Pipeline& p = *pipeline_;
    const bool supported = VirtualCameraInstaller::IsSupported();
    installed_ = supported && VirtualCameraInstaller::IsInstalled();
    if (installed_) p.sink.ConnectIfAvailable();
    else p.sink.Disconnect();
    cameraInUse_ = p.sink.IsInUse();

    std::wstring status;
    if (!supported) status = L"The StageCam camera needs Windows 11. The preview still works.";
    else if (installing_) status = L"Waiting for administrator approval…";
    else if (!installerMessage_.empty()) status = installerMessage_;
    else if (!installed_) status = L"The StageCam camera isn't installed yet. Click Install.";
    else if (cameraInUse_) status = L"Live: a meeting app is showing the StageCam camera.";
    else status = L"Ready: meeting apps can pick “StageCam” as their camera.";

    SetWindowTextW(btnInstall_, installed_ ? L"Reinstall" : L"Install");
    EnableWindow(btnInstall_, supported && !installing_);
    EnableWindow(btnRemove_, supported && !installing_ && installed_);

    if (status != virtualCameraStatus_) {
        virtualCameraStatus_ = status;
        SetWindowTextW(txtStatus_, status.c_str());
        Layout();
    }
    InvalidateRect(hwnd_, &statusRect_, TRUE);
}

void App::PaintStatus(HDC dc) {
    const RECT r = statusRect_;
    SetBkMode(dc, TRANSPARENT);

    // Dot: green when a meeting app is receiving frames, blue when ready, orange otherwise.
    const COLORREF dotColor = cameraInUse_ ? RGB(52, 168, 83) : installed_ ? RGB(66, 133, 244) : RGB(240, 150, 30);
    HBRUSH dot = CreateSolidBrush(dotColor);
    HGDIOBJ oldBrush = SelectObject(dc, dot);
    HGDIOBJ oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
    const int d = S(9), top = r.top + S(5);
    Ellipse(dc, r.left, top, r.left + d + 1, top + d + 1);
    SelectObject(dc, oldPen);
    SelectObject(dc, oldBrush);
    DeleteObject(dot);

    HGDIOBJ oldFont = SelectObject(dc, font_);
    SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
    const wchar_t* line = cameraInUse_ ? L"Sending to StageCam camera"
                          : installed_ ? L"StageCam camera ready – not in use by a meeting app"
                                       : L"Not connected to the virtual camera";
    RECT textRect{r.left + d + S(8), r.top, r.right - S(70), r.top + S(20)};
    DrawTextW(dc, line, -1, &textRect, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);

    wchar_t fps[32];
    swprintf_s(fps, L"%.0f fps", outputFps_);
    SetTextColor(dc, GetSysColor(COLOR_GRAYTEXT));
    RECT fpsRect{r.right - S(70), r.top, r.right, r.top + S(20)};
    DrawTextW(dc, fps, -1, &fpsRect, DT_RIGHT | DT_SINGLELINE | DT_VCENTER);

    SelectObject(dc, smallFont_);
    RECT hint{r.left, r.top + S(24), r.right, r.top + S(44)};
    DrawTextW(dc, L"Drag to move yourself · scroll or pinch to resize · double-click to reset", -1, &hint,
              DT_LEFT | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    SelectObject(dc, oldFont);
}

// =============================================================================================
// Actions
// =============================================================================================

template <typename F>
void App::ChangeSettings(F&& change) {
    const CompositionSettings old = settings_;
    change(settings_);
    if (settings_ == old) return;
    pipeline_->SetSettings(settings_);
    settingsDirty_ = true;
    SetTimer(hwnd_, kSaveTimer, 500, nullptr);  // saved shortly after the last change
    if (settings_.background != old.background) UpdateScreenCapture();
    if (settings_.background != old.background || settings_.personStyle != old.personStyle ||
        settings_.backgroundImagePath != old.backgroundImagePath) {
        Layout();
    }
    SyncControls();
}

void App::OnCommand(int id, int code, HWND) {
    switch (id) {
    case IDC_INSTALL:
        installing_ = true;
        installerMessage_.clear();
        UpdateVirtualCameraStatus();
        pipeline_->sink.Disconnect();
        VirtualCameraInstaller::InstallAsync(hwnd_);
        return;
    case IDC_REMOVE:
        installing_ = true;
        installerMessage_.clear();
        pipeline_->sink.Disconnect();
        UpdateVirtualCameraStatus();
        VirtualCameraInstaller::UninstallAsync(hwnd_);
        return;
    case IDC_CAMERA:
        if (code == CBN_SELCHANGE) {
            const int i = static_cast<int>(SendMessageW(cmbCamera_, CB_GETCURSEL, 0, 0));
            selectedCameraId_ = (i >= 1 && i - 1 < static_cast<int>(cameras_.size())) ? cameras_[i - 1].id : L"";
            SavePref(L"camera", selectedCameraId_);
            cameraError_.clear();
            pipeline_->camera.Start(selectedCameraId_);
        }
        return;
    case IDC_MIRROR:
        ChangeSettings([&](auto& s) { s.mirror = Button_GetCheck(chkMirror_) == BST_CHECKED; });
        return;
    case IDC_REFRESH_CAMERAS:
        RefreshCameras();
        SyncLists();
        return;
    case IDC_BACKGROUND:
        if (code == CBN_SELCHANGE) {
            const int i = static_cast<int>(SendMessageW(cmbBackground_, CB_GETCURSEL, 0, 0));
            if (i >= 0 && i < 5) ChangeSettings([&](auto& s) { s.background = kAllBackgrounds[i]; });
        }
        return;
    case IDC_COLOR: PickColor(); return;
    case IDC_IMAGE: ChooseImage(); return;
    case IDC_SHARE:
        if (code == CBN_SELCHANGE) {
            const int i = static_cast<int>(SendMessageW(cmbShare_, CB_GETCURSEL, 0, 0));
            if (i != screenSourceIndex_) {
                screenSourceIndex_ = i;
                screenRegion_.reset();
                UpdateScreenCapture();
                Layout();
            }
        }
        return;
    case IDC_SELECT_REGION: SelectRegionOnDisplay(); return;
    case IDC_WHOLE_DISPLAY:
        screenRegion_.reset();
        UpdateScreenCapture();
        Layout();
        return;
    case IDC_REFRESH_WINDOWS:
        RefreshScreenSources();
        SyncLists();
        Layout();
        return;
    case IDC_STYLE_CUTOUT:
    case IDC_STYLE_BOX:
    case IDC_STYLE_BUBBLE:
        ChangeSettings([&](auto& s) { s.personStyle = static_cast<PersonStyle>(id - IDC_STYLE_CUTOUT); });
        return;
    case IDC_QUALITY:
        if (code == CBN_SELCHANGE) {
            const int i = static_cast<int>(SendMessageW(cmbQuality_, CB_GETCURSEL, 0, 0));
            if (i >= 0 && i < 3) ChangeSettings([&](auto& s) { s.quality = static_cast<SegmentationQuality>(i); });
        }
        return;
    case IDM_OPEN: ShowWindowFromTray(); return;
    case IDM_QUIT: DestroyWindow(hwnd_); return;
    }
    if (id >= IDC_PRESET_FIRST && id < IDC_PRESET_FIRST + 5) Apply(kAllPresets[id - IDC_PRESET_FIRST]);
    if (id >= IDM_PRESET_FIRST && id < IDM_PRESET_FIRST + 5) Apply(kAllPresets[id - IDM_PRESET_FIRST]);
    if (id >= IDM_BACKGROUND_FIRST && id < IDM_BACKGROUND_FIRST + 5) {
        ChangeSettings([&](auto& s) { s.background = kAllBackgrounds[id - IDM_BACKGROUND_FIRST]; });
    }
}

void App::OnSlider(HWND slider) {
    const double v = static_cast<double>(SendMessageW(slider, TBM_GETPOS, 0, 0));
    if (slider == trkBlur_) ChangeSettings([&](auto& s) { s.blurRadius = v; });
    else if (slider == trkSize_) ChangeSettings([&](auto& s) { s.personScale = v / 100.0; });
    else if (slider == trkSoftness_) ChangeSettings([&](auto& s) { s.edgeSoftness = v / 10.0; });
}

void App::RefreshCameras() {
    cameras_ = CameraCapture::AvailableCameras();
    const bool known = std::any_of(cameras_.begin(), cameras_.end(), [&](auto& c) { return c.id == selectedCameraId_; });
    if (!selectedCameraId_.empty() && !known) selectedCameraId_.clear();
}

void App::RefreshScreenSources() {
    ScreenSourceId previous;
    const bool had = screenSourceIndex_ >= 0 && screenSourceIndex_ < static_cast<int>(screenSources_.size());
    if (had) previous = screenSources_[screenSourceIndex_].id;

    screenSources_ = ScreenCapture::LoadSources(hwnd_);
    screenSourceIndex_ = screenSources_.empty() ? -1 : 0;
    for (size_t i = 0; had && i < screenSources_.size(); ++i) {
        if (screenSources_[i].id == previous) screenSourceIndex_ = static_cast<int>(i);
    }
    if (had && !(screenSourceIndex_ >= 0 && screenSources_[screenSourceIndex_].id == previous)) {
        screenRegion_.reset();
        UpdateScreenCapture();
    }
}

void App::UpdateScreenCapture() {
    screenError_.clear();
    Pipeline& p = *pipeline_;
    if (settings_.background == BackgroundKind::Screen && screenSourceIndex_ >= 0 && p.compositor.Device()) {
        const auto& source = screenSources_[screenSourceIndex_];
        p.screen.Start(p.compositor.Device(), source.id,
                       source.id.kind == ScreenSourceId::Kind::Display ? screenRegion_ : std::nullopt);
    } else {
        p.screen.Stop();
    }
}

void App::PickColor() {
    static COLORREF custom[16] = {};
    CHOOSECOLORW cc{sizeof(cc)};
    cc.hwndOwner = hwnd_;
    cc.lpCustColors = custom;
    cc.rgbResult = RGB(settings_.backgroundColor.r * 255, settings_.backgroundColor.g * 255,
                       settings_.backgroundColor.b * 255);
    cc.Flags = CC_FULLOPEN | CC_RGBINIT;
    if (!ChooseColorW(&cc)) return;
    ChangeSettings([&](auto& s) {
        s.backgroundColor = Rgb{GetRValue(cc.rgbResult) / 255.0f, GetGValue(cc.rgbResult) / 255.0f,
                                GetBValue(cc.rgbResult) / 255.0f};
    });
}

void App::ChooseImage() {
    wchar_t path[MAX_PATH] = {};
    OPENFILENAMEW ofn{sizeof(ofn)};
    ofn.hwndOwner = hwnd_;
    ofn.lpstrFilter = L"Images\0*.jpg;*.jpeg;*.png;*.bmp;*.gif;*.tif;*.tiff;*.heic;*.webp\0All files\0*.*\0";
    ofn.lpstrFile = path;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return;
    ChangeSettings([&](auto& s) {
        s.backgroundImagePath = path;
        s.background = BackgroundKind::Image;
    });
}

void App::SelectRegionOnDisplay() {
    if (screenSourceIndex_ < 0) return;
    const auto& source = screenSources_[screenSourceIndex_];
    if (source.id.kind != ScreenSourceId::Kind::Display) return;
    if (auto rect = SelectRegion(hwnd_, source.monitorRect)) {
        screenRegion_ = rect;
        UpdateScreenCapture();
        Layout();
    }
}

void App::Apply(LayoutPreset preset) {
    ChangeSettings([&](auto& s) {
        s.personScale = PresetScale(preset);
        s.personCenter = PresetCenter(preset);
    });
}

void App::Move(double dx, double dy) {
    ChangeSettings([&](auto& s) {
        s.personCenter.x = std::clamp(s.personCenter.x + dx, -0.2, 1.2);
        s.personCenter.y = std::clamp(s.personCenter.y + dy, -0.2, 1.2);
    });
}

void App::Zoom(double factor) {
    ChangeSettings([&](auto& s) { s.personScale = std::clamp(s.personScale * factor, 0.12, 1.6); });
}

// =============================================================================================
// Notification area (keeps the virtual camera fed and adjustable when the window is closed)
// =============================================================================================

void App::AddTrayIcon() {
    NOTIFYICONDATAW nid{sizeof(nid)};
    nid.hWnd = hwnd_;
    nid.uID = 1;
    nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP;
    nid.uCallbackMessage = WM_APP_TRAY;
    nid.hIcon = icon_;
    wcscpy_s(nid.szTip, L"StageCam");
    Shell_NotifyIconW(NIM_ADD, &nid);
    nid.uVersion = NOTIFYICON_VERSION_4;
    Shell_NotifyIconW(NIM_SETVERSION, &nid);
}

void App::ShowTrayMenu() {
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING | MF_DISABLED, 0,
                cameraInUse_ ? L"StageCam is live" : installed_ ? L"StageCam camera not in use" : L"Virtual camera not installed");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    HMENU background = CreatePopupMenu();
    for (int i = 0; i < 5; ++i) {
        AppendMenuW(background, MF_STRING | (settings_.background == kAllBackgrounds[i] ? MF_CHECKED : 0),
                    IDM_BACKGROUND_FIRST + i, ::Label(kAllBackgrounds[i]));
    }
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(background), L"Background");

    HMENU position = CreatePopupMenu();
    for (int i = 0; i < 5; ++i) AppendMenuW(position, MF_STRING, IDM_PRESET_FIRST + i, ::Label(kAllPresets[i]));
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(position), L"Position");

    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, IDM_OPEN, L"Open StageCam");
    AppendMenuW(menu, MF_STRING, IDM_QUIT, L"Quit StageCam");
    SetMenuDefaultItem(menu, IDM_OPEN, FALSE);

    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd_);  // so the menu closes when you click elsewhere
    TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, hwnd_, nullptr);
    PostMessageW(hwnd_, WM_NULL, 0, 0);
    DestroyMenu(menu);
}

void App::ShowWindowFromTray() {
    ShowWindow(hwnd_, IsIconic(hwnd_) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(hwnd_);
}

// =============================================================================================
// Window procedure
// =============================================================================================

LRESULT CALLBACK App::WndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        auto* self = static_cast<App*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
        self->hwnd_ = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    auto* self = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    return self ? self->HandleMessage(message, wParam, lParam) : DefWindowProcW(hwnd, message, wParam, lParam);
}

LRESULT App::HandleMessage(UINT message, WPARAM wParam, LPARAM lParam) {
    static const UINT taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    if (message == taskbarCreated) {  // Explorer restarted: put the icon back
        AddTrayIcon();
        return 0;
    }

    switch (message) {
    case WM_CREATE: {
        dpi_ = GetDpiForWindow(hwnd_);
        preview_.Create(hwnd_, instance_);
        preview_.onDrag = [this](double dx, double dy) { Move(dx, dy); };
        preview_.onZoom = [this](double f) { Zoom(f); };
        preview_.onReset = [this] { Apply(LayoutPreset::Full); };
        CreateControls();
        return 0;
    }
    case WM_SIZE:
        Layout();
        return 0;
    case WM_GETMINMAXINFO: {
        auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
        info->ptMinTrackSize = POINT{S(980), S(640)};
        return 0;
    }
    case WM_DPICHANGED: {
        dpi_ = HIWORD(wParam);
        const RECT* r = reinterpret_cast<RECT*>(lParam);
        UpdateFonts();
        SetWindowPos(hwnd_, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        Layout();
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd_, &ps);
        PaintStatus(dc);
        // Divider between the preview and the controls.
        RECT client;
        GetClientRect(hwnd_, &client);
        RECT divider{client.right - S(kPanelWidth), 0, client.right - S(kPanelWidth) + 1, client.bottom};
        FillRect(dc, &divider, GetSysColorBrush(COLOR_3DLIGHT));
        EndPaint(hwnd_, &ps);
        return 0;
    }
    case WM_CTLCOLORSTATIC: {
        HDC dc = reinterpret_cast<HDC>(wParam);
        HWND control = reinterpret_cast<HWND>(lParam);
        if (control == swatch_ && swatchBrush_) return reinterpret_cast<LRESULT>(swatchBrush_);
        SetBkMode(dc, TRANSPARENT);
        if (control == txtScreenError_ || control == txtSegError_) SetTextColor(dc, RGB(200, 40, 40));
        else if (control == txtImage_ || control == txtRegion_) SetTextColor(dc, GetSysColor(COLOR_GRAYTEXT));
        else SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
        return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
    }
    case WM_COMMAND:
        OnCommand(LOWORD(wParam), HIWORD(wParam), reinterpret_cast<HWND>(lParam));
        return 0;
    case WM_HSCROLL:
        if (lParam) OnSlider(reinterpret_cast<HWND>(lParam));
        return 0;
    case WM_TIMER:
        if (wParam == kPollTimer) UpdateVirtualCameraStatus();
        if (wParam == kSaveTimer) {
            KillTimer(hwnd_, kSaveTimer);
            settings_.Save();
            settingsDirty_ = false;
        }
        return 0;

    case WM_APP_PREVIEW: {
        static PreviewFrame frame;
        if (pipeline_->TakePreview(frame)) preview_.SetFrame(frame);
        return 0;
    }
    case WM_APP_STATS:
        outputFps_ = static_cast<double>(wParam) / 10.0;
        InvalidateRect(hwnd_, &statusRect_, TRUE);
        return 0;
    case WM_APP_CAMERA_ERROR: {
        std::unique_ptr<std::wstring> error(reinterpret_cast<std::wstring*>(lParam));
        cameraError_ = *error;
        preview_.SetMessage(cameraError_);
        if (wParam == 1) preview_.ClearFrame();  // the last frame is stale for good
        return 0;
    }
    case WM_APP_SCREEN_ERROR: {
        std::unique_ptr<std::wstring> error(reinterpret_cast<std::wstring*>(lParam));
        screenError_ = *error;
        Layout();
        return 0;
    }
    case VirtualCameraInstaller::kDoneMessage:
        installing_ = false;
        installerMessage_ = VirtualCameraInstaller::Describe(static_cast<HRESULT>(wParam), lParam != 0);
        UpdateVirtualCameraStatus();
        return 0;

    case WM_APP_TRAY:
        switch (LOWORD(lParam)) {
        case WM_LBUTTONUP:
        case NIN_SELECT:
        case NIN_KEYSELECT: ShowWindowFromTray(); break;
        case WM_CONTEXTMENU: ShowTrayMenu(); break;
        }
        return 0;
    case WM_APP_SHOW:
        ShowWindowFromTray();
        return 0;

    case WM_CLOSE:
        // Keep running in the notification area so the camera stays live.
        ShowWindow(hwnd_, SW_HIDE);
        if (!trayHintShown_) {
            trayHintShown_ = true;
            NOTIFYICONDATAW nid{sizeof(nid)};
            nid.hWnd = hwnd_;
            nid.uID = 1;
            nid.uFlags = NIF_INFO;
            wcscpy_s(nid.szInfoTitle, L"StageCam is still running");
            wcscpy_s(nid.szInfo, L"Your camera stays live. Right-click the StageCam icon to change it or quit.");
            nid.dwInfoFlags = NIIF_NONE;
            Shell_NotifyIconW(NIM_MODIFY, &nid);
        }
        return 0;
    case WM_DESTROY: {
        KillTimer(hwnd_, kPollTimer);
        NOTIFYICONDATAW nid{sizeof(nid)};
        nid.hWnd = hwnd_;
        nid.uID = 1;
        Shell_NotifyIconW(NIM_DELETE, &nid);
        PostQuitMessage(0);
        return 0;
    }
    }
    return DefWindowProcW(hwnd_, message, wParam, lParam);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR commandLine, int show) {
    // Elevated helper mode: install or remove the virtual camera, then exit.
    const std::wstring args = commandLine ? commandLine : L"";
    if (args.find(L"--install") != std::wstring::npos) return VirtualCameraInstaller::RunElevated(L"--install");
    if (args.find(L"--uninstall") != std::wstring::npos) return VirtualCameraInstaller::RunElevated(L"--uninstall");

    // One StageCam at a time: a second launch just shows the first one's window.
    HANDLE mutex = CreateMutexW(nullptr, FALSE, kInstanceMutex);
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (HWND existing = FindWindowW(kWindowClass, nullptr)) PostMessageW(existing, WM_APP_SHOW, 0, 0);
        return 0;
    }

    winrt::init_apartment(winrt::apartment_type::single_threaded);
    MFStartup(MF_VERSION);
    int result = 0;
    {
        App app;
        result = app.Run(instance, show);
    }
    MFShutdown();
    if (mutex) CloseHandle(mutex);
    return result;
}
