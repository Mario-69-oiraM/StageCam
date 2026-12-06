// Defines the MF_DEVICESTREAM_* attribute GUIDs in this file, in case mfuuid.lib lacks the newer ones.
#include <initguid.h>

#include "MediaSource.h"

#include <algorithm>

#include "../Shared/StageCamShared.h"

using Microsoft::WRL::ComPtr;
using Microsoft::WRL::MakeAndInitialize;
using namespace StageCam;

namespace {

// PINNAME_VIDEO_CAPTURE (ksmedia.h), spelled out to avoid its macro machinery.
constexpr GUID kPinNameVideoCapture = {0xfb6c4281, 0x0353, 0x11d1, {0x90, 0x5f, 0x00, 0x00, 0xc0, 0xcc, 0x16, 0xba}};

constexpr LONGLONG kFrameDuration = 10'000'000 / kFrameRate;  // 100 ns units

#define RETURN_IF_FAILED(expr)          \
    do {                                \
        const HRESULT hr_ = (expr);     \
        if (FAILED(hr_)) return hr_;    \
    } while (0)

}  // namespace

HRESULT CreateStageCamMediaType(IMFMediaType** out) {
    ComPtr<IMFMediaType> type;
    RETURN_IF_FAILED(MFCreateMediaType(&type));
    RETURN_IF_FAILED(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video));
    RETURN_IF_FAILED(type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12));
    RETURN_IF_FAILED(MFSetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, kWidth, kHeight));
    RETURN_IF_FAILED(MFSetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, kFrameRate, 1));
    RETURN_IF_FAILED(MFSetAttributeRatio(type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1));
    RETURN_IF_FAILED(type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive));
    RETURN_IF_FAILED(type->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE));
    RETURN_IF_FAILED(type->SetUINT32(MF_MT_FIXED_SIZE_SAMPLES, TRUE));
    RETURN_IF_FAILED(type->SetUINT32(MF_MT_SAMPLE_SIZE, kFrameBytes));
    RETURN_IF_FAILED(type->SetUINT32(MF_MT_DEFAULT_STRIDE, kWidth));
    RETURN_IF_FAILED(type->SetUINT32(MF_MT_AVG_BITRATE, kWidth * kHeight * 12 * kFrameRate));
    RETURN_IF_FAILED(type->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709));
    RETURN_IF_FAILED(type->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235));
    RETURN_IF_FAILED(type->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709));
    RETURN_IF_FAILED(type->SetUINT32(MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_709));
    *out = type.Detach();
    return S_OK;
}

// =============================================================================================
// MediaStream
// =============================================================================================

HRESULT MediaStream::RuntimeClassInitialize(IMFMediaSource* source, std::shared_ptr<FrameSource> frames) {
    source_ = source;
    frames_ = std::move(frames);
    RETURN_IF_FAILED(MFCreateEventQueue(&events_));

    ComPtr<IMFMediaType> type;
    RETURN_IF_FAILED(CreateStageCamMediaType(&type));
    IMFMediaType* types[] = {type.Get()};
    RETURN_IF_FAILED(MFCreateStreamDescriptor(0, 1, types, &descriptor_));

    ComPtr<IMFMediaTypeHandler> handler;
    RETURN_IF_FAILED(descriptor_->GetMediaTypeHandler(&handler));
    RETURN_IF_FAILED(handler->SetCurrentMediaType(type.Get()));

    RETURN_IF_FAILED(descriptor_->SetGUID(MF_DEVICESTREAM_STREAM_CATEGORY, kPinNameVideoCapture));
    RETURN_IF_FAILED(descriptor_->SetUINT32(MF_DEVICESTREAM_STREAM_ID, 0));
    RETURN_IF_FAILED(descriptor_->SetUINT32(MF_DEVICESTREAM_FRAMESERVER_SHARED, 1));
    RETURN_IF_FAILED(descriptor_->SetUINT32(MF_DEVICESTREAM_ATTRIBUTE_FRAMESOURCE_TYPES, MFFrameSourceTypes_Color));
    mediaType_ = type;
    return S_OK;
}

MediaStream::~MediaStream() { Shutdown(); }

IFACEMETHODIMP MediaStream::BeginGetEvent(IMFAsyncCallback* callback, IUnknown* state) {
    std::lock_guard guard(lock_);
    RETURN_IF_FAILED(CheckShutdown());
    return events_->BeginGetEvent(callback, state);
}

IFACEMETHODIMP MediaStream::EndGetEvent(IMFAsyncResult* result, IMFMediaEvent** event) {
    std::lock_guard guard(lock_);
    RETURN_IF_FAILED(CheckShutdown());
    return events_->EndGetEvent(result, event);
}

IFACEMETHODIMP MediaStream::GetEvent(DWORD flags, IMFMediaEvent** event) {
    ComPtr<IMFMediaEventQueue> queue;
    {
        std::lock_guard guard(lock_);
        RETURN_IF_FAILED(CheckShutdown());
        queue = events_;
    }
    return queue->GetEvent(flags, event);  // may block: not under the lock
}

IFACEMETHODIMP MediaStream::QueueEvent(MediaEventType type, REFGUID extendedType, HRESULT status,
                                       const PROPVARIANT* value) {
    std::lock_guard guard(lock_);
    RETURN_IF_FAILED(CheckShutdown());
    return events_->QueueEventParamVar(type, extendedType, status, value);
}

IFACEMETHODIMP MediaStream::GetMediaSource(IMFMediaSource** source) {
    if (!source) return E_POINTER;
    std::lock_guard guard(lock_);
    RETURN_IF_FAILED(CheckShutdown());
    return source_.CopyTo(source);
}

IFACEMETHODIMP MediaStream::GetStreamDescriptor(IMFStreamDescriptor** descriptor) {
    if (!descriptor) return E_POINTER;
    std::lock_guard guard(lock_);
    RETURN_IF_FAILED(CheckShutdown());
    return descriptor_.CopyTo(descriptor);
}

IFACEMETHODIMP MediaStream::RequestSample(IUnknown* token) {
    std::lock_guard guard(lock_);
    RETURN_IF_FAILED(CheckShutdown());
    if (state_ != MF_STREAM_STATE_RUNNING) return MF_E_MEDIA_SOURCE_WRONGSTATE;
    pendingTokens_.emplace_back(token);
    wake_.notify_one();
    return S_OK;
}

IFACEMETHODIMP MediaStream::SetStreamState(MF_STREAM_STATE state) {
    MF_STREAM_STATE current;
    ComPtr<IMFMediaType> type;
    {
        std::lock_guard guard(lock_);
        RETURN_IF_FAILED(CheckShutdown());
        current = state_;
        type = mediaType_;
    }
    if (state == current) return S_OK;
    switch (state) {
    case MF_STREAM_STATE_RUNNING: return Start(type.Get());
    case MF_STREAM_STATE_STOPPED: return Stop();
    default: return MF_E_INVALID_STATE_TRANSITION;
    }
}

IFACEMETHODIMP MediaStream::GetStreamState(MF_STREAM_STATE* state) {
    if (!state) return E_POINTER;
    std::lock_guard guard(lock_);
    RETURN_IF_FAILED(CheckShutdown());
    *state = state_;
    return S_OK;
}

IFACEMETHODIMP MediaStream::KsProperty(PKSPROPERTY, ULONG, LPVOID, ULONG, ULONG*) {
    return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND);
}
IFACEMETHODIMP MediaStream::KsMethod(PKSMETHOD, ULONG, LPVOID, ULONG, ULONG*) {
    return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND);
}
IFACEMETHODIMP MediaStream::KsEvent(PKSEVENT, ULONG, LPVOID, ULONG, ULONG*) {
    return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND);
}

void MediaStream::SetAllocator(IMFVideoSampleAllocator* allocator) {
    std::lock_guard guard(lock_);
    allocator_ = allocator;
}

HRESULT MediaStream::Start(IMFMediaType* type) {
    std::unique_lock guard(lock_);
    RETURN_IF_FAILED(CheckShutdown());
    if (type) mediaType_ = type;

    if (allocator_) {
        allocator_->UninitializeSampleAllocator();
        if (FAILED(allocator_->InitializeSampleAllocator(10, mediaType_.Get()))) {
            allocator_.Reset();  // fall back to our own memory samples
        }
    }

    state_ = MF_STREAM_STATE_RUNNING;
    nextFrameTime_ = 0;
    if (!worker_.joinable()) {
        stopWorker_ = false;
        worker_ = std::thread([this] { Worker(); });
    }
    return events_->QueueEventParamVar(MEStreamStarted, GUID_NULL, S_OK, nullptr);
}

HRESULT MediaStream::Stop() {
    std::lock_guard guard(lock_);
    RETURN_IF_FAILED(CheckShutdown());
    state_ = MF_STREAM_STATE_STOPPED;
    pendingTokens_.clear();
    return events_->QueueEventParamVar(MEStreamStopped, GUID_NULL, S_OK, nullptr);
}

void MediaStream::Shutdown() {
    std::thread worker;
    {
        std::lock_guard guard(lock_);
        if (shutdown_) return;
        shutdown_ = true;
        stopWorker_ = true;
        state_ = MF_STREAM_STATE_STOPPED;
        pendingTokens_.clear();
        worker = std::move(worker_);
    }
    wake_.notify_all();
    if (worker.joinable()) {
        if (worker.get_id() == std::this_thread::get_id()) worker.detach();
        else worker.join();
    }
    std::lock_guard guard(lock_);
    if (events_) events_->Shutdown();
    if (allocator_) allocator_->UninitializeSampleAllocator();
    allocator_.Reset();
    source_.Reset();
}

// Answers sample requests no faster than the camera's frame rate.
void MediaStream::Worker() {
    for (;;) {
        ComPtr<IUnknown> token;
        {
            std::unique_lock guard(lock_);
            wake_.wait(guard, [this] { return stopWorker_ || !pendingTokens_.empty(); });
            if (stopWorker_) return;

            const LONGLONG now = MFGetSystemTime();
            if (nextFrameTime_ > now) {
                const auto wait = std::chrono::microseconds((nextFrameTime_ - now) / 10);
                if (wake_.wait_for(guard, wait, [this] { return stopWorker_; })) return;
                if (pendingTokens_.empty()) continue;  // stopped meanwhile
            }
            token = std::move(pendingTokens_.front());
            pendingTokens_.pop_front();
            const LONGLONG after = MFGetSystemTime();
            nextFrameTime_ = (std::max)(after - kFrameDuration, nextFrameTime_) + kFrameDuration;
        }
        const HRESULT hr = DeliverSample(token.Get());
        if (FAILED(hr)) {
            std::lock_guard guard(lock_);
            if (!shutdown_) events_->QueueEventParamVar(MEError, GUID_NULL, hr, nullptr);
        }
    }
}

HRESULT MediaStream::CreateSample(IMFSample** out) {
    ComPtr<IMFVideoSampleAllocator> allocator;
    {
        std::lock_guard guard(lock_);
        allocator = allocator_;
    }
    ComPtr<IMFSample> sample;
    if (!allocator || FAILED(allocator->AllocateSample(&sample))) {
        sample.Reset();
        ComPtr<IMFMediaBuffer> buffer;
        RETURN_IF_FAILED(MFCreateSample(&sample));
        RETURN_IF_FAILED(MFCreate2DMediaBuffer(kWidth, kHeight, MFVideoFormat_NV12.Data1, FALSE, &buffer));
        RETURN_IF_FAILED(sample->AddBuffer(buffer.Get()));
    }
    *out = sample.Detach();
    return S_OK;
}

HRESULT MediaStream::DeliverSample(IUnknown* token) {
    ComPtr<IMFSample> sample;
    RETURN_IF_FAILED(CreateSample(&sample));

    ComPtr<IMFMediaBuffer> buffer;
    RETURN_IF_FAILED(sample->GetBufferByIndex(0, &buffer));

    ComPtr<IMF2DBuffer2> buffer2d2;
    ComPtr<IMF2DBuffer> buffer2d;
    BYTE* scanline0 = nullptr;
    LONG pitch = 0;
    if (SUCCEEDED(buffer.As(&buffer2d2))) {
        BYTE* start = nullptr;
        DWORD length = 0;
        RETURN_IF_FAILED(buffer2d2->Lock2DSize(MF2DBuffer_LockFlags_Write, &scanline0, &pitch, &start, &length));
        if (pitch > 0) frames_->CopyCurrentFrame(scanline0, pitch);
        buffer2d2->Unlock2D();
    } else if (SUCCEEDED(buffer.As(&buffer2d))) {
        RETURN_IF_FAILED(buffer2d->Lock2D(&scanline0, &pitch));
        if (pitch > 0) frames_->CopyCurrentFrame(scanline0, pitch);
        buffer2d->Unlock2D();
    } else {
        BYTE* data = nullptr;
        DWORD max = 0;
        RETURN_IF_FAILED(buffer->Lock(&data, &max, nullptr));
        if (max >= kFrameBytes) {
            pitch = kWidth;
            frames_->CopyCurrentFrame(data, pitch);
        }
        buffer->Unlock();
    }
    if (pitch <= 0) return MF_E_UNEXPECTED;

    DWORD contiguous = kFrameBytes;
    if (buffer2d2) buffer2d2->GetContiguousLength(&contiguous);
    else if (buffer2d) buffer2d->GetContiguousLength(&contiguous);
    buffer->SetCurrentLength(contiguous);

    RETURN_IF_FAILED(sample->SetSampleTime(MFGetSystemTime()));
    RETURN_IF_FAILED(sample->SetSampleDuration(kFrameDuration));
    if (token) RETURN_IF_FAILED(sample->SetUnknown(MFSampleExtension_Token, token));

    std::lock_guard guard(lock_);
    RETURN_IF_FAILED(CheckShutdown());
    if (state_ != MF_STREAM_STATE_RUNNING) return S_OK;  // stopped while we were drawing
    return events_->QueueEventParamUnk(MEMediaSample, GUID_NULL, S_OK, sample.Get());
}

// =============================================================================================
// MediaSource
// =============================================================================================

HRESULT MediaSource::RuntimeClassInitialize(IMFAttributes* activateAttributes) {
    RETURN_IF_FAILED(MFCreateAttributes(&attributes_, 8));
    if (activateAttributes) activateAttributes->CopyAllItems(attributes_.Get());
    RETURN_IF_FAILED(MFCreateEventQueue(&events_));

    RETURN_IF_FAILED(MakeAndInitialize<MediaStream>(&stream_, static_cast<IMFMediaSource*>(this),
                                                    std::make_shared<FrameSource>()));
    IMFStreamDescriptor* descriptors[] = {stream_->Descriptor()};
    RETURN_IF_FAILED(MFCreatePresentationDescriptor(1, descriptors, &presentation_));
    RETURN_IF_FAILED(presentation_->SelectStream(0));
    return S_OK;
}

IFACEMETHODIMP MediaSource::BeginGetEvent(IMFAsyncCallback* callback, IUnknown* state) {
    std::lock_guard guard(lock_);
    RETURN_IF_FAILED(CheckShutdown());
    return events_->BeginGetEvent(callback, state);
}

IFACEMETHODIMP MediaSource::EndGetEvent(IMFAsyncResult* result, IMFMediaEvent** event) {
    std::lock_guard guard(lock_);
    RETURN_IF_FAILED(CheckShutdown());
    return events_->EndGetEvent(result, event);
}

IFACEMETHODIMP MediaSource::GetEvent(DWORD flags, IMFMediaEvent** event) {
    ComPtr<IMFMediaEventQueue> queue;
    {
        std::lock_guard guard(lock_);
        RETURN_IF_FAILED(CheckShutdown());
        queue = events_;
    }
    return queue->GetEvent(flags, event);
}

IFACEMETHODIMP MediaSource::QueueEvent(MediaEventType type, REFGUID extendedType, HRESULT status,
                                       const PROPVARIANT* value) {
    std::lock_guard guard(lock_);
    RETURN_IF_FAILED(CheckShutdown());
    return events_->QueueEventParamVar(type, extendedType, status, value);
}

IFACEMETHODIMP MediaSource::CreatePresentationDescriptor(IMFPresentationDescriptor** descriptor) {
    if (!descriptor) return E_POINTER;
    std::lock_guard guard(lock_);
    RETURN_IF_FAILED(CheckShutdown());
    return presentation_->Clone(descriptor);
}

IFACEMETHODIMP MediaSource::GetCharacteristics(DWORD* characteristics) {
    if (!characteristics) return E_POINTER;
    std::lock_guard guard(lock_);
    RETURN_IF_FAILED(CheckShutdown());
    *characteristics = MFMEDIASOURCE_IS_LIVE;
    return S_OK;
}

IFACEMETHODIMP MediaSource::Pause() {
    std::lock_guard guard(lock_);
    RETURN_IF_FAILED(CheckShutdown());
    return MF_E_INVALID_STATE_TRANSITION;  // live source
}

IFACEMETHODIMP MediaSource::Start(IMFPresentationDescriptor* descriptor, const GUID* timeFormat,
                                  const PROPVARIANT* /*startPosition*/) {
    if (!descriptor) return E_INVALIDARG;
    if (timeFormat && *timeFormat != GUID_NULL) return MF_E_UNSUPPORTED_TIME_FORMAT;

    std::lock_guard guard(lock_);
    RETURN_IF_FAILED(CheckShutdown());

    DWORD count = 0;
    RETURN_IF_FAILED(descriptor->GetStreamDescriptorCount(&count));
    for (DWORD i = 0; i < count; ++i) {
        BOOL selected = FALSE;
        ComPtr<IMFStreamDescriptor> sd;
        RETURN_IF_FAILED(descriptor->GetStreamDescriptorByIndex(i, &selected, &sd));
        DWORD id = 0;
        RETURN_IF_FAILED(sd->GetStreamIdentifier(&id));
        if (id != 0) return MF_E_INVALIDSTREAMNUMBER;

        if (selected) {
            ComPtr<IMFMediaTypeHandler> handler;
            ComPtr<IMFMediaType> type;
            RETURN_IF_FAILED(sd->GetMediaTypeHandler(&handler));
            RETURN_IF_FAILED(handler->GetCurrentMediaType(&type));

            RETURN_IF_FAILED(events_->QueueEventParamUnk(streamAnnounced_ ? MEUpdatedStream : MENewStream, GUID_NULL,
                                                         S_OK, static_cast<IMFMediaStream*>(stream_.Get())));
            streamAnnounced_ = true;
            RETURN_IF_FAILED(stream_->Start(type.Get()));
        } else {
            stream_->Stop();
        }
    }

    PROPVARIANT start;
    PropVariantInit(&start);
    start.vt = VT_I8;
    start.hVal.QuadPart = MFGetSystemTime();
    return events_->QueueEventParamVar(MESourceStarted, GUID_NULL, S_OK, &start);
}

IFACEMETHODIMP MediaSource::Stop() {
    std::lock_guard guard(lock_);
    RETURN_IF_FAILED(CheckShutdown());
    stream_->Stop();
    return events_->QueueEventParamVar(MESourceStopped, GUID_NULL, S_OK, nullptr);
}

IFACEMETHODIMP MediaSource::Shutdown() {
    ComPtr<MediaStream> stream;
    {
        std::lock_guard guard(lock_);
        if (shutdown_) return MF_E_SHUTDOWN;
        shutdown_ = true;
        events_->Shutdown();
        stream = std::move(stream_);
    }
    if (stream) stream->Shutdown();
    return S_OK;
}

IFACEMETHODIMP MediaSource::GetSourceAttributes(IMFAttributes** attributes) {
    if (!attributes) return E_POINTER;
    std::lock_guard guard(lock_);
    RETURN_IF_FAILED(CheckShutdown());
    return attributes_.CopyTo(attributes);
}

IFACEMETHODIMP MediaSource::GetStreamAttributes(DWORD streamIdentifier, IMFAttributes** attributes) {
    if (!attributes) return E_POINTER;
    std::lock_guard guard(lock_);
    RETURN_IF_FAILED(CheckShutdown());
    if (streamIdentifier != 0) return MF_E_INVALIDSTREAMNUMBER;
    return stream_->Descriptor()->QueryInterface(IID_PPV_ARGS(attributes));
}

IFACEMETHODIMP MediaSource::SetD3DManager(IUnknown*) {
    // Frames are written on the CPU; nothing to do with a D3D manager.
    std::lock_guard guard(lock_);
    return CheckShutdown();
}

IFACEMETHODIMP MediaSource::GetService(REFGUID, REFIID, LPVOID* object) {
    if (object) *object = nullptr;
    return MF_E_UNSUPPORTED_SERVICE;
}

IFACEMETHODIMP MediaSource::KsProperty(PKSPROPERTY, ULONG, LPVOID, ULONG, ULONG*) {
    return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND);
}
IFACEMETHODIMP MediaSource::KsMethod(PKSMETHOD, ULONG, LPVOID, ULONG, ULONG*) {
    return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND);
}
IFACEMETHODIMP MediaSource::KsEvent(PKSEVENT, ULONG, LPVOID, ULONG, ULONG*) {
    return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND);
}

IFACEMETHODIMP MediaSource::SetDefaultAllocator(DWORD outputStreamID, IUnknown* allocator) {
    std::lock_guard guard(lock_);
    RETURN_IF_FAILED(CheckShutdown());
    if (outputStreamID != 0) return MF_E_INVALIDSTREAMNUMBER;
    ComPtr<IMFVideoSampleAllocator> videoAllocator;
    if (allocator) allocator->QueryInterface(IID_PPV_ARGS(&videoAllocator));
    stream_->SetAllocator(videoAllocator.Get());
    return S_OK;
}

IFACEMETHODIMP MediaSource::GetAllocatorUsage(DWORD outputStreamID, DWORD* inputStreamID,
                                              MFSampleAllocatorUsage* usage) {
    if (!inputStreamID || !usage) return E_POINTER;
    if (outputStreamID != 0) return MF_E_INVALIDSTREAMNUMBER;
    *inputStreamID = outputStreamID;
    *usage = MFSampleAllocatorUsage_UsesProvidedAllocator;
    return S_OK;
}
