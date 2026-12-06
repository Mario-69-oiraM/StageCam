#include "PersonSegmenter.h"

#include <windows.h>

#include <algorithm>
#include <array>

#include <dml_provider_factory.h>
#include <onnxruntime_cxx_api.h>

namespace {

std::wstring ModelPath() {
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring dir(exe);
    dir.resize(dir.find_last_of(L"\\/") + 1);
    return dir + L"models\\selfie_segmentation.onnx";
}

std::wstring Widen(const char* s) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    std::wstring out(n > 0 ? n - 1 : 0, L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s, -1, out.data(), n);
    return out;
}

}  // namespace

struct PersonSegmenter::Impl {
    Ort::Env env{ORT_LOGGING_LEVEL_WARNING, "StageCam"};
    std::unique_ptr<Ort::Session> session;
    std::string inputName, outputName;
    std::array<int64_t, 4> inputShape{1, 3, 256, 256};
    bool nchw = true;
    int inW = 256, inH = 256;
    std::vector<float> input;
    Ort::MemoryInfo memory = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);

    std::unique_ptr<Ort::Session> CreateSession(const std::wstring& path, bool gpu) {
        Ort::SessionOptions options;
        options.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
        options.SetIntraOpNumThreads(2);
        if (gpu) {
            // DirectML requires these two settings.
            options.DisableMemPattern();
            options.SetExecutionMode(ExecutionMode::ORT_SEQUENTIAL);
            Ort::ThrowOnError(OrtSessionOptionsAppendExecutionProvider_DML(options, 0));
        }
        return std::make_unique<Ort::Session>(env, path.c_str(), options);
    }
};

PersonSegmenter::PersonSegmenter() {
    const std::wstring path = ModelPath();
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        error_ = L"The segmentation model is missing (" + path + L"). Rebuild StageCam to download it.";
        return;
    }
    try {
        auto impl = std::make_unique<Impl>();
        try {
            impl->session = impl->CreateSession(path, true);
        } catch (const Ort::Exception&) {
            impl->session = impl->CreateSession(path, false);  // no DirectML-capable GPU
        }

        Ort::AllocatorWithDefaultOptions allocator;
        impl->inputName = impl->session->GetInputNameAllocated(0, allocator).get();
        impl->outputName = impl->session->GetOutputNameAllocated(0, allocator).get();

        auto shape = impl->session->GetInputTypeInfo(0).GetTensorTypeAndShapeInfo().GetShape();
        if (shape.size() != 4) throw std::runtime_error("unexpected model input rank");
        for (auto& d : shape) {
            if (d <= 0) d = 1;  // dynamic batch
        }
        if (shape[1] == 3) {
            impl->nchw = true;
            impl->inH = static_cast<int>(shape[2]);
            impl->inW = static_cast<int>(shape[3]);
        } else {
            impl->nchw = false;
            impl->inH = static_cast<int>(shape[1]);
            impl->inW = static_cast<int>(shape[2]);
        }
        if (impl->inW <= 1 || impl->inH <= 1) {
            impl->inW = impl->inH = 256;
            shape = impl->nchw ? std::vector<int64_t>{1, 3, 256, 256} : std::vector<int64_t>{1, 256, 256, 3};
        }
        std::copy(shape.begin(), shape.end(), impl->inputShape.begin());
        impl->input.resize(static_cast<size_t>(impl->inW) * impl->inH * 3);
        impl_ = std::move(impl);
    } catch (const std::exception& e) {
        error_ = L"Background removal is unavailable: " + Widen(e.what());
    }
}

PersonSegmenter::~PersonSegmenter() = default;

bool PersonSegmenter::IsAvailable() const { return impl_ != nullptr; }

const uint8_t* PersonSegmenter::Mask(const CameraFrame& frame) {
    if (!impl_) return nullptr;
    auto& m = *impl_;

    // Fast and Balanced reuse the last mask on some frames; temporal smoothing hides the gaps.
    const int every = quality == SegmentationQuality::Fast ? 3 : quality == SegmentationQuality::Balanced ? 2 : 1;
    const bool run = !haveMask_ || (frameIndex_++ % every) == 0;
    if (!run) return mask_.data();

    // Resize (bilinear) into the model's input, RGB, 0…1. The model takes the whole frame
    // stretched to its square input, like its reference preprocessing.
    const int W = m.inW, H = m.inH;
    const size_t plane = static_cast<size_t>(W) * H;
    const float sx = static_cast<float>(frame.width) / W, sy = static_cast<float>(frame.height) / H;
    for (int y = 0; y < H; ++y) {
        const float fy = std::clamp((y + 0.5f) * sy - 0.5f, 0.0f, frame.height - 1.0f);
        const int y0 = static_cast<int>(fy), y1 = (std::min)(y0 + 1, frame.height - 1);
        const float wy = fy - y0;
        const uint8_t* r0 = frame.bgra + static_cast<size_t>(frame.pitch) * y0;
        const uint8_t* r1 = frame.bgra + static_cast<size_t>(frame.pitch) * y1;
        for (int x = 0; x < W; ++x) {
            const float fx = std::clamp((x + 0.5f) * sx - 0.5f, 0.0f, frame.width - 1.0f);
            const int x0 = static_cast<int>(fx), x1 = (std::min)(x0 + 1, frame.width - 1);
            const float wx = fx - x0;
            float rgb[3];
            for (int c = 0; c < 3; ++c) {
                const int bgr = 2 - c;
                const float top = r0[x0 * 4 + bgr] * (1 - wx) + r0[x1 * 4 + bgr] * wx;
                const float bottom = r1[x0 * 4 + bgr] * (1 - wx) + r1[x1 * 4 + bgr] * wx;
                rgb[c] = (top * (1 - wy) + bottom * wy) * (1.0f / 255.0f);
            }
            const size_t i = static_cast<size_t>(y) * W + x;
            if (m.nchw) {
                m.input[i] = rgb[0];
                m.input[plane + i] = rgb[1];
                m.input[2 * plane + i] = rgb[2];
            } else {
                m.input[i * 3] = rgb[0];
                m.input[i * 3 + 1] = rgb[1];
                m.input[i * 3 + 2] = rgb[2];
            }
        }
    }

    try {
        Ort::Value input = Ort::Value::CreateTensor<float>(m.memory, m.input.data(), m.input.size(),
                                                           m.inputShape.data(), m.inputShape.size());
        const char* inputNames[] = {m.inputName.c_str()};
        const char* outputNames[] = {m.outputName.c_str()};
        auto outputs = m.session->Run(Ort::RunOptions{nullptr}, inputNames, &input, 1, outputNames, 1);
        auto& out = outputs[0];
        const auto dims = out.GetTensorTypeAndShapeInfo().GetShape();
        const float* data = out.GetTensorData<float>();

        // Accept [1,C,H,W], [1,H,W,C] or [1,H,W]; the person is the last channel.
        int oh, ow, oc;
        bool channelsFirst;
        if (dims.size() == 4 && dims[1] <= 2 && dims[3] > 2) {
            oc = static_cast<int>(dims[1]); oh = static_cast<int>(dims[2]); ow = static_cast<int>(dims[3]);
            channelsFirst = true;
        } else if (dims.size() == 4) {
            oh = static_cast<int>(dims[1]); ow = static_cast<int>(dims[2]); oc = static_cast<int>(dims[3]);
            channelsFirst = false;
        } else if (dims.size() == 3) {
            oh = static_cast<int>(dims[1]); ow = static_cast<int>(dims[2]); oc = 1;
            channelsFirst = true;
        } else {
            return haveMask_ ? mask_.data() : nullptr;
        }

        const size_t count = static_cast<size_t>(ow) * oh;
        if (ow != maskWidth_ || oh != maskHeight_) {
            maskWidth_ = ow;
            maskHeight_ = oh;
            mask_.assign(count, 0);
            smoothed_.assign(count, 0.0f);
            haveMask_ = false;
        }
        const float keep = haveMask_ ? (quality == SegmentationQuality::Accurate ? 0.25f : 0.4f) : 0.0f;
        for (size_t i = 0; i < count; ++i) {
            float p = channelsFirst ? data[(oc - 1) * count + i] : data[i * oc + (oc - 1)];
            p = std::clamp(p, 0.0f, 1.0f);
            smoothed_[i] = smoothed_[i] * keep + p * (1.0f - keep);
            mask_[i] = static_cast<uint8_t>(smoothed_[i] * 255.0f + 0.5f);
        }
        haveMask_ = true;
    } catch (const Ort::Exception&) {
        return haveMask_ ? mask_.data() : nullptr;
    }
    return mask_.data();
}
