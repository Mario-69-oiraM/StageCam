#include "VirtualCameraSink.h"

#include "../Shared/StageCamShared.h"

using namespace StageCam;

namespace {
// The camera stamps readTick on every frame it delivers; this long without one means nobody's watching.
constexpr uint64_t kIdleMs = 3000;
}  // namespace

VirtualCameraSink::~VirtualCameraSink() { Disconnect(); }

bool VirtualCameraSink::ConnectIfAvailable() {
    std::lock_guard guard(lock_);
    if (view_) return true;
    HANDLE mapping = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, kSharedMemoryName);
    if (!mapping) return false;
    void* view = MapViewOfFile(mapping, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, kSharedMemoryBytes);
    if (!view) {
        CloseHandle(mapping);
        return false;
    }
    auto* header = static_cast<SharedHeader*>(view);
    if (header->magic != kMagic || header->version != kVersion || header->width != kWidth ||
        header->height != kHeight || header->slotCount != kSlotCount) {
        // A different StageCam version's camera: reinstall needed.
        UnmapViewOfFile(view);
        CloseHandle(mapping);
        return false;
    }
    mapping_ = mapping;
    view_ = view;
    return true;
}

void VirtualCameraSink::Disconnect() {
    std::lock_guard guard(lock_);
    if (view_) UnmapViewOfFile(view_);
    if (mapping_) CloseHandle(mapping_);
    view_ = nullptr;
    mapping_ = nullptr;
}

bool VirtualCameraSink::IsConnected() const {
    std::lock_guard guard(lock_);
    return view_ != nullptr;
}

bool VirtualCameraSink::IsInUse() const {
    std::lock_guard guard(lock_);
    if (!view_) return false;
    auto* header = static_cast<SharedHeader*>(view_);
    const uint64_t readTick = static_cast<uint64_t>(InterlockedCompareExchange64(&header->readTick, 0, 0));
    return readTick != 0 && GetTickCount64() - readTick < kIdleMs;
}

void VirtualCameraSink::Send(const uint8_t* bgra, int pitch) {
    std::lock_guard guard(lock_);
    if (!view_) return;
    auto* header = static_cast<SharedHeader*>(view_);
    const uint64_t now = GetTickCount64();
    const uint64_t readTick = static_cast<uint64_t>(InterlockedCompareExchange64(&header->readTick, 0, 0));
    if (readTick == 0 || now - readTick >= kIdleMs) return;  // nobody's watching: save the CPU

    const LONG64 next = InterlockedCompareExchange64(&header->latest, 0, 0) + 1;
    BgraToNv12(bgra, pitch, kWidth, kHeight, SlotPointer(view_, next), kWidth);
    MemoryBarrier();
    InterlockedExchange64(&header->writeTick, static_cast<LONG64>(now));
    InterlockedExchange64(&header->latest, next);
}
