#include "ScreenCapture.h"

#include <dwmapi.h>
#include <dxgi.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Security.Authorization.AppCapabilityAccess.h>

#include <algorithm>

using Microsoft::WRL::ComPtr;
namespace wgc = winrt::Windows::Graphics::Capture;
namespace wgd = winrt::Windows::Graphics::DirectX;

namespace {

std::wstring ProcessName(HWND window) {
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    std::wstring name = L"App";
    if (HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
        wchar_t path[MAX_PATH];
        DWORD size = MAX_PATH;
        if (QueryFullProcessImageNameW(process, 0, path, &size)) {
            std::wstring p(path, size);
            p = p.substr(p.find_last_of(L"\\/") + 1);
            if (p.size() > 4 && _wcsicmp(p.c_str() + p.size() - 4, L".exe") == 0) p.resize(p.size() - 4);
            if (!p.empty()) name = p;
        }
        CloseHandle(process);
    }
    return name;
}

bool IsCapturableWindow(HWND window, HWND exclude) {
    if (window == exclude || !IsWindowVisible(window) || IsIconic(window)) return false;
    if (GetWindow(window, GW_OWNER) != nullptr) return false;
    const LONG_PTR exStyle = GetWindowLongPtrW(window, GWL_EXSTYLE);
    if (exStyle & WS_EX_TOOLWINDOW) return false;
    DWORD cloaked = 0;
    DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
    if (cloaked) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (pid == GetCurrentProcessId()) return false;
    RECT r{};
    GetWindowRect(window, &r);
    if (r.right - r.left <= 120 || r.bottom - r.top <= 80) return false;
    return GetWindowTextLengthW(window) > 0;
}

}  // namespace

ScreenCapture::~ScreenCapture() { Stop(); }

std::vector<ScreenSourceInfo> ScreenCapture::LoadSources(HWND excludeWindow) {
    std::vector<ScreenSourceInfo> displays;
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR monitor, HDC, LPRECT, LPARAM param) -> BOOL {
        auto& list = *reinterpret_cast<std::vector<ScreenSourceInfo>*>(param);
        MONITORINFO info{sizeof(info)};
        GetMonitorInfoW(monitor, &info);
        const RECT r = info.rcMonitor;
        ScreenSourceInfo s;
        s.id.kind = ScreenSourceId::Kind::Display;
        s.id.monitor = monitor;
        s.monitorRect = r;
        s.name = L"Display " + std::to_wstring(list.size() + 1) + L"  (" + std::to_wstring(r.right - r.left) +
                 L"×" + std::to_wstring(r.bottom - r.top) + L")";
        if (info.dwFlags & MONITORINFOF_PRIMARY) s.name += L"  – main";
        list.push_back(std::move(s));
        return TRUE;
    }, reinterpret_cast<LPARAM>(&displays));

    struct WindowSearch {
        HWND exclude;
        std::vector<ScreenSourceInfo> list;
    } search{excludeWindow, {}};
    EnumWindows([](HWND window, LPARAM param) -> BOOL {
        auto& s = *reinterpret_cast<WindowSearch*>(param);
        if (!IsCapturableWindow(window, s.exclude)) return TRUE;
        wchar_t title[256];
        GetWindowTextW(window, title, ARRAYSIZE(title));
        ScreenSourceInfo info;
        info.id.kind = ScreenSourceId::Kind::Window;
        info.id.window = window;
        info.name = ProcessName(window) + L" — " + title;
        s.list.push_back(std::move(info));
        return TRUE;
    }, reinterpret_cast<LPARAM>(&search));
    std::stable_sort(search.list.begin(), search.list.end(), [](const auto& a, const auto& b) {
        return _wcsicmp(a.name.c_str(), b.name.c_str()) < 0;
    });

    displays.insert(displays.end(), search.list.begin(), search.list.end());
    return displays;
}

void ScreenCapture::RequestBorderlessAccess() {
    try {
        // Fire and forget: IsBorderRequired(false) works once this has been granted.
        wgc::GraphicsCaptureAccess::RequestAccessAsync(wgc::GraphicsCaptureAccessKind::Borderless);
    } catch (...) {
        // Not available before Windows 11.
    }
}

void ScreenCapture::Start(ID3D11Device* device, const ScreenSourceId& source, std::optional<RECT> region) {
    Stop();
    try {
        ComPtr<IDXGIDevice> dxgi;
        winrt::check_hresult(device->QueryInterface(IID_PPV_ARGS(&dxgi)));
        winrt::com_ptr<::IInspectable> inspectable;
        winrt::check_hresult(CreateDirect3D11DeviceFromDXGIDevice(dxgi.Get(), inspectable.put()));
        auto winrtDevice = inspectable.as<wgd::Direct3D11::IDirect3DDevice>();

        auto interop = winrt::get_activation_factory<wgc::GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
        wgc::GraphicsCaptureItem item{nullptr};
        if (source.kind == ScreenSourceId::Kind::Display) {
            winrt::check_hresult(interop->CreateForMonitor(source.monitor, winrt::guid_of<wgc::GraphicsCaptureItem>(),
                                                           winrt::put_abi(item)));
        } else {
            if (!IsWindow(source.window)) throw winrt::hresult_error(E_INVALIDARG);
            winrt::check_hresult(interop->CreateForWindow(source.window, winrt::guid_of<wgc::GraphicsCaptureItem>(),
                                                          winrt::put_abi(item)));
        }

        const auto size = item.Size();
        auto pool = wgc::Direct3D11CaptureFramePool::CreateFreeThreaded(
            winrtDevice, wgd::DirectXPixelFormat::B8G8R8A8UIntNormalized, 2, size);
        auto session = pool.CreateCaptureSession(item);
        try {
            session.IsBorderRequired(false);  // Windows 11; otherwise a yellow border is drawn
        } catch (...) {
        }
        try {
            session.IsCursorCaptureEnabled(true);
        } catch (...) {
        }

        {
            std::lock_guard guard(lock_);
            device_ = device;
            winrtDevice_ = winrtDevice;
            item_ = item;
            pool_ = pool;
            session_ = session;
            poolSize_ = size;
            region_ = source.kind == ScreenSourceId::Kind::Display ? region : std::nullopt;
            active_ = true;
        }

        pool.FrameArrived([this](const wgc::Direct3D11CaptureFramePool& sender, const auto&) { OnFrameArrived(sender); });
        item.Closed([this](const auto&, const auto&) {
            if (onError) onError(L"That screen or window is no longer available.");
        });
        session.StartCapture();
    } catch (const winrt::hresult_error& e) {
        Stop();
        if (onError) {
            onError(e.code() == E_INVALIDARG ? L"That screen or window is no longer available."
                                             : L"Couldn't capture the screen: " + std::wstring(e.message()));
        }
    }
}

void ScreenCapture::Stop() {
    wgc::GraphicsCaptureSession session{nullptr};
    wgc::Direct3D11CaptureFramePool pool{nullptr};
    wgc::Direct3D11CaptureFrame pending{nullptr};
    {
        std::lock_guard guard(lock_);
        active_ = false;
        session = std::move(session_);
        pool = std::move(pool_);
        pending = std::move(pending_);
        session_ = nullptr;
        pool_ = nullptr;
        pending_ = nullptr;
        item_ = nullptr;
        winrtDevice_ = nullptr;
        texture_.Reset();
        device_.Reset();
    }
    // Closed outside the lock: a FrameArrived callback in flight may be waiting for it.
    if (session) session.Close();
    if (pool) pool.Close();
    if (pending) pending.Close();
}

void ScreenCapture::OnFrameArrived(const wgc::Direct3D11CaptureFramePool& pool) {
    auto frame = pool.TryGetNextFrame();
    if (!frame) return;
    std::lock_guard guard(lock_);
    if (!active_) {
        frame.Close();
        return;
    }
    if (pending_) pending_.Close();
    pending_ = frame;

    // The window (or display mode) changed size: resize the pool so frames aren't cropped.
    const auto size = frame.ContentSize();
    if (size.Width != poolSize_.Width || size.Height != poolSize_.Height) {
        poolSize_ = size;
        pool.Recreate(winrtDevice_, wgd::DirectXPixelFormat::B8G8R8A8UIntNormalized, 2, size);
    }
}

ComPtr<ID3D11Texture2D> ScreenCapture::LatestTexture(ID3D11DeviceContext* context) {
    std::lock_guard guard(lock_);
    if (!active_) return nullptr;
    wgc::Direct3D11CaptureFrame frame = std::move(pending_);
    pending_ = nullptr;
    if (!frame) return texture_;

    try {
        auto access = frame.Surface().as<::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
        ComPtr<ID3D11Texture2D> source;
        winrt::check_hresult(access->GetInterface(IID_PPV_ARGS(&source)));
        D3D11_TEXTURE2D_DESC desc{};
        source->GetDesc(&desc);

        const auto content = frame.ContentSize();
        const LONG cw = (std::min)(static_cast<LONG>(content.Width), static_cast<LONG>(desc.Width));
        const LONG ch = (std::min)(static_cast<LONG>(content.Height), static_cast<LONG>(desc.Height));
        D3D11_BOX box{0, 0, 0, static_cast<UINT>(cw), static_cast<UINT>(ch), 1};
        if (region_) {
            const LONG left = std::clamp(region_->left, 0L, cw), top = std::clamp(region_->top, 0L, ch);
            const LONG right = std::clamp(region_->right, left, cw), bottom = std::clamp(region_->bottom, top, ch);
            if (right - left >= 10 && bottom - top >= 10) {
                box = {static_cast<UINT>(left), static_cast<UINT>(top), 0, static_cast<UINT>(right),
                       static_cast<UINT>(bottom), 1};
            }
        }
        const UINT w = box.right - box.left, h = box.bottom - box.top;
        if (w >= 2 && h >= 2) {
            D3D11_TEXTURE2D_DESC current{};
            if (texture_) texture_->GetDesc(&current);
            if (!texture_ || current.Width != w || current.Height != h) {
                D3D11_TEXTURE2D_DESC td{};
                td.Width = w;
                td.Height = h;
                td.MipLevels = 1;
                td.ArraySize = 1;
                td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
                td.SampleDesc.Count = 1;
                td.Usage = D3D11_USAGE_DEFAULT;
                td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                texture_.Reset();
                winrt::check_hresult(device_->CreateTexture2D(&td, nullptr, &texture_));
            }
            context->CopySubresourceRegion(texture_.Get(), 0, 0, 0, 0, source.Get(), 0, &box);
        }
    } catch (const winrt::hresult_error&) {
    }
    frame.Close();
    return texture_;
}
