#pragma once

#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>

struct ScreenSourceId {
    enum class Kind { Display, Window } kind = Kind::Display;
    HMONITOR monitor = nullptr;
    HWND window = nullptr;
    bool operator==(const ScreenSourceId&) const = default;
};

struct ScreenSourceInfo {
    ScreenSourceId id;
    std::wstring name;
    RECT monitorRect{};  // displays only, virtual-screen pixels
};

// Captures a whole display, a region of a display, or a single window with Windows.Graphics.Capture.
// Only the most recent frame is kept; the compositor pulls it when it needs it.
class ScreenCapture {
public:
    ~ScreenCapture();

    static std::vector<ScreenSourceInfo> LoadSources(HWND excludeWindow);

    // Asks Windows (11+) to allow capture without the yellow border. Call once at startup; it's
    // asynchronous, and harmless where unsupported.
    static void RequestBorderlessAccess();

    // `device` must be the compositor's device. `region` is for displays only, in pixels relative to
    // the display's top-left corner.
    void Start(ID3D11Device* device, const ScreenSourceId& source, std::optional<RECT> region);
    void Stop();

    // Copies the newest frame, if there is one, into an internal texture and returns it. Call only from
    // the compositor's thread. Returns the last texture again when no new frame has arrived.
    Microsoft::WRL::ComPtr<ID3D11Texture2D> LatestTexture(ID3D11DeviceContext* context);

    std::function<void(const std::wstring&)> onError;

private:
    void OnFrameArrived(const winrt::Windows::Graphics::Capture::Direct3D11CaptureFramePool& pool);

    std::mutex lock_;
    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    winrt::Windows::Graphics::DirectX::Direct3D11::IDirect3DDevice winrtDevice_{nullptr};
    winrt::Windows::Graphics::Capture::GraphicsCaptureItem item_{nullptr};
    winrt::Windows::Graphics::Capture::Direct3D11CaptureFramePool pool_{nullptr};
    winrt::Windows::Graphics::Capture::GraphicsCaptureSession session_{nullptr};
    winrt::Windows::Graphics::Capture::Direct3D11CaptureFrame pending_{nullptr};  // newest, not yet copied
    winrt::Windows::Graphics::SizeInt32 poolSize_{};
    std::optional<RECT> region_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture_;  // our copy, read by the compositor
    bool active_ = false;
};
