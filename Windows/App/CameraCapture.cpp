#include "CameraCapture.h"

#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>

#include "../Shared/StageCamShared.h"

using Microsoft::WRL::ComPtr;

namespace {

std::wstring AllocatedString(IMFActivate* activate, REFGUID key) {
    wchar_t* value = nullptr;
    UINT32 length = 0;
    std::wstring result;
    if (SUCCEEDED(activate->GetAllocatedString(key, &value, &length))) {
        result.assign(value, length);
        CoTaskMemFree(value);
    }
    return result;
}

// Picks the native format closest to 1080p at ≥ 25 fps, so the source reader only has to convert colour.
HRESULT ChooseNativeType(IMFSourceReader* reader) {
    ComPtr<IMFMediaType> best;
    long long bestScore = -1;
    for (DWORD i = 0;; ++i) {
        ComPtr<IMFMediaType> type;
        if (FAILED(reader->GetNativeMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, i, &type))) break;
        UINT32 w = 0, h = 0, num = 0, den = 1;
        MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, &w, &h);
        MFGetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, &num, &den);
        const double fps = den ? static_cast<double>(num) / den : 0;
        if (w == 0 || h == 0 || w > 1920 || h > 1080) continue;

        long long score = static_cast<long long>(w) * h;
        if (fps >= 25) score += 10'000'000;   // smooth beats big
        if (fps > 31) score -= 1;              // prefer 30 over 60 at equal size
        GUID subtype{};
        type->GetGUID(MF_MT_SUBTYPE, &subtype);
        if (subtype != MFVideoFormat_MJPG) score += 1;  // uncompressed costs less CPU
        if (score > bestScore) {
            bestScore = score;
            best = type;
        }
    }
    if (!best) return S_OK;  // keep the device default
    return reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, best.Get());
}

std::wstring Describe(HRESULT hr) {
    if (hr == E_ACCESSDENIED || hr == HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED)) {
        return L"Camera access is off. Turn it on in Settings → Privacy & security → Camera, "
               L"including “Let desktop apps access your camera”.";
    }
    if (hr == MF_E_HW_MFT_FAILED_START_STREAMING || hr == HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION) ||
        hr == MF_E_VIDEO_RECORDING_DEVICE_INVALIDATED) {
        return L"The webcam is in use by another app, or was unplugged.";
    }
    return L"Couldn't open the webcam.";
}

}  // namespace

CameraCapture::~CameraCapture() { Stop(); }

std::vector<CameraInfo> CameraCapture::AvailableCameras() {
    std::vector<CameraInfo> cameras;
    ComPtr<IMFAttributes> attributes;
    if (FAILED(MFCreateAttributes(&attributes, 1))) return cameras;
    attributes->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);

    IMFActivate** devices = nullptr;
    UINT32 count = 0;
    if (FAILED(MFEnumDeviceSources(attributes.Get(), &devices, &count))) return cameras;
    for (UINT32 i = 0; i < count; ++i) {
        CameraInfo info{AllocatedString(devices[i], MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK),
                        AllocatedString(devices[i], MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME)};
        // Never read from ourselves: that would feed the output back into the input.
        if (info.name != StageCam::kDeviceName && !info.id.empty()) cameras.push_back(std::move(info));
        devices[i]->Release();
    }
    CoTaskMemFree(devices);
    return cameras;
}

void CameraCapture::Start(const std::wstring& deviceId) {
    std::lock_guard guard(lock_);
    auto cameras = AvailableCameras();
    std::wstring id;
    for (const auto& c : cameras) {
        if (c.id == deviceId) id = c.id;
    }
    if (id.empty() && !cameras.empty()) id = cameras.front().id;

    if (thread_.joinable()) {
        if (id == current_ && running_) return;  // already capturing from it
        StopLocked();                            // switching, or retrying after an error
    }
    current_ = id;
    if (id.empty()) {
        if (onError) onError(L"No webcam found.");
        return;
    }
    stop_ = false;
    running_ = true;
    thread_ = std::thread([this, id] { Run(id); });
}

void CameraCapture::Stop() {
    std::lock_guard guard(lock_);
    StopLocked();
    current_.clear();
}

void CameraCapture::StopLocked() {
    stop_ = true;
    {
        std::lock_guard guard(sourceLock_);
        if (source_) source_->Shutdown();  // makes a blocked ReadSample return MF_E_SHUTDOWN
    }
    if (thread_.joinable()) thread_.join();
}

void CameraCapture::Run(std::wstring deviceId) {
    struct ComScope {
        ComScope() { CoInitializeEx(nullptr, COINIT_MULTITHREADED); }
        ~ComScope() { CoUninitialize(); }
    } com;
    struct Running {
        std::atomic<bool>& flag;
        ~Running() { flag = false; }
    } running{running_};
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);

    auto fail = [&](HRESULT hr) {
        if (onError) onError(Describe(hr));
    };

    ComPtr<IMFAttributes> deviceAttributes;
    ComPtr<IMFMediaSource> source;
    HRESULT hr = MFCreateAttributes(&deviceAttributes, 2);
    if (SUCCEEDED(hr)) hr = deviceAttributes->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    if (SUCCEEDED(hr)) hr = deviceAttributes->SetString(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, deviceId.c_str());
    if (SUCCEEDED(hr)) hr = MFCreateDeviceSource(deviceAttributes.Get(), &source);
    if (FAILED(hr)) return fail(hr);
    {
        std::lock_guard guard(sourceLock_);
        source_ = source;
    }
    struct ReleaseSource {
        CameraCapture& self;
        ~ReleaseSource() {
            std::lock_guard guard(self.sourceLock_);
            self.source_.Reset();
        }
    } releaseSource{*this};
    if (stop_) {
        source->Shutdown();
        return;
    }

    ComPtr<IMFAttributes> readerAttributes;
    ComPtr<IMFSourceReader> reader;
    hr = MFCreateAttributes(&readerAttributes, 2);
    // Lets the reader decode MJPEG and convert YUV to RGB32 for us.
    if (SUCCEEDED(hr)) hr = readerAttributes->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
    if (SUCCEEDED(hr)) hr = MFCreateSourceReaderFromMediaSource(source.Get(), readerAttributes.Get(), &reader);
    if (FAILED(hr)) {
        source->Shutdown();
        return fail(hr);
    }

    ChooseNativeType(reader.Get());
    ComPtr<IMFMediaType> output;
    hr = MFCreateMediaType(&output);
    if (SUCCEEDED(hr)) hr = output->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    if (SUCCEEDED(hr)) hr = output->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
    if (SUCCEEDED(hr)) hr = reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, output.Get());
    UINT32 width = 0, height = 0;
    LONG defaultStride = 0;  // negative = bottom-up
    auto readType = [&] {
        ComPtr<IMFMediaType> current;
        HRESULT r = reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, &current);
        if (SUCCEEDED(r)) r = MFGetAttributeSize(current.Get(), MF_MT_FRAME_SIZE, &width, &height);
        if (SUCCEEDED(r)) {
            UINT32 stride = 0;
            if (SUCCEEDED(current->GetUINT32(MF_MT_DEFAULT_STRIDE, &stride))) {
                defaultStride = static_cast<LONG>(stride);
            } else {
                MFGetStrideForBitmapInfoHeader(MFVideoFormat_RGB32.Data1, width, &defaultStride);
            }
        }
        return r;
    };
    if (SUCCEEDED(hr)) hr = readType();
    if (FAILED(hr) || width == 0 || height == 0) {
        source->Shutdown();
        return fail(FAILED(hr) ? hr : E_FAIL);
    }

    std::vector<uint8_t> opaque;
    while (!stop_) {
        DWORD streamIndex = 0, flags = 0;
        LONGLONG timestamp = 0;
        ComPtr<IMFSample> sample;
        hr = reader->ReadSample(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, &streamIndex, &flags, &timestamp, &sample);
        if (FAILED(hr)) {
            if (!stop_) fail(hr);
            source->Shutdown();
            return;
        }
        if (flags & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR)) {
            if (!stop_ && onError) onError(L"The webcam stopped.");
            break;
        }
        if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) readType();
        if (!sample) continue;

        ComPtr<IMFMediaBuffer> buffer;
        if (FAILED(sample->ConvertToContiguousBuffer(&buffer))) continue;
        ComPtr<IMF2DBuffer> buffer2d;
        BYTE* scanline0 = nullptr;
        LONG pitch = 0;
        BYTE* data = nullptr;
        DWORD length = 0;
        bool locked2d = false;
        if (SUCCEEDED(buffer.As(&buffer2d)) && SUCCEEDED(buffer2d->Lock2D(&scanline0, &pitch))) {
            locked2d = true;
        } else if (SUCCEEDED(buffer->Lock(&data, nullptr, &length))) {
            // No 2D buffer: the media type's default stride says which way up the rows are.
            const LONG rowBytes = static_cast<LONG>(width * 4);
            if (defaultStride < 0) {
                pitch = -rowBytes;
                scanline0 = data + static_cast<size_t>(rowBytes) * (height - 1);
            } else {
                pitch = rowBytes;
                scanline0 = data;
            }
            if (length < static_cast<DWORD>(rowBytes) * height) {
                buffer->Unlock();
                continue;
            }
        } else {
            continue;
        }

        // RGB32's fourth byte is undefined; make it opaque so the compositor can treat it as BGRA.
        const int w = static_cast<int>(width), h = static_cast<int>(height);
        opaque.resize(static_cast<size_t>(w) * h * 4);
        for (int y = 0; y < h; ++y) {
            const uint32_t* src = reinterpret_cast<const uint32_t*>(scanline0 + static_cast<ptrdiff_t>(pitch) * y);
            uint32_t* dst = reinterpret_cast<uint32_t*>(opaque.data() + static_cast<size_t>(w) * 4 * y);
            for (int x = 0; x < w; ++x) dst[x] = src[x] | 0xFF000000u;
        }
        if (locked2d) buffer2d->Unlock2D();
        else buffer->Unlock();

        if (onFrame) onFrame(CameraFrame{opaque.data(), w * 4, w, h});
    }
    reader.Reset();
    source->Shutdown();
}
