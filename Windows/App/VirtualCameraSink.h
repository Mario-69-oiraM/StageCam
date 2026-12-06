#pragma once

#include <windows.h>

#include <cstdint>
#include <mutex>

// Sends composited frames to the StageCam virtual camera through the shared-memory section its
// media source creates (see Shared/StageCamShared.h). The counterpart of the macOS sink stream.
class VirtualCameraSink {
public:
    ~VirtualCameraSink();

    // Opens the section if the camera has created it. The camera does that when a meeting app first
    // opens it, so this is polled. Safe to call repeatedly.
    bool ConnectIfAvailable();
    void Disconnect();

    bool IsConnected() const;
    // True while a meeting app is reading frames.
    bool IsInUse() const;

    // Converts a 1920×1080 BGRA frame to NV12 and publishes it. Skipped while nobody is watching.
    void Send(const uint8_t* bgra, int pitch);

private:
    mutable std::mutex lock_;
    HANDLE mapping_ = nullptr;
    void* view_ = nullptr;
};
