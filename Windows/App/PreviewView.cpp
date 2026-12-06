#include "PreviewView.h"

#include <windowsx.h>

#include <algorithm>

#include "../Shared/StageCamShared.h"

using Microsoft::WRL::ComPtr;

namespace {
constexpr wchar_t kClassName[] = L"StageCamPreview";
}

void PreviewView::Register(HINSTANCE instance) {
    WNDCLASSEXW wc{sizeof(wc)};
    wc.style = CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_SIZEALL);
    wc.lpszClassName = kClassName;
    RegisterClassExW(&wc);
}

HWND PreviewView::Create(HWND parent, HINSTANCE instance) {
    D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory_.GetAddressOf());
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                        reinterpret_cast<IUnknown**>(dwrite_.GetAddressOf()));
    if (dwrite_) {
        dwrite_->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                  DWRITE_FONT_STRETCH_NORMAL, 14.0f, L"", &textFormat_);
        if (textFormat_) {
            textFormat_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            textFormat_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
    }
    hwnd_ = CreateWindowExW(0, kClassName, L"", WS_CHILD | WS_VISIBLE, 0, 0, 10, 10, parent, nullptr, instance, this);
    return hwnd_;
}

void PreviewView::SetFrame(const PreviewFrame& frame) {
    if (!EnsureTarget() || frame.pixels.empty()) return;
    if (bitmap_) {
        const auto size = bitmap_->GetPixelSize();
        if (size.width != static_cast<UINT32>(frame.width) || size.height != static_cast<UINT32>(frame.height)) {
            bitmap_.Reset();
        }
    }
    if (!bitmap_) {
        const auto props = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
        if (FAILED(target_->CreateBitmap(D2D1::SizeU(frame.width, frame.height), props, &bitmap_))) return;
    }
    bitmap_->CopyFromMemory(nullptr, frame.pixels.data(), frame.width * 4);
    hasFrame_ = true;
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void PreviewView::SetMessage(const std::wstring& message) {
    if (message == message_) return;
    message_ = message;
    if (!hasFrame_) InvalidateRect(hwnd_, nullptr, FALSE);
}

bool PreviewView::EnsureTarget() {
    if (target_) return true;
    if (!factory_ || !hwnd_) return false;
    RECT rc;
    GetClientRect(hwnd_, &rc);
    const UINT dpi = GetDpiForWindow(hwnd_);
    auto props = D2D1::RenderTargetProperties();
    props.dpiX = props.dpiY = static_cast<float>(dpi);
    if (FAILED(factory_->CreateHwndRenderTarget(
            props, D2D1::HwndRenderTargetProperties(hwnd_, D2D1::SizeU(rc.right, rc.bottom)), &target_))) {
        return false;
    }
    bitmap_.Reset();
    hasFrame_ = false;
    return true;
}

// The area actually covered by the 16:9 video inside the view.
D2D1_RECT_F PreviewView::VideoRect() const {
    const auto size = target_->GetSize();
    const float aspect = static_cast<float>(StageCam::kWidth) / StageCam::kHeight;
    if (size.width / (std::max)(size.height, 1.0f) > aspect) {
        const float w = size.height * aspect;
        return D2D1::RectF((size.width - w) / 2, 0, (size.width + w) / 2, size.height);
    }
    const float h = size.width / aspect;
    return D2D1::RectF(0, (size.height - h) / 2, size.width, (size.height + h) / 2);
}

void PreviewView::Paint() {
    PAINTSTRUCT ps;
    BeginPaint(hwnd_, &ps);
    if (EnsureTarget()) {
        target_->BeginDraw();
        const COLORREF window = GetSysColor(COLOR_WINDOW);  // 0x00BBGGRR
        target_->Clear(D2D1::ColorF(GetRValue(window) / 255.0f, GetGValue(window) / 255.0f, GetBValue(window) / 255.0f));

        const auto video = VideoRect();
        ComPtr<ID2D1SolidColorBrush> black;
        target_->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 1), &black);
        ComPtr<ID2D1RoundedRectangleGeometry> clip;
        factory_->CreateRoundedRectangleGeometry(D2D1::RoundedRect(video, 10, 10), &clip);
        if (clip) {
            target_->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), clip.Get()), nullptr);
        }
        target_->FillRectangle(video, black.Get());
        if (hasFrame_ && bitmap_) {
            target_->DrawBitmap(bitmap_.Get(), video, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        } else if (textFormat_) {
            ComPtr<ID2D1SolidColorBrush> grey;
            target_->CreateSolidColorBrush(D2D1::ColorF(0.7f, 0.7f, 0.72f, 1), &grey);
            const auto inset = D2D1::RectF(video.left + 24, video.top, video.right - 24, video.bottom);
            target_->DrawText(message_.c_str(), static_cast<UINT32>(message_.size()), textFormat_.Get(), inset,
                               grey.Get());
        }
        if (clip) target_->PopLayer();

        if (target_->EndDraw() == D2DERR_RECREATE_TARGET) {
            target_.Reset();
            bitmap_.Reset();
            hasFrame_ = false;
        }
    }
    EndPaint(hwnd_, &ps);
}

LRESULT CALLBACK PreviewView::WndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        auto* self = static_cast<PreviewView*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
        self->hwnd_ = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    auto* self = reinterpret_cast<PreviewView*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    return self ? self->HandleMessage(message, wParam, lParam) : DefWindowProcW(hwnd, message, wParam, lParam);
}

LRESULT PreviewView::HandleMessage(UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        Paint();
        return 0;
    case WM_SIZE:
        if (target_) target_->Resize(D2D1::SizeU(LOWORD(lParam), HIWORD(lParam)));
        InvalidateRect(hwnd_, nullptr, FALSE);
        return 0;
    case WM_DPICHANGED_AFTERPARENT:
        target_.Reset();  // recreated at the new DPI
        bitmap_.Reset();
        hasFrame_ = false;
        InvalidateRect(hwnd_, nullptr, FALSE);
        return 0;
    case WM_LBUTTONDBLCLK:
        if (onReset) onReset();
        return 0;
    case WM_LBUTTONDOWN:
        dragging_ = true;
        last_ = POINT{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        SetCapture(hwnd_);
        return 0;
    case WM_MOUSEMOVE:
        if (dragging_ && target_) {
            const POINT p{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            const auto video = VideoRect();  // DIPs
            const float scale = GetDpiForWindow(hwnd_) / 96.0f;
            const float w = (video.right - video.left) * scale, h = (video.bottom - video.top) * scale;
            if (w > 0 && h > 0 && onDrag) onDrag((p.x - last_.x) / w, (p.y - last_.y) / h);
            last_ = p;
        }
        return 0;
    case WM_LBUTTONUP:
    case WM_CAPTURECHANGED:
        if (dragging_) {
            dragging_ = false;
            if (message == WM_LBUTTONUP) ReleaseCapture();
        }
        return 0;
    case WM_MOUSEWHEEL: {
        // Touchpad pinch arrives as Ctrl+wheel; both resize. 120 = one notch ≈ 5%.
        const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        if (onZoom) onZoom(1.0 + delta / 120.0 * 0.05);
        return 0;
    }
    case WM_MOUSEACTIVATE:
        SetFocus(hwnd_);  // so wheel messages come here
        return MA_ACTIVATE;
    }
    return DefWindowProcW(hwnd_, message, wParam, lParam);
}
