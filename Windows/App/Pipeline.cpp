#include "Pipeline.h"

#include <windows.h>

#include "../Shared/StageCamShared.h"

Pipeline::Pipeline() {
    statsWindowStartMs_ = GetTickCount64();
    camera.onFrame = [this](const CameraFrame& frame) { Process(frame); };
}

Pipeline::~Pipeline() {
    camera.Stop();
    screen.Stop();
}

void Pipeline::SetSettings(const CompositionSettings& s) {
    std::lock_guard guard(settingsLock_);
    settings_ = s;
}

CompositionSettings Pipeline::Settings() const {
    std::lock_guard guard(settingsLock_);
    return settings_;
}

bool Pipeline::TakePreview(PreviewFrame& out) {
    std::lock_guard guard(previewLock_);
    if (!previewFresh_) return false;
    std::swap(out, preview_);
    previewFresh_ = false;
    return true;
}

void Pipeline::Process(const CameraFrame& frame) {
    const CompositionSettings s = Settings();
    const bool needsMask = s.background != BackgroundKind::Original && s.personStyle == PersonStyle::Cutout;
    segmenter.quality = s.quality;

    Compositor::Inputs in;
    in.camera = frame;
    if (needsMask) {
        in.mask = segmenter.Mask(frame);
        in.maskWidth = segmenter.MaskWidth();
        in.maskHeight = segmenter.MaskHeight();
    }
    Microsoft::WRL::ComPtr<ID3D11Texture2D> screenTexture;
    if (s.background == BackgroundKind::Screen && compositor.Context()) {
        screenTexture = screen.LatestTexture(compositor.Context());
        in.screen = screenTexture.Get();
    }

    const uint64_t now = GetTickCount64();
    const bool wantPreview = now - lastPreviewMs_ > 1000 / 15;
    const bool ok = compositor.Compose(in, s, [&](const uint8_t* bgra, int pitch) {
        sink.Send(bgra, pitch);
        if (!wantPreview) return;

        // 2×2 box-filtered half-size copy for the preview.
        PreviewFrame p;
        {
            std::lock_guard guard(previewLock_);
            std::swap(p, preview_);  // reuse the old buffer
        }
        p.width = StageCam::kWidth / 2;
        p.height = StageCam::kHeight / 2;
        p.pixels.resize(static_cast<size_t>(p.width) * p.height * 4);
        for (int y = 0; y < p.height; ++y) {
            const uint8_t* r0 = bgra + static_cast<size_t>(pitch) * (y * 2);
            const uint8_t* r1 = r0 + pitch;
            uint8_t* dst = p.pixels.data() + static_cast<size_t>(p.width) * 4 * y;
            for (int x = 0; x < p.width; ++x) {
                for (int c = 0; c < 4; ++c) {
                    dst[x * 4 + c] = static_cast<uint8_t>(
                        (r0[x * 8 + c] + r0[x * 8 + 4 + c] + r1[x * 8 + c] + r1[x * 8 + 4 + c] + 2) >> 2);
                }
            }
        }
        {
            std::lock_guard guard(previewLock_);
            std::swap(p, preview_);
            previewFresh_ = true;
        }
        lastPreviewMs_ = now;
        if (onPreview) onPreview();
    });
    if (!ok) {
        if (compositor.IsLost() && !reportedLoss_) {
            reportedLoss_ = true;
            if (onDeviceLost) onDeviceLost();
        }
        return;
    }

    ++frameCount_;
    if (now - statsWindowStartMs_ >= 1000) {
        if (onStats) onStats(frameCount_ * 1000.0 / static_cast<double>(now - statsWindowStartMs_));
        frameCount_ = 0;
        statsWindowStartMs_ = now;
    }
}
