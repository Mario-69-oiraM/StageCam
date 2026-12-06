#pragma once

#include <cstdint>
#include <functional>
#include <mutex>
#include <vector>

#include "CameraCapture.h"
#include "Compositor.h"
#include "PersonSegmenter.h"
#include "ScreenCapture.h"
#include "Settings.h"
#include "VirtualCameraSink.h"

// A half-size copy of the output for the preview (960×540 BGRA, top-down).
struct PreviewFrame {
    std::vector<uint8_t> pixels;
    int width = 0, height = 0;
};

// Camera frame → segmentation → composite → virtual camera (+ preview).
// Everything heavy runs on the camera's capture thread; the camera's frame rate drives the output.
class Pipeline {
public:
    Pipeline();
    ~Pipeline();  // stops the capture thread before the members it uses go away

    CameraCapture camera;
    ScreenCapture screen;
    PersonSegmenter segmenter;
    Compositor compositor;
    VirtualCameraSink sink;

    // Called on the capture thread about 15 times a second, after TakePreview has something new.
    std::function<void()> onPreview;
    // Called about once a second with the output frame rate.
    std::function<void(double)> onStats;
    // Called once if the GPU device is lost.
    std::function<void()> onDeviceLost;

    void SetSettings(const CompositionSettings& s);
    CompositionSettings Settings() const;

    // Swaps the newest preview into `out`. Returns false when there's nothing new.
    bool TakePreview(PreviewFrame& out);

private:
    void Process(const CameraFrame& frame);

    mutable std::mutex settingsLock_;
    CompositionSettings settings_;

    std::mutex previewLock_;
    PreviewFrame preview_;
    bool previewFresh_ = false;

    uint64_t lastPreviewMs_ = 0;
    int frameCount_ = 0;
    uint64_t statsWindowStartMs_ = 0;
    bool reportedLoss_ = false;
};
