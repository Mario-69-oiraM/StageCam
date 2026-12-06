#include "RegionSelector.h"

#include <windowsx.h>

#include <algorithm>
#include <string>

namespace {

// Pixels painted in this colour become fully transparent (and click-through) — the selection hole.
constexpr COLORREF kHoleColor = RGB(255, 0, 255);
constexpr wchar_t kClassName[] = L"StageCamRegionSelector";

struct State {
    RECT monitor{};
    bool dragging = false;
    POINT start{}, current{};
    bool done = false;
    std::optional<RECT> result;
};

RECT Selection(const State& s) {
    return RECT{(std::min)(s.start.x, s.current.x), (std::min)(s.start.y, s.current.y),
                (std::max)(s.start.x, s.current.x), (std::max)(s.start.y, s.current.y)};
}

void Paint(HWND window, State& s) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(window, &ps);
    RECT client;
    GetClientRect(window, &client);

    // Double-buffered to avoid flicker while dragging.
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bitmap = CreateCompatibleBitmap(dc, client.right, client.bottom);
    HGDIOBJ oldBitmap = SelectObject(mem, bitmap);

    HBRUSH dim = CreateSolidBrush(RGB(0, 0, 0));
    FillRect(mem, &client, dim);
    DeleteObject(dim);
    SetBkMode(mem, TRANSPARENT);
    SetTextColor(mem, RGB(255, 255, 255));

    const UINT dpi = GetDpiForWindow(window);
    auto font = [&](int pt, int weight) {
        return CreateFontW(-MulDiv(pt, dpi, 72), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                           OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    };

    if (s.dragging) {
        RECT sel = Selection(s);
        HBRUSH hole = CreateSolidBrush(kHoleColor);
        FillRect(mem, &sel, hole);
        DeleteObject(hole);

        HPEN pen = CreatePen(PS_SOLID, 2, RGB(255, 255, 255));
        HGDIOBJ oldPen = SelectObject(mem, pen);
        HGDIOBJ oldBrush = SelectObject(mem, GetStockObject(NULL_BRUSH));
        Rectangle(mem, sel.left - 2, sel.top - 2, sel.right + 2, sel.bottom + 2);
        SelectObject(mem, oldBrush);
        SelectObject(mem, oldPen);
        DeleteObject(pen);

        HFONT f = font(10, FW_SEMIBOLD);
        HGDIOBJ oldFont = SelectObject(mem, f);
        const std::wstring label = std::to_wstring(sel.right - sel.left) + L" × " + std::to_wstring(sel.bottom - sel.top);
        TextOutW(mem, sel.left + 4, (std::max)(0L, sel.top - MulDiv(22, dpi, 96)), label.c_str(),
                 static_cast<int>(label.size()));
        SelectObject(mem, oldFont);
        DeleteObject(f);
    } else {
        HFONT f = font(18, FW_SEMIBOLD);
        HGDIOBJ oldFont = SelectObject(mem, f);
        DrawTextW(mem, L"Drag to select the area to share.  Esc to cancel.", -1, &client,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(mem, oldFont);
        DeleteObject(f);
    }

    BitBlt(dc, 0, 0, client.right, client.bottom, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBitmap);
    DeleteObject(bitmap);
    DeleteDC(mem);
    EndPaint(window, &ps);
}

LRESULT CALLBACK WndProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* s = reinterpret_cast<State*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    switch (message) {
    case WM_NCCREATE:
        SetWindowLongPtrW(window, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams));
        break;
    case WM_SETCURSOR:
        SetCursor(LoadCursorW(nullptr, IDC_CROSS));
        return TRUE;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        if (s) Paint(window, *s);
        return 0;
    case WM_LBUTTONDOWN:
        s->dragging = true;
        s->start = s->current = POINT{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        SetCapture(window);
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    case WM_MOUSEMOVE:
        if (s->dragging) {
            s->current = POINT{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            InvalidateRect(window, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONUP:
        if (s->dragging) {
            ReleaseCapture();
            s->current = POINT{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            const RECT sel = Selection(*s);
            const int minSize = MulDiv(20, GetDpiForWindow(window), 96);
            if (sel.right - sel.left >= minSize && sel.bottom - sel.top >= minSize) {
                s->result = sel;  // client coordinates == display-relative pixels
                s->done = true;
            } else {
                s->dragging = false;
                InvalidateRect(window, nullptr, FALSE);
            }
        }
        return 0;
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) s->done = true;
        return 0;
    case WM_RBUTTONUP:
        s->done = true;
        return 0;
    case WM_KILLFOCUS:
        if (s && !s->dragging) s->done = true;  // clicked away (e.g. Alt+Tab)
        return 0;
    case WM_CLOSE:
        if (s) s->done = true;
        return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

}  // namespace

std::optional<RECT> SelectRegion(HWND owner, const RECT& monitorRect) {
    static bool registered = false;
    HINSTANCE instance = GetModuleHandleW(nullptr);
    if (!registered) {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.lpfnWndProc = WndProc;
        wc.hInstance = instance;
        wc.lpszClassName = kClassName;
        wc.hCursor = LoadCursorW(nullptr, IDC_CROSS);
        RegisterClassExW(&wc);
        registered = true;
    }

    State state;
    state.monitor = monitorRect;
    HWND window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TOOLWINDOW, kClassName, L"Select region",
                                  WS_POPUP, monitorRect.left, monitorRect.top, monitorRect.right - monitorRect.left,
                                  monitorRect.bottom - monitorRect.top, owner, nullptr, instance, &state);
    if (!window) return std::nullopt;
    // 40% black over the screen, and the selection colour fully see-through.
    SetLayeredWindowAttributes(window, kHoleColor, 102, LWA_ALPHA | LWA_COLORKEY);
    ShowWindow(window, SW_SHOW);
    SetForegroundWindow(window);
    SetFocus(window);

    MSG msg{};
    BOOL got = 1;
    while (!state.done && (got = GetMessageW(&msg, nullptr, 0, 0)) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (got == 0) PostQuitMessage(static_cast<int>(msg.wParam));  // hand WM_QUIT back to the main loop
    DestroyWindow(window);
    return state.result;
}
