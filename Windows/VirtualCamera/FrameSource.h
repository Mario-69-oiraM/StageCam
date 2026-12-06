#pragma once

#include <windows.h>
#include <cstdint>
#include <mutex>
#include <vector>

// Owns the shared-memory section the StageCam app writes into, and produces the frame the camera
// should show right now: the app's newest frame, or a placeholder card when the app isn't running.
class FrameSource {
public:
    FrameSource();
    ~FrameSource();
    FrameSource(const FrameSource&) = delete;
    FrameSource& operator=(const FrameSource&) = delete;

    // Writes the current NV12 frame (kWidth × kHeight) into `dst`, whose Y plane has `pitch` bytes
    // per row and whose UV plane follows at `pitch * kHeight`.
    void CopyCurrentFrame(uint8_t* dst, int pitch);

private:
    bool EnsureMapping();
    const std::vector<uint8_t>& Placeholder();

    std::mutex lock_;
    HANDLE mapping_ = nullptr;
    void* view_ = nullptr;
    std::vector<uint8_t> placeholder_;
    std::vector<uint8_t> scratch_;
};
