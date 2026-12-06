#include "VirtualCameraInstaller.h"

#include <mfapi.h>
#include <mfvirtualcamera.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wrl/client.h>

#include <thread>

#include "../Shared/StageCamShared.h"

using Microsoft::WRL::ComPtr;

namespace {

std::wstring ExeDirectory() {
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring dir(exe);
    dir.resize(dir.find_last_of(L"\\/") + 1);
    return dir;
}

// The Frame Server service can't read DLLs from user folders, so the camera is installed here.
std::wstring InstallDirectory() {
    PWSTR programFiles = nullptr;
    std::wstring dir = L"C:\\Program Files";
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_ProgramFiles, 0, nullptr, &programFiles))) {
        dir = programFiles;
        CoTaskMemFree(programFiles);
    }
    return dir + L"\\StageCam";
}

std::wstring InstalledDllPath() { return InstallDirectory() + L"\\" + StageCam::kSourceDllName; }

// True when StageCam itself was installed (by the setup program) into the camera's folder, so the
// DLL next to the exe is already the one the Frame Server loads and belongs to the setup program.
bool RunningFromInstallDirectory() {
    const std::wstring exeDir = ExeDirectory();
    const std::wstring installDir = InstallDirectory() + L"\\";
    return CompareStringOrdinal(exeDir.c_str(), -1, installDir.c_str(), -1, TRUE) == CSTR_EQUAL;
}

// MFCreateVirtualCamera only exists on Windows 11, so it's looked up at run time.
using CreateVirtualCameraFn = decltype(&::MFCreateVirtualCamera);

CreateVirtualCameraFn LoadCreateVirtualCamera() {
    // Looked up once; the module stays loaded for the life of the process.
    static const CreateVirtualCameraFn fn = [] {
        HMODULE module = LoadLibraryExW(L"mfsensorgroup.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        return module ? reinterpret_cast<CreateVirtualCameraFn>(GetProcAddress(module, "MFCreateVirtualCamera"))
                      : nullptr;
    }();
    return fn;
}

HRESULT CreateVirtualCamera(IMFVirtualCamera** camera) {
    auto create = LoadCreateVirtualCamera();
    if (!create) return HRESULT_FROM_WIN32(ERROR_OLD_WIN_VERSION);
    return create(MFVirtualCameraType_SoftwareCameraSource, MFVirtualCameraLifetime_System,
                  MFVirtualCameraAccess_AllUsers, StageCam::kDeviceName, StageCam::kSourceClsidString, nullptr, 0,
                  camera);
}

HRESULT CallDllExport(const std::wstring& dll, const char* name) {
    HMODULE module = LoadLibraryExW(dll.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!module) return HRESULT_FROM_WIN32(GetLastError());
    using Fn = HRESULT(STDAPICALLTYPE*)();
    auto fn = reinterpret_cast<Fn>(GetProcAddress(module, name));
    const HRESULT hr = fn ? fn() : HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
    FreeLibrary(module);
    return hr;
}

// Moves a DLL that may be loaded by the Frame Server out of the way, to be deleted at reboot.
void MoveAside(const std::wstring& path) {
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) return;
    if (DeleteFileW(path.c_str())) return;
    const std::wstring old = path + L"." + std::to_wstring(GetTickCount64()) + L".old";
    if (MoveFileExW(path.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        MoveFileExW(old.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
    }
}

HRESULT Install() {
    const std::wstring source = ExeDirectory() + StageCam::kSourceDllName;
    if (GetFileAttributesW(source.c_str()) == INVALID_FILE_ATTRIBUTES) return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);

    const std::wstring dir = InstallDirectory();
    const std::wstring target = InstalledDllPath();
    if (!RunningFromInstallDirectory()) {
        CreateDirectoryW(dir.c_str(), nullptr);
        MoveAside(target);
        if (!CopyFileW(source.c_str(), target.c_str(), FALSE)) return HRESULT_FROM_WIN32(GetLastError());
    }

    HRESULT hr = CallDllExport(target, "DllRegisterServer");
    if (FAILED(hr)) return hr;

    hr = MFStartup(MF_VERSION);
    if (FAILED(hr)) return hr;
    ComPtr<IMFVirtualCamera> camera;
    hr = CreateVirtualCamera(&camera);
    if (SUCCEEDED(hr)) hr = camera->Start(nullptr);  // system lifetime: stays registered until removed
    camera.Reset();
    MFShutdown();
    return hr;
}

HRESULT Uninstall() {
    HRESULT hr = MFStartup(MF_VERSION);
    if (SUCCEEDED(hr)) {
        ComPtr<IMFVirtualCamera> camera;
        hr = CreateVirtualCamera(&camera);
        if (SUCCEEDED(hr)) hr = camera->Remove();
        camera.Reset();
        MFShutdown();
    }
    const std::wstring dll = InstalledDllPath();
    if (GetFileAttributesW(dll.c_str()) != INVALID_FILE_ATTRIBUTES) {
        CallDllExport(dll, "DllUnregisterServer");
        // When the setup program installed StageCam here, the DLL is its file: leave it for
        // Reinstall, and for the uninstaller to delete.
        if (!RunningFromInstallDirectory()) {
            MoveAside(dll);
            RemoveDirectoryW(InstallDirectory().c_str());  // only succeeds once it's empty
        }
    }
    return hr;
}

void RunAsync(HWND notify, const wchar_t* argument, bool install) {
    std::thread([notify, arg = std::wstring(argument), install] {
        // ShellExecuteEx needs COM on the calling thread.
        const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        wchar_t exe[MAX_PATH];
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        SHELLEXECUTEINFOW info{sizeof(info)};
        info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
        info.hwnd = notify;
        info.lpVerb = L"runas";
        info.lpFile = exe;
        info.lpParameters = arg.c_str();
        info.nShow = SW_HIDE;
        HRESULT hr = S_OK;
        if (!ShellExecuteExW(&info)) {
            hr = HRESULT_FROM_WIN32(GetLastError());
        } else {
            WaitForSingleObject(info.hProcess, 60'000);
            DWORD code = 0;
            hr = GetExitCodeProcess(info.hProcess, &code) ? static_cast<HRESULT>(code) : E_FAIL;
            if (code == STILL_ACTIVE) hr = HRESULT_FROM_WIN32(ERROR_TIMEOUT);
            CloseHandle(info.hProcess);
        }
        if (SUCCEEDED(com)) CoUninitialize();
        PostMessageW(notify, VirtualCameraInstaller::kDoneMessage, static_cast<WPARAM>(hr), install ? 1 : 0);
    }).detach();
}

}  // namespace

namespace VirtualCameraInstaller {

bool IsSupported() { return LoadCreateVirtualCamera() != nullptr; }

bool IsInstalled() {
    const std::wstring key = std::wstring(L"Software\\Classes\\CLSID\\") + StageCam::kSourceClsidString +
                             L"\\InprocServer32";
    wchar_t path[MAX_PATH] = {};
    DWORD size = sizeof(path);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, key.c_str(), nullptr, RRF_RT_REG_SZ, nullptr, path, &size) != ERROR_SUCCESS) {
        return false;
    }
    return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

void InstallAsync(HWND notify) { RunAsync(notify, L"--install", true); }
void UninstallAsync(HWND notify) { RunAsync(notify, L"--uninstall", false); }

std::wstring Describe(HRESULT hr, bool install) {
    if (SUCCEEDED(hr)) {
        return install ? L"Installed. Pick \u201cStageCam\u201d as the camera in your meeting app. "
                         L"Restart the meeting app if it's already open."
                       : L"The StageCam camera was removed.";
    }
    if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return L"Cancelled. Installing the camera needs administrator approval.";
    if (hr == HRESULT_FROM_WIN32(ERROR_OLD_WIN_VERSION)) return L"The StageCam camera needs Windows 11.";
    if (hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)) return L"StageCamSource.dll is missing next to StageCam.exe.";
    wchar_t buffer[160];
    swprintf_s(buffer, L"%s failed (0x%08X).", install ? L"Install" : L"Remove", static_cast<unsigned>(hr));
    return buffer;
}

int RunElevated(const std::wstring& command) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    HRESULT hr = E_INVALIDARG;
    if (command == L"--install") hr = Install();
    else if (command == L"--uninstall") hr = Uninstall();
    CoUninitialize();
    return static_cast<int>(hr);
}

}  // namespace VirtualCameraInstaller
