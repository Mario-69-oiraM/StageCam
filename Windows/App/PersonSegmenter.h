#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "CameraCapture.h"
#include "Settings.h"

// Person segmentation with the MediaPipe selfie-segmentation model, run by ONNX Runtime on the GPU
// (DirectML), falling back to the CPU. The Windows stand-in for Vision's person segmentation.
class PersonSegmenter {
public:
    PersonSegmenter();
    ~PersonSegmenter();

    bool IsAvailable() const;
    const std::wstring& Error() const { return error_; }

    SegmentationQuality quality = SegmentationQuality::Balanced;

    // Returns an 8-bit mask (255 = person), MaskWidth() × MaskHeight(), or nullptr.
    // Lower qualities reuse the previous mask on some frames.
    const uint8_t* Mask(const CameraFrame& frame);
    int MaskWidth() const { return maskWidth_; }
    int MaskHeight() const { return maskHeight_; }

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::wstring error_;
    std::vector<uint8_t> mask_;
    std::vector<float> smoothed_;
    int maskWidth_ = 0, maskHeight_ = 0;
    uint64_t frameIndex_ = 0;
    bool haveMask_ = false;
};
