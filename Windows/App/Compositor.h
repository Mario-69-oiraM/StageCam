#pragma once

#include <d2d1_1.h>
#include <d3d11.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <cstdint>
#include <functional>
#include <string>

#include "CameraCapture.h"
#include "Settings.h"

// Builds each output frame: background (blur / colour / image / screen) plus your video placed,
// scaled and shaped as the settings say. Renders on the GPU with Direct2D effects into a 1920×1080
// bitmap, then reads it back for the virtual camera and the preview.
class Compositor {
public:
    Compositor();

    bool IsReady() const { return dc_ != nullptr && !lost_; }
    // The GPU was reset (driver update, removal). The device is never swapped at run time, because screen
    // capture shares it, so StageCam has to be restarted.
    bool IsLost() const { return lost_; }
    ID3D11Device* Device() const { return device_.Get(); }
    ID3D11DeviceContext* Context() const { return context_.Get(); }

    struct Inputs {
        CameraFrame camera;
        const uint8_t* mask = nullptr;  // 8-bit, 255 = person
        int maskWidth = 0, maskHeight = 0;
        ID3D11Texture2D* screen = nullptr;  // BGRA, created on Device()
    };

    // Composites one frame and calls `consume` with the finished 32-bit BGRA output (top-down).
    bool Compose(const Inputs& in, const CompositionSettings& s,
                 const std::function<void(const uint8_t* bgra, int pitch)>& consume);

private:
    bool CreateDevice();
    void DrawBackground(const Inputs& in, const CompositionSettings& s, float camW, float camH);
    void DrawPerson(const Inputs& in, const CompositionSettings& s, float camW, float camH);
    ID2D1Bitmap1* ImageBitmap(const std::wstring& path);
    ID2D1Bitmap1* ScreenBitmap(ID3D11Texture2D* texture);
    bool UploadCamera(const CameraFrame& frame);
    bool UploadMask(const uint8_t* mask, int w, int h);

    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    Microsoft::WRL::ComPtr<ID2D1Factory1> factory_;
    Microsoft::WRL::ComPtr<ID2D1Device> d2dDevice_;
    Microsoft::WRL::ComPtr<ID2D1DeviceContext> dc_;
    Microsoft::WRL::ComPtr<IWICImagingFactory> wic_;

    Microsoft::WRL::ComPtr<ID2D1Bitmap1> target_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> readback_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> camera_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> mask_;

    // Background blur: camera → ¼ scale → clamp edges → blur → crop.
    Microsoft::WRL::ComPtr<ID2D1Effect> bgScale_, bgBorder_, bgBlur_, bgCrop_;
    // Cut-out: mask → scale to camera size → clamp → soften → crop → alpha-mask the camera.
    Microsoft::WRL::ComPtr<ID2D1Effect> maskScale_, maskBorder_, maskBlur_, maskCrop_, alphaMask_;

    std::wstring imagePath_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> image_;
    ID3D11Texture2D* screenTexture_ = nullptr;  // identity only, for the cache below
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> screen_;
    bool lost_ = false;
};
