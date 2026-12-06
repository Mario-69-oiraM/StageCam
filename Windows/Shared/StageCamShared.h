#pragma once

// Values shared by StageCam.exe and the StageCam virtual camera DLL. Both sides must agree on them.
// The Windows counterpart of Shared/StageCamConfig.swift.

#include <windows.h>
#include <cstdint>
#include <cstring>

namespace StageCam {

// CLSID of the media source's activation object (VirtualCamera/SourceActivate).
// Fixed, so meeting apps remember "StageCam" as the selected camera.
// {36403D13-FE73-43F9-A49D-CD275555EDE8}
inline constexpr CLSID kSourceClsid = {0x36403d13, 0xfe73, 0x43f9, {0xa4, 0x9d, 0xcd, 0x27, 0x55, 0x55, 0xed, 0xe8}};
inline constexpr wchar_t kSourceClsidString[] = L"{36403D13-FE73-43F9-A49D-CD275555EDE8}";

inline constexpr wchar_t kDeviceName[] = L"StageCam";
inline constexpr wchar_t kSourceDllName[] = L"StageCamSource.dll";

inline constexpr uint32_t kWidth = 1920;
inline constexpr uint32_t kHeight = 1080;
inline constexpr uint32_t kFrameRate = 30;

// ---------------------------------------------------------------------------------------------
// Frame transport
//
// The virtual camera DLL runs inside the Windows Camera Frame Server service (session 0), so the
// app can't hand it frames directly. The DLL creates a named shared-memory section in the Global
// namespace (a service may; a normal user usually may not) and the app opens it and writes NV12
// frames into it. That's the counterpart of the macOS extension's sink stream.
// ---------------------------------------------------------------------------------------------

inline constexpr wchar_t kSharedMemoryName[] = L"Global\\StageCamFrames";
inline constexpr uint32_t kMagic = 0x4D414353;  // 'SCAM'
inline constexpr uint32_t kVersion = 1;
inline constexpr uint32_t kSlotCount = 3;
inline constexpr uint32_t kFrameBytes = kWidth * kHeight * 3 / 2;  // NV12
inline constexpr uint32_t kHeaderBytes = 4096;
inline constexpr uint32_t kSharedMemoryBytes = kHeaderBytes + kSlotCount * kFrameBytes;

// After this long without a new frame, the camera shows the "Open the StageCam app" card.
inline constexpr uint64_t kStaleFrameMs = 1000;

struct SharedHeader {
    uint32_t magic;
    uint32_t version;
    uint32_t width;
    uint32_t height;
    uint32_t frameBytes;
    uint32_t slotCount;
    // Sequence number of the newest complete frame; it lives in slot (latest % slotCount).
    // 0 means no frame yet. Written only by the app, with release semantics.
    volatile LONG64 latest;
    // GetTickCount64() when the app wrote `latest`.
    volatile LONG64 writeTick;
    // GetTickCount64() when the camera last delivered a frame to a meeting app.
    volatile LONG64 readTick;
};
static_assert(sizeof(SharedHeader) <= kHeaderBytes);

inline uint8_t* SlotPointer(void* base, uint64_t sequence) {
    return static_cast<uint8_t*>(base) + kHeaderBytes + (sequence % kSlotCount) * kFrameBytes;
}

// ---------------------------------------------------------------------------------------------
// BGRA → NV12 (BT.709, limited range), as declared on the camera's media type.
// ---------------------------------------------------------------------------------------------

// Converts one 32-bit BGRA image (top-down, any pitch) into a tightly packed NV12 frame of the
// same size. Width and height must be even.
inline void BgraToNv12(const uint8_t* bgra, int pitch, int width, int height, uint8_t* nv12, int nv12Pitch) {
    uint8_t* yPlane = nv12;
    uint8_t* uvPlane = nv12 + static_cast<size_t>(nv12Pitch) * height;
    for (int y = 0; y < height; y += 2) {
        const uint8_t* row0 = bgra + static_cast<size_t>(pitch) * y;
        const uint8_t* row1 = row0 + pitch;
        uint8_t* y0 = yPlane + static_cast<size_t>(nv12Pitch) * y;
        uint8_t* y1 = y0 + nv12Pitch;
        uint8_t* uv = uvPlane + static_cast<size_t>(nv12Pitch) * (y / 2);
        for (int x = 0; x < width; x += 2) {
            int rs = 0, gs = 0, bs = 0;
            auto luma = [&](const uint8_t* p, uint8_t* out) {
                int b = p[0], g = p[1], r = p[2];
                *out = static_cast<uint8_t>((47 * r + 157 * g + 16 * b + 128 + (16 << 8)) >> 8);
                rs += r; gs += g; bs += b;
            };
            luma(row0 + x * 4, y0 + x);
            luma(row0 + x * 4 + 4, y0 + x + 1);
            luma(row1 + x * 4, y1 + x);
            luma(row1 + x * 4 + 4, y1 + x + 1);
            int r = rs >> 2, g = gs >> 2, b = bs >> 2;
            int u = ((-26 * r - 87 * g + 112 * b + 128) >> 8) + 128;
            int v = ((112 * r - 102 * g - 10 * b + 128) >> 8) + 128;
            uv[x] = static_cast<uint8_t>(u < 0 ? 0 : u > 255 ? 255 : u);
            uv[x + 1] = static_cast<uint8_t>(v < 0 ? 0 : v > 255 ? 255 : v);
        }
    }
}

// Copies a packed NV12 frame (pitch == width) into a destination with its own pitch.
inline void CopyNv12(const uint8_t* src, int width, int height, uint8_t* dst, int dstPitch) {
    const int rows = height * 3 / 2;
    if (dstPitch == width) {
        std::memcpy(dst, src, static_cast<size_t>(width) * rows);
        return;
    }
    for (int y = 0; y < rows; ++y) {
        std::memcpy(dst + static_cast<size_t>(dstPitch) * y, src + static_cast<size_t>(width) * y, width);
    }
}

}  // namespace StageCam
