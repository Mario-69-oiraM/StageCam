# StageCam

A macOS virtual camera, similar to OBS Virtual Camera. It takes your webcam, replaces your background and lets you put yourself anywhere in the frame. Your whole screen, one window or a dragged region of a display can be the background. The result appears as a camera called **StageCam** in Zoom, Teams, Google Meet, Webex, FaceTime and any other app that lets you pick a camera.

## How it fits together

```
 Webcam ──► Vision person segmentation ──┐
                                         ├─► Core Image compositor (GPU, 1920×1080 @ 30 fps)
 Screen / window / region (SCKit) ───────┘            │                     │
                                                      ▼                     ▼
                                              StageCam app preview   sink stream ──► StageCam Camera Extension ──► Zoom / Teams / Meet
```

* **StageCam.app** (SwiftUI) does all the capture and compositing, and shows the preview and controls.
* **StageCam Camera Extension** (CoreMediaIO system extension) is the virtual camera itself. It's a thin relay: it forwards frames from the app to meeting apps, and shows a "Open the StageCam app" card when the app isn't running.
* There are no third-party dependencies. It uses Vision, ScreenCaptureKit, Core Image and CoreMediaIO.

## Requirements

* macOS 14 Sonoma or later, Apple silicon recommended
* Xcode 15 or later
* A **paid Apple Developer Program** team. System extensions can't be signed with a free account.
* [XcodeGen](https://github.com/yonaskolb/XcodeGen): `brew install xcodegen`

## Build and install

1. Set your signing values. They go in `Local.xcconfig`, which git ignores, so they never reach the repository:
   ```sh
   DEVELOPMENT_TEAM=ABCDE12345 BUNDLE_ID_PREFIX=com.example Scripts/configure.sh
   ```
   `DEVELOPMENT_TEAM` is your 10-character Team ID. `BUNDLE_ID_PREFIX` is a reverse-DNS prefix you own. You can also copy `Local.xcconfig.example` to `Local.xcconfig` and edit it.
2. Generate the project and open it:
   ```sh
   cd StageCam
   xcodegen generate
   open StageCam.xcodeproj
   ```
3. In Xcode, select the **StageCam** scheme and build with ⌘B. Automatic signing registers the App IDs and the app group. If Xcode asks you to enable the *System Extension* capability for the app, accept.
   A Debug build copies itself to **/Applications/StageCam.app**, because macOS only installs camera extensions from apps in /Applications.
4. Launch **/Applications/StageCam.app**. Don't launch the copy inside DerivedData; Xcode's Run button starts that copy. To debug, use *Debug → Attach to Process → StageCam*.
5. Allow **Camera** access when prompted. Then click **Install** under *Virtual camera* and approve it in **System Settings → General → Login Items & Extensions → Camera Extensions**.
6. The status turns green ("Sending to StageCam camera"). In your meeting app, choose **StageCam** as the camera. Quit and reopen Zoom or Teams if the camera isn't listed yet. Browsers need restarting too.
7. The first time you pick **My screen** as the background, macOS asks for **Screen & System Audio Recording** permission. Grant it, then reopen StageCam.

## Using it

| You want to… | Do this |
|---|---|
| Blur or replace your background | *Background → Blur / Solid color / Image* |
| Present your screen with yourself in front of it | *Background → My screen*, then pick a display or window |
| Share only part of a display | *Background → My screen → Select region…*, then drag a rectangle (Esc cancels) |
| Move yourself | Drag in the preview, or use the position buttons (Full, ↘, ↙, Right, Left) |
| Resize yourself | Scroll or pinch on the preview, or use the *Size* slider |
| Reset | Double-click the preview |
| Show as a bubble or box instead of a cut-out | *You → Style → Bubble / Box* |

StageCam keeps running in the menu bar (the ⏺ icon) when you close its window, so your camera stays live. Settings are saved between launches.

Meeting apps usually **mirror your self-view** but send the unmirrored image to everyone else. Leave *Mirror output* off unless text on your screen looks backwards to the other people in the meeting.

## Updating the extension

macOS only replaces an installed camera extension when its version changes. Whenever you change anything in `Extension/`:

1. Bump `CURRENT_PROJECT_VERSION` in `project.yml`, then run `xcodegen generate`.
2. Build, launch from /Applications, and click **Reinstall**.

Changes to the app alone (everything in `App/`) only need a rebuild and relaunch.

## Troubleshooting

```sh
systemextensionsctl list                                    # is the extension installed and enabled?
log stream --predicate 'subsystem == "StageCam.Extension"'  # extension logs
log stream --predicate 'process == "StageCam"'              # app logs (NSLog)
```

* **"Move StageCam.app into /Applications first"**: you launched the build from DerivedData.
* **Install fails with "extension not found"**: check that `/Applications/StageCam.app/Contents/Library/SystemExtensions/` contains a `.systemextension` bundle. If it doesn't, add a *Copy Files* build phase to the StageCam target in Xcode with destination *System Extensions*, containing the extension product.
* **StageCam shows the placeholder card in Zoom**: the app isn't running, or the status dot is orange. Click Reinstall, or check the System Settings approval.
* **Background not removed**: set *Style* to *Cut-out*, and try *Cut-out quality → Accurate* if the edges flicker.
* **Screen background is black**: grant screen recording permission, then reopen StageCam.

## Files

```
project.yml / Config.xcconfig       XcodeGen project definition and your signing settings
Shared/StageCamConfig.swift         Device UUID, resolution and frame rate shared by both targets
Extension/                          The CoreMediaIO camera extension (source + sink streams)
App/StageCamApp.swift               App entry, window and menu-bar extra
App/AppModel.swift                  UI state, permissions, wiring
App/Pipeline.swift                  Per-frame processing loop
App/CameraCapture.swift             AVFoundation webcam input (skips the StageCam camera itself)
App/PersonSegmenter.swift           Vision person segmentation
App/ScreenCapture.swift             ScreenCaptureKit display / window / region capture
App/Compositor.swift                Core Image compositing and GPU rendering
App/VirtualCameraSink.swift         Sends frames into the extension's sink stream
App/ExtensionInstaller.swift        Installs / removes the system extension
App/RegionSelector.swift            Drag-to-select region overlay
App/PreviewView.swift, ContentView  Preview and controls
```

## Windows

The Windows version is in [`Windows/`](Windows/README.md). It has the same features and controls, built on Windows' own frameworks:

* **Virtual camera**: a Media Foundation media-source DLL registered with Windows 11's `MFCreateVirtualCamera`, the equivalent of the Camera Extension.
* **Capture**: Media Foundation for the webcam, and `Windows.Graphics.Capture` for screens, windows and regions.
* **Segmentation**: MediaPipe selfie segmentation as an ONNX model, run by ONNX Runtime with DirectML.
* **Compositing**: Direct2D effects on Direct3D 11.

See [Windows/README.md](Windows/README.md) to build and install it.

## Contributing

This repository is private. Invited collaborators send every change as a pull request; nobody pushes to `main` directly. See [CONTRIBUTING.md](CONTRIBUTING.md).

## License

StageCam is proprietary software. All rights reserved. It is **not** open source. You may not use, copy, clone, fork, modify or distribute it without written permission from the copyright holder. See [LICENSE](LICENSE) for the full terms.
