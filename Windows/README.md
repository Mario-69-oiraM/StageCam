# StageCam for Windows

The Windows version of StageCam. It does what the Mac app does. It takes your webcam, replaces your background and lets you put yourself anywhere in the frame. The background can be your whole screen, one window or a dragged region of a display. The result appears as a camera called **StageCam** in Zoom, Teams, Google Meet, Webex and any other app that lets you pick a camera.

## How it fits together

```
 Webcam (Media Foundation) ──► ONNX selfie segmentation (DirectML GPU) ──┐
                                                                        ├─► Direct2D compositor (GPU, 1920×1080)
 Screen / window / region (Windows.Graphics.Capture) ───────────────────┘          │                 │
                                                                                   ▼                 ▼
                                                                         StageCam preview   shared memory (NV12)
                                                                                                     │
                                          Zoom / Teams / Meet ◄── StageCam virtual camera ◄──────────┘
                                                                  (StageCamSource.dll in the
                                                                   Windows Camera Frame Server)
```

| macOS | Windows |
|---|---|
| SwiftUI app | Win32 app (`App/`) |
| CoreMediaIO camera extension | Media Foundation media source DLL registered with `MFCreateVirtualCamera` (`VirtualCamera/`) |
| Extension sink stream | Named shared memory `Global\StageCamFrames`, which the DLL creates and the app writes into |
| AVFoundation | Media Foundation source reader |
| Vision person segmentation | MediaPipe selfie segmentation (ONNX), run by ONNX Runtime + DirectML, with CPU fallback |
| ScreenCaptureKit | Windows.Graphics.Capture |
| Core Image | Direct2D effects on Direct3D 11 |
| Menu bar extra | Notification-area (tray) icon |
| UserDefaults | `%APPDATA%\StageCam\settings.ini` |

## Requirements

* **Windows 11** (the virtual camera API, `MFCreateVirtualCamera`, is Windows 11 only). On Windows 10 the app and its preview still run, but no camera appears in other apps.
* Visual Studio 2022 with the *Desktop development with C++* workload, which includes MSVC, the Windows 11 SDK (10.0.22621 or later) and CMake.
* Internet access on the first build. CMake downloads ONNX Runtime 1.24.4 (DirectML), DirectML 1.15.4 and the segmentation model. Each download is pinned by its SHA-256 hash.

No paid developer account or code signing is needed for local use.

## Build

From a *Developer PowerShell for VS 2022*:

```powershell
cd StageCam\Windows
cmake -S . -B build -G "Visual Studio 17 2022" -A x64     # use -A ARM64 on Arm PCs
cmake --build build --config Release
```

`build\Release\` then contains everything StageCam needs:

```
StageCam.exe
StageCamSource.dll                 the virtual camera
onnxruntime.dll, onnxruntime_providers_shared.dll, DirectML.dll
models\selfie_segmentation.onnx
```

You can also open the folder in Visual Studio (*File → Open → Folder*) and build the **StageCam** target.

### Building on GitHub

`.github/workflows/windows.yml` builds x64 and ARM64 on every push or pull request that touches `Windows/`, and can be run by hand from the **Actions** tab. Each run checks that all the files above were produced and uploads them as `StageCam-windows-x64` and `StageCam-windows-ARM64` artifacts. These builds are unsigned, so SmartScreen will warn when you first run them.

## Setup program

The easiest way to install is `StageCam-<version>-Setup-x64.exe`, or `-arm64.exe` on Arm PCs. GitHub Actions builds both: they're the **StageCam-Setup-x64** and **StageCam-Setup-ARM64** artifacts of each run. The setup program:

* installs StageCam into `C:\Program Files\StageCam\` and registers the StageCam camera, so you don't need the app's **Install** button;
* adds StageCam to the Start menu, with optional desktop and start-at-sign-in shortcuts;
* closes a running StageCam before upgrading it;
* removes the camera again when you uninstall from *Settings → Apps*. Your settings in `%APPDATA%\StageCam` are kept.

It needs Windows 11 and administrator approval. To build it yourself, install [Inno Setup 6.3+](https://jrsoftware.org/isinfo.php), build the app as above, then run:

```powershell
iscc /DArch=x64 Installer\StageCam.iss      # or /DArch=arm64
```

The installer is written to `build\installer\`. It isn't code-signed, so SmartScreen warns on first run: click **More info → Run anyway**.

## Install and use

If you used the setup program, start StageCam from the Start menu and skip step 3.

1. Run `build\Release\StageCam.exe`.
2. If Windows asks, allow camera access: *Settings → Privacy & security → Camera*, with **Let desktop apps access your camera** turned on.
3. Under *Virtual camera*, click **Install** and approve the administrator prompt. This copies `StageCamSource.dll` to `C:\Program Files\StageCam\` and registers the StageCam camera for all users. The Frame Server service can't load DLLs from your user folders, which is why it needs administrator rights.
4. In your meeting app, choose **StageCam** as the camera. Restart the meeting app, or your browser, if the camera isn't listed yet.
5. The dot under the preview shows the status:
   * **orange**: the camera isn't installed
   * **blue**: installed, but no app is using it
   * **green**: sending to a meeting app ("Sending to StageCam camera")

The controls match the Mac app:

| You want to… | Do this |
|---|---|
| Blur or replace your background | *Background → Blur / Solid color / Image* |
| Present your screen with yourself in front of it | *Background → My screen*, then pick a display or window |
| Share only part of a display | *Background → My screen → Select region…*, then drag a rectangle (Esc or right-click cancels) |
| Move yourself | Drag in the preview, or use the position buttons (Full, ↘, ↙, Right, Left) |
| Resize yourself | Scroll on the preview (a touchpad pinch works too), or use the *Size* slider |
| Reset | Double-click the preview |
| Show as a bubble or box instead of a cut-out | *You → Style → Bubble / Box* |

Closing the window keeps StageCam running in the notification area, so your camera stays live. Right-click the tray icon to change the background or position, or to quit. Settings are saved between launches.

StageCam's own window is excluded from screen capture, so sharing a display never shows the preview inside itself. Windows 11 draws no yellow capture border. On older builds it may.

Meeting apps usually mirror your self-view but send the unmirrored image to everyone else. Leave *Mirror output* off unless text on your screen looks backwards to the other people in the meeting.

## Updating the camera DLL

The Frame Server keeps using a loaded copy of `StageCamSource.dll` until no app is using the camera. After changing anything in `VirtualCamera/` or `Shared/`:

1. Rebuild, then click **Reinstall** in StageCam.
2. Quit every app that uses the camera. If the old version is still loaded, restart the *Windows Camera Frame Server* service, or restart Windows.

If you change the shared-memory layout in `Shared/StageCamShared.h`, bump `kVersion`. The app then refuses to talk to an older camera instead of writing garbage into it.

Changes to `App/` only need a rebuild and relaunch.

## Removing

Click **Remove** in StageCam and approve the prompt. That unregisters the camera and deletes `C:\Program Files\StageCam\`. If the DLL is still in use, it is deleted at the next restart.

## Troubleshooting

* **StageCam isn't listed in the meeting app**: click Reinstall, then restart the meeting app. Browsers need a full restart, including background processes.
* **The meeting app shows "Open the StageCam app to start the camera"**: StageCam isn't running, or the dot is orange. Start StageCam.
* **Background not removed**: check that *Style* is *Cut-out*. If a red message under *Cut-out quality* says the model is missing, rebuild; CMake downloads it. On PCs without a DirectX 12 GPU, segmentation runs on the CPU. Pick *Fast* if the frame rate drops.
* **"Camera access is off"**: turn on *Let desktop apps access your camera* in Windows Settings.
* **Webcam in use**: on Windows, only one app can usually open a webcam at a time. Close other camera apps. In your meeting app, choose **StageCam** rather than the real webcam.
* **Screen background is black**: the window might be minimised, or protected content (DRM video) is blanked by Windows.

Diagnostics:

```powershell
# Is the camera registered?
reg query "HKLM\Software\Classes\CLSID\{36403D13-FE73-43F9-A49D-CD275555EDE8}\InprocServer32"
# Restart the Frame Server so a new DLL is loaded (admin)
Restart-Service FrameServer
```

## Files

```
CMakeLists.txt                     Build, and the pinned downloads
Shared/StageCamShared.h            CLSID, resolution, shared-memory layout, BGRA→NV12, shared by both binaries
VirtualCamera/SourceActivate.cpp   COM class the Frame Server creates (IMFActivate)
VirtualCamera/MediaSource.*        The media source and its NV12 stream, paced at 30 fps
VirtualCamera/FrameSource.*        Reads frames from shared memory and draws the "Open the StageCam app" card
VirtualCamera/dllmain.cpp          DLL exports and COM registration
App/main.cpp                       Window, controls, tray icon, app state
App/Pipeline.*                     Per-frame processing on the capture thread
App/CameraCapture.*                Media Foundation webcam input (skips the StageCam camera itself)
App/PersonSegmenter.*              ONNX Runtime person segmentation
App/ScreenCapture.*                Windows.Graphics.Capture display / window / region capture
App/RegionSelector.*               Drag-to-select region overlay
App/Compositor.*                   Direct2D compositing on the GPU
App/PreviewView.*                  The live preview: drag, scroll and double-click
App/VirtualCameraSink.*            Writes frames into the camera's shared memory
App/VirtualCameraInstaller.*       Elevated install / remove of the camera
App/Settings.*                     Saved settings and layout presets
Installer/StageCam.iss             Inno Setup script for the setup program
```
