#pragma once

#include <windows.h>

#include <string>

// Installs and removes the StageCam virtual camera. Both need administrator rights once, so the
// app relaunches itself elevated with --install / --uninstall (UAC prompt), like the macOS app's
// system-extension approval.
namespace VirtualCameraInstaller {

// Posted to the window passed to InstallAsync/UninstallAsync: wParam = HRESULT, lParam = 1 for install.
inline constexpr UINT kDoneMessage = WM_APP + 20;

bool IsSupported();  // Windows 11 or later
bool IsInstalled();

void InstallAsync(HWND notify);
void UninstallAsync(HWND notify);
std::wstring Describe(HRESULT hr, bool install);

// Runs in the elevated process. Returns the process exit code (an HRESULT).
int RunElevated(const std::wstring& command);

}  // namespace VirtualCameraInstaller
