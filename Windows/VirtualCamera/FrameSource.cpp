#include "FrameSource.h"

#include <sddl.h>

#include "../Shared/StageCamShared.h"

using namespace StageCam;

FrameSource::FrameSource() = default;

FrameSource::~FrameSource() {
    if (view_) UnmapViewOfFile(view_);
    if (mapping_) CloseHandle(mapping_);
}

bool FrameSource::EnsureMapping() {
    if (view_) return true;

    // Everyone (and app containers) may read and write; low integrity processes too. The app runs
    // as the signed-in user, while this DLL runs inside the Frame Server service.
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:(A;;GA;;;WD)(A;;GA;;;AC)(A;;GA;;;SY)S:(ML;;NW;;;LW)", SDDL_REVISION_1, &sd, nullptr)) {
        return false;
    }
    SECURITY_ATTRIBUTES sa{sizeof(sa), sd, FALSE};
    HANDLE mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE, 0, kSharedMemoryBytes,
                                        kSharedMemoryName);
    const bool existed = GetLastError() == ERROR_ALREADY_EXISTS;
    LocalFree(sd);
    if (!mapping) return false;

    void* view = MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, kSharedMemoryBytes);
    if (!view) {
        CloseHandle(mapping);
        return false;
    }

    auto* header = static_cast<SharedHeader*>(view);
    if (!existed || header->magic != kMagic) {
        std::memset(header, 0, sizeof(SharedHeader));
        header->version = kVersion;
        header->width = kWidth;
        header->height = kHeight;
        header->frameBytes = kFrameBytes;
        header->slotCount = kSlotCount;
        MemoryBarrier();
        header->magic = kMagic;
    }
    mapping_ = mapping;
    view_ = view;
    return true;
}

void FrameSource::CopyCurrentFrame(uint8_t* dst, int pitch) {
    std::lock_guard guard(lock_);
    const uint64_t now = GetTickCount64();

    if (EnsureMapping()) {
        auto* header = static_cast<SharedHeader*>(view_);
        InterlockedExchange64(&header->readTick, static_cast<LONG64>(now));

        const LONG64 sequence = InterlockedCompareExchange64(&header->latest, 0, 0);
        const uint64_t writeTick = static_cast<uint64_t>(InterlockedCompareExchange64(&header->writeTick, 0, 0));
        if (sequence > 0 && now - writeTick < kStaleFrameMs) {
            // Copy out first, then check the app hasn't lapped us and overwritten that slot.
            scratch_.resize(kFrameBytes);
            std::memcpy(scratch_.data(), SlotPointer(view_, sequence), kFrameBytes);
            const LONG64 after = InterlockedCompareExchange64(&header->latest, 0, 0);
            if (after - sequence < static_cast<LONG64>(kSlotCount) - 1) {
                CopyNv12(scratch_.data(), kWidth, kHeight, dst, pitch);
                return;
            }
            // Lapped: the newest slot is complete, so use that instead.
            std::memcpy(scratch_.data(), SlotPointer(view_, after), kFrameBytes);
            CopyNv12(scratch_.data(), kWidth, kHeight, dst, pitch);
            return;
        }
    }

    const auto& card = Placeholder();
    CopyNv12(card.data(), kWidth, kHeight, dst, pitch);
}

// The card meeting apps show when StageCam isn't running: "Open the StageCam app".
const std::vector<uint8_t>& FrameSource::Placeholder() {
    if (!placeholder_.empty()) return placeholder_;

    const int w = static_cast<int>(kWidth), h = static_cast<int>(kHeight);
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = w;
    info.bmiHeader.biHeight = -h;  // top-down
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    placeholder_.resize(kFrameBytes);

    if (dc && bitmap && bits) {
        HGDIOBJ oldBitmap = SelectObject(dc, bitmap);
        RECT all{0, 0, w, h};
        HBRUSH background = CreateSolidBrush(RGB(31, 36, 46));
        FillRect(dc, &all, background);
        DeleteObject(background);

        // A simple camera glyph above the text.
        HBRUSH glyph = CreateSolidBrush(RGB(92, 104, 125));
        HGDIOBJ oldBrush = SelectObject(dc, glyph);
        HGDIOBJ oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
        RoundRect(dc, w / 2 - 110, h / 2 - 250, w / 2 + 50, h / 2 - 130, 36, 36);
        POINT lens[3] = {{w / 2 + 60, h / 2 - 190}, {w / 2 + 120, h / 2 - 235}, {w / 2 + 120, h / 2 - 145}};
        Polygon(dc, lens, 3);
        SelectObject(dc, oldPen);
        SelectObject(dc, oldBrush);
        DeleteObject(glyph);

        SetBkMode(dc, TRANSPARENT);
        auto text = [&](const wchar_t* s, int size, int weight, COLORREF color, int top) {
            HFONT font = CreateFontW(-size, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                     CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe UI");
            HGDIOBJ oldFont = SelectObject(dc, font);
            SetTextColor(dc, color);
            RECT r{0, top, w, top + size * 2};
            DrawTextW(dc, s, -1, &r, DT_CENTER | DT_SINGLELINE | DT_NOPREFIX);
            SelectObject(dc, oldFont);
            DeleteObject(font);
        };
        text(L"StageCam", 72, FW_SEMIBOLD, RGB(235, 238, 245), h / 2 - 80);
        text(L"Open the StageCam app to start the camera.", 40, FW_NORMAL, RGB(160, 170, 188), h / 2 + 30);

        GdiFlush();
        StageCam::BgraToNv12(static_cast<const uint8_t*>(bits), w * 4, w, h, placeholder_.data(), w);
        SelectObject(dc, oldBitmap);
    } else {
        // Couldn't draw (no GDI): mid-grey.
        std::memset(placeholder_.data(), 0x60, kWidth * kHeight);
        std::memset(placeholder_.data() + kWidth * kHeight, 0x80, kWidth * kHeight / 2);
    }
    if (bitmap) DeleteObject(bitmap);
    if (dc) DeleteDC(dc);
    return placeholder_;
}
