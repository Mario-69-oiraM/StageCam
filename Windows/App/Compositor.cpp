#include "Compositor.h"

#include <d2d1effects.h>
#include <d3d10.h>
#include <dxgi.h>

#include <algorithm>

#include "../Shared/StageCamShared.h"

using D2D1::Matrix3x2F;
using Microsoft::WRL::ComPtr;

namespace {

constexpr float kW = static_cast<float>(StageCam::kWidth);
constexpr float kH = static_cast<float>(StageCam::kHeight);

// Flips horizontally within an image `width` wide.
Matrix3x2F Mirror(float width) { return Matrix3x2F(-1, 0, 0, 1, width, 0); }

// Scales a w×h image to fill (or fit) the output, centred.
Matrix3x2F Fit(float w, float h, bool fill) {
    if (w <= 0 || h <= 0) return Matrix3x2F::Identity();
    const float k = fill ? (std::max)(kW / w, kH / h) : (std::min)(kW / w, kH / h);
    return Matrix3x2F::Scale(k, k) * Matrix3x2F::Translation((kW - w * k) / 2, (kH - h * k) / 2);
}

D2D1_COLOR_F Color(const Rgb& c) { return D2D1::ColorF(c.r, c.g, c.b, 1.0f); }

}  // namespace

Compositor::Compositor() { CreateDevice(); }

bool Compositor::CreateDevice() {
    dc_.Reset();
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
                                        D3D_FEATURE_LEVEL_10_0};
    const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels, ARRAYSIZE(levels),
                                   D3D11_SDK_VERSION, &device_, nullptr, &context_);
    if (FAILED(hr)) {
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, levels, ARRAYSIZE(levels),
                               D3D11_SDK_VERSION, &device_, nullptr, &context_);
    }
    if (FAILED(hr)) return false;

    // Screen capture runs on its own threads with the same device.
    ComPtr<ID3D10Multithread> multithread;
    if (SUCCEEDED(context_.As(&multithread))) multithread->SetMultithreadProtected(TRUE);

    ComPtr<IDXGIDevice> dxgi;
    D2D1_FACTORY_OPTIONS options{};
    if (FAILED(device_.As(&dxgi)) ||
        FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_MULTI_THREADED, __uuidof(ID2D1Factory1), &options,
                                 reinterpret_cast<void**>(factory_.ReleaseAndGetAddressOf()))) ||
        FAILED(factory_->CreateDevice(dxgi.Get(), &d2dDevice_))) {
        return false;
    }
    ComPtr<ID2D1DeviceContext> dc;
    if (FAILED(d2dDevice_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc))) return false;
    dc->SetUnitMode(D2D1_UNIT_MODE_PIXELS);

    const auto format = D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED);
    const auto size = D2D1::SizeU(StageCam::kWidth, StageCam::kHeight);
    if (FAILED(dc->CreateBitmap(size, nullptr, 0, D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET, format),
                                &target_)) ||
        FAILED(dc->CreateBitmap(size, nullptr, 0,
                                D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
                                                        format),
                                &readback_))) {
        return false;
    }

    auto make = [&](REFCLSID id, ComPtr<ID2D1Effect>& e) { return SUCCEEDED(dc->CreateEffect(id, &e)); };
    if (!make(CLSID_D2D1Scale, bgScale_) || !make(CLSID_D2D1Border, bgBorder_) ||
        !make(CLSID_D2D1GaussianBlur, bgBlur_) || !make(CLSID_D2D1Crop, bgCrop_) ||
        !make(CLSID_D2D1Scale, maskScale_) || !make(CLSID_D2D1Border, maskBorder_) ||
        !make(CLSID_D2D1GaussianBlur, maskBlur_) || !make(CLSID_D2D1Crop, maskCrop_) ||
        !make(CLSID_D2D1Composite, alphaMask_)) {
        return false;
    }

    bgBorder_->SetInputEffect(0, bgScale_.Get());
    bgBlur_->SetInputEffect(0, bgBorder_.Get());
    bgCrop_->SetInputEffect(0, bgBlur_.Get());
    bgBorder_->SetValue(D2D1_BORDER_PROP_EDGE_MODE_X, D2D1_BORDER_EDGE_MODE_CLAMP);
    bgBorder_->SetValue(D2D1_BORDER_PROP_EDGE_MODE_Y, D2D1_BORDER_EDGE_MODE_CLAMP);
    bgBlur_->SetValue(D2D1_GAUSSIANBLUR_PROP_OPTIMIZATION, D2D1_GAUSSIANBLUR_OPTIMIZATION_SPEED);
    bgBlur_->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD);

    maskBorder_->SetInputEffect(0, maskScale_.Get());
    maskBlur_->SetInputEffect(0, maskBorder_.Get());
    maskCrop_->SetInputEffect(0, maskBlur_.Get());
    // Composite in DESTINATION_IN mode keeps input 0 (the camera) where input 1 (the mask) is opaque.
    alphaMask_->SetValue(D2D1_COMPOSITE_PROP_MODE, D2D1_COMPOSITE_MODE_DESTINATION_IN);
    alphaMask_->SetInputEffect(1, maskCrop_.Get());
    maskBorder_->SetValue(D2D1_BORDER_PROP_EDGE_MODE_X, D2D1_BORDER_EDGE_MODE_CLAMP);
    maskBorder_->SetValue(D2D1_BORDER_PROP_EDGE_MODE_Y, D2D1_BORDER_EDGE_MODE_CLAMP);
    maskBlur_->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD);

    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic_));

    camera_.Reset();
    mask_.Reset();
    image_.Reset();
    imagePath_.clear();
    screen_.Reset();
    screenTexture_ = nullptr;
    dc_ = dc;
    return true;
}

bool Compositor::UploadCamera(const CameraFrame& f) {
    if (camera_) {
        const auto size = camera_->GetPixelSize();
        if (size.width != static_cast<UINT32>(f.width) || size.height != static_cast<UINT32>(f.height)) camera_.Reset();
    }
    if (!camera_) {
        const auto props = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_NONE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        if (FAILED(dc_->CreateBitmap(D2D1::SizeU(f.width, f.height), nullptr, 0, props, &camera_))) return false;
    }
    return SUCCEEDED(camera_->CopyFromMemory(nullptr, f.bgra, f.pitch));
}

bool Compositor::UploadMask(const uint8_t* mask, int w, int h) {
    if (mask_) {
        const auto size = mask_->GetPixelSize();
        if (size.width != static_cast<UINT32>(w) || size.height != static_cast<UINT32>(h)) mask_.Reset();
    }
    if (!mask_) {
        const auto props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
                                                   D2D1::PixelFormat(DXGI_FORMAT_A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        if (FAILED(dc_->CreateBitmap(D2D1::SizeU(w, h), nullptr, 0, props, &mask_))) return false;
    }
    return SUCCEEDED(mask_->CopyFromMemory(nullptr, mask, w));
}

bool Compositor::Compose(const Inputs& in, const CompositionSettings& s,
                         const std::function<void(const uint8_t*, int)>& consume) {
    if (!dc_ || lost_) return false;
    if (!UploadCamera(in.camera)) return false;
    const float camW = static_cast<float>(in.camera.width), camH = static_cast<float>(in.camera.height);

    dc_->SetTarget(target_.Get());
    dc_->BeginDraw();
    dc_->SetTransform(Matrix3x2F::Identity());
    DrawBackground(in, s, camW, camH);
    if (s.background != BackgroundKind::Original) DrawPerson(in, s, camW, camH);
    dc_->SetTransform(Matrix3x2F::Identity());
    HRESULT hr = dc_->EndDraw();
    dc_->SetTarget(nullptr);
    if (hr == D2DERR_RECREATE_TARGET) {
        lost_ = true;
        return false;
    }
    if (FAILED(hr)) return false;

    if (FAILED(readback_->CopyFromBitmap(nullptr, target_.Get(), nullptr))) return false;
    D2D1_MAPPED_RECT mapped{};
    if (FAILED(readback_->Map(D2D1_MAP_OPTIONS_READ, &mapped))) return false;
    consume(mapped.bits, static_cast<int>(mapped.pitch));
    readback_->Unmap();
    return true;
}

void Compositor::DrawBackground(const Inputs& in, const CompositionSettings& s, float camW, float camH) {
    const Matrix3x2F mirror = s.mirror ? Mirror(camW) : Matrix3x2F::Identity();
    switch (s.background) {
    case BackgroundKind::Original:
        dc_->Clear(D2D1::ColorF(0, 0, 0, 1));
        dc_->SetTransform(mirror * Fit(camW, camH, true));
        dc_->DrawBitmap(camera_.Get(), D2D1::RectF(0, 0, camW, camH), 1.0f, D2D1_INTERPOLATION_MODE_LINEAR);
        break;

    case BackgroundKind::Blur: {
        // Blur a quarter-size copy, which is much cheaper and looks the same.
        const float sw = camW * 0.25f, sh = camH * 0.25f;
        bgScale_->SetInput(0, camera_.Get());
        bgScale_->SetValue(D2D1_SCALE_PROP_SCALE, D2D1::Vector2F(0.25f, 0.25f));
        bgBlur_->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, (std::max)(0.5f, static_cast<float>(s.blurRadius) / 4));
        bgCrop_->SetValue(D2D1_CROP_PROP_RECT, D2D1::Vector4F(0, 0, sw, sh));
        dc_->Clear(D2D1::ColorF(0, 0, 0, 1));
        dc_->SetTransform((s.mirror ? Mirror(sw) : Matrix3x2F::Identity()) * Fit(sw, sh, true));
        dc_->DrawImage(bgCrop_.Get(), D2D1_INTERPOLATION_MODE_LINEAR);
        break;
    }

    case BackgroundKind::Color:
        dc_->Clear(Color(s.backgroundColor));
        break;

    case BackgroundKind::Image:
        dc_->Clear(Color(s.backgroundColor));
        if (auto* image = ImageBitmap(s.backgroundImagePath)) {
            const auto size = image->GetSize();
            dc_->SetTransform(Fit(size.width, size.height, true));
            dc_->DrawBitmap(image, D2D1::RectF(0, 0, size.width, size.height), 1.0f, D2D1_INTERPOLATION_MODE_LINEAR);
        }
        break;

    case BackgroundKind::Screen:
        dc_->Clear(D2D1::ColorF(0.05f, 0.05f, 0.06f, 1));
        if (auto* screen = ScreenBitmap(in.screen)) {
            const auto size = screen->GetSize();
            dc_->SetTransform(Fit(size.width, size.height, false));
            dc_->DrawBitmap(screen, D2D1::RectF(0, 0, size.width, size.height), 1.0f, D2D1_INTERPOLATION_MODE_LINEAR);
        }
        break;
    }
    dc_->SetTransform(Matrix3x2F::Identity());
}

void Compositor::DrawPerson(const Inputs& in, const CompositionSettings& s, float camW, float camH) {
    // Scales your video so its height is personScale × output height and centres it on personCenter.
    const float k = static_cast<float>(s.personScale) * kH / camH;
    const Matrix3x2F place = Matrix3x2F::Translation(-camW / 2, -camH / 2) * Matrix3x2F::Scale(k, k) *
                             Matrix3x2F::Translation(static_cast<float>(s.personCenter.x) * kW,
                                                     static_cast<float>(s.personCenter.y) * kH);
    const Matrix3x2F mirror = s.mirror ? Mirror(camW) : Matrix3x2F::Identity();
    dc_->SetTransform(mirror * place);

    switch (s.personStyle) {
    case PersonStyle::Cutout:
        if (in.mask && UploadMask(in.mask, in.maskWidth, in.maskHeight)) {
            maskScale_->SetInput(0, mask_.Get());
            maskScale_->SetValue(D2D1_SCALE_PROP_SCALE,
                                 D2D1::Vector2F(camW / in.maskWidth, camH / in.maskHeight));
            maskBlur_->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, static_cast<float>(s.edgeSoftness));
            maskCrop_->SetValue(D2D1_CROP_PROP_RECT, D2D1::Vector4F(0, 0, camW, camH));
            alphaMask_->SetInput(0, camera_.Get());
            dc_->DrawImage(alphaMask_.Get(), D2D1_INTERPOLATION_MODE_LINEAR);
        } else {
            // No mask (model unavailable): show the whole camera.
            dc_->DrawBitmap(camera_.Get(), D2D1::RectF(0, 0, camW, camH), 1.0f, D2D1_INTERPOLATION_MODE_LINEAR);
        }
        break;

    case PersonStyle::Box:
    case PersonStyle::Bubble: {
        ComPtr<ID2D1BitmapBrush1> brush;
        const auto props = D2D1::BitmapBrushProperties1(D2D1_EXTEND_MODE_CLAMP, D2D1_EXTEND_MODE_CLAMP,
                                                        D2D1_INTERPOLATION_MODE_LINEAR);
        if (FAILED(dc_->CreateBitmapBrush(camera_.Get(), props, &brush))) break;
        if (s.personStyle == PersonStyle::Box) {
            const float r = (std::min)(camW, camH) * 0.06f;
            dc_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(0, 0, camW, camH), r, r), brush.Get());
        } else {
            const float radius = (std::min)(camW, camH) / 2;
            dc_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(camW / 2, camH / 2), radius, radius), brush.Get());
        }
        break;
    }
    }
    dc_->SetTransform(Matrix3x2F::Identity());
}

ID2D1Bitmap1* Compositor::ImageBitmap(const std::wstring& path) {
    if (path.empty()) return nullptr;
    if (path == imagePath_) return image_.Get();
    imagePath_ = path;
    image_.Reset();
    if (!wic_) return nullptr;

    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> converter;
    if (FAILED(wic_->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand,
                                               &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)) || FAILED(wic_->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                     WICBitmapPaletteTypeCustom))) {
        return nullptr;
    }

    // Very large photos are scaled down to something the GPU will take and that's still > 1080p.
    ComPtr<IWICBitmapSource> source = converter;
    UINT w = 0, h = 0;
    converter->GetSize(&w, &h);
    const UINT maxSide = 4096;
    if (w > maxSide || h > maxSide) {
        const double k = static_cast<double>(maxSide) / (std::max)(w, h);
        ComPtr<IWICBitmapScaler> scaler;
        if (SUCCEEDED(wic_->CreateBitmapScaler(&scaler)) &&
            SUCCEEDED(scaler->Initialize(converter.Get(), (std::max)(1u, static_cast<UINT>(w * k)),
                                         (std::max)(1u, static_cast<UINT>(h * k)), WICBitmapInterpolationModeFant))) {
            source = scaler;
        }
    }
    dc_->CreateBitmapFromWicBitmap(source.Get(), nullptr, &image_);
    return image_.Get();
}

ID2D1Bitmap1* Compositor::ScreenBitmap(ID3D11Texture2D* texture) {
    if (!texture) return nullptr;
    if (texture == screenTexture_ && screen_) return screen_.Get();
    screen_.Reset();
    screenTexture_ = texture;
    ComPtr<IDXGISurface> surface;
    if (FAILED(texture->QueryInterface(IID_PPV_ARGS(&surface)))) return nullptr;
    const auto props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
                                               D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
    dc_->CreateBitmapFromDxgiSurface(surface.Get(), &props, &screen_);
    return screen_.Get();
}
