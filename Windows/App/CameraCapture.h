#pragma once

#include <windows.h>
#include <mfidl.h>
#include <wrl/client.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct CameraInfo {
    std::wstring id;  // symbolic link
    std::wstring name;
};

// A webcam frame: 32-bit BGRA, top-down. Valid only during the callback.
struct CameraFrame {
    const uint8_t* bgra;
    int pitch;
    int width;
    int height;
};

// Reads frames from a physical webcam with Media Foundation (never from the StageCam camera itself).
// Frames arrive on a dedicated capture thread, which also drives the rest of the pipeline.
class CameraCapture {
public:
    ~CameraCapture();

    static std::vector<CameraInfo> AvailableCameras();

    // Starts (or switches to) the given camera. An empty id picks the first available one.
    void Start(const std::wstring& deviceId);
    void Stop();

    std::function<void(const CameraFrame&)> onFrame;
    // Called on the capture thread when the camera can't be opened, with a user-facing message.
    std::function<void(const std::wstring&)> onError;

private:
    void Run(std::wstring deviceId);
    void StopLocked();

    std::mutex lock_;  // serialises Start/Stop
    std::thread thread_;
    std::atomic<bool> stop_{false};
    std::atomic<bool> running_{false};  // false once Run has exited, e.g. after an error
    std::wstring current_;

    // Shut down from Stop() to unblock a ReadSample that's waiting on a stalled camera.
    std::mutex sourceLock_;
    Microsoft::WRL::ComPtr<IMFMediaSource> source_;
};
