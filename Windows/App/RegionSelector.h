#pragma once

#include <windows.h>

#include <optional>

// A full-screen overlay where you drag a rectangle to pick the part of a display to share, like the
// Snipping Tool. Esc cancels. Runs a modal loop and returns the rectangle in pixels relative to the
// display's top-left corner, or nothing if cancelled.
std::optional<RECT> SelectRegion(HWND owner, const RECT& monitorRect);
