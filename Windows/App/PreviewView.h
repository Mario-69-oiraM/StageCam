#pragma once

#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <functional>
#include <string>

#include "Pipeline.h"

// Shows the live output. Drag to move yourself, scroll (or pinch on a touchpad) to resize,
// double-click to reset.
class PreviewView {
public:
    static void Register(HINSTANCE instance);
    HWND Create(HWND parent, HINSTANCE instance);
    HWND Handle() const { return hwnd_; }

    void SetFrame(const PreviewFrame& frame);
    bool HasFrame() const { return hasFrame_; }
    void ClearFrame() {
        hasFrame_ = false;
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
    void SetMessage(const std::wstring& message);  // shown while there is no frame

    std::function<void(double dx, double dy)> onDrag;  // in fractions of the video size
    std::function<void(double factor)> onZoom;
    std::function<void()> onReset;

private:
    static LRESULT CALLBACK WndProc(HWND, UINT, WPARAM, LPARAM);
    LRESULT HandleMessage(UINT, WPARAM, LPARAM);
    void Paint();
    bool EnsureTarget();
    D2D1_RECT_F VideoRect() const;  // in DIPs

    HWND hwnd_ = nullptr;
    Microsoft::WRL::ComPtr<ID2D1Factory> factory_;
    Microsoft::WRL::ComPtr<IDWriteFactory> dwrite_;
    Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> target_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap> bitmap_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> textFormat_;
    bool hasFrame_ = false;
    std::wstring message_ = L"Starting camera…";
    bool dragging_ = false;
    POINT last_{};
    int wheelRemainder_ = 0;
};
