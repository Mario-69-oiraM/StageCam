import SwiftUI
import AVFoundation
import AppKit

@MainActor
final class AppModel: ObservableObject {
    let pipeline = Pipeline()
    private let installer = ExtensionInstaller()
    private let regionSelector = RegionSelector()
    private var pollTimer: Timer?

    @Published var settings: CompositionSettings {
        didSet {
            pipeline.settings = settings
            settings.save()
            if settings.background != oldValue.background { updateScreenCapture() }
        }
    }

    @Published var preview: CGImage?
    @Published var outputFPS: Double = 0

    @Published var cameras: [CameraInfo] = []
    @Published var selectedCameraID: String? {
        didSet {
            UserDefaults.standard.set(selectedCameraID, forKey: "StageCam.camera")
            pipeline.camera.start(deviceID: selectedCameraID)
        }
    }

    @Published var screenSources: [ScreenSourceInfo] = []
    @Published var screenSource: ScreenSourceID? { didSet { if screenSource != oldValue { updateScreenCapture() } } }
    @Published var screenRegion: CGRect? { didSet { if screenRegion != oldValue { updateScreenCapture() } } }
    @Published var screenError: String?

    @Published var extensionStatus = "Checking for the StageCam camera…"
    @Published var cameraConnected = false
    @Published var cameraPermissionDenied = false

    init() {
        settings = CompositionSettings.load()
        selectedCameraID = UserDefaults.standard.string(forKey: "StageCam.camera")
        pipeline.settings = settings

        pipeline.onPreview = { [weak self] image in
            Task { @MainActor in self?.preview = image }
        }
        pipeline.onStats = { [weak self] fps in
            Task { @MainActor in self?.outputFPS = fps }
        }
        pipeline.screen.onError = { [weak self] error in
            Task { @MainActor in self?.screenError = error.localizedDescription }
        }
        installer.onStatus = { [weak self] status in
            Task { @MainActor in self?.extensionStatus = status }
        }
    }

    func start() async {
        let granted = await AVCaptureDevice.requestAccess(for: .video)
        cameraPermissionDenied = !granted
        refreshCameras()
        pipeline.camera.start(deviceID: selectedCameraID)
        startPollingVirtualCamera()
        await refreshScreenSources()
        updateScreenCapture()
    }

    // MARK: Cameras

    func refreshCameras() {
        cameras = CameraCapture.availableCameras()
        if let id = selectedCameraID, !cameras.contains(where: { $0.id == id }) {
            selectedCameraID = nil
        }
    }

    // MARK: Virtual camera

    func installVirtualCamera() { installer.install() }

    func uninstallVirtualCamera() {
        pipeline.sink.disconnect()
        cameraConnected = false
        installer.uninstall()
    }

    private func startPollingVirtualCamera() {
        pollVirtualCamera()
        pollTimer = Timer.scheduledTimer(withTimeInterval: 2, repeats: true) { [weak self] _ in
            Task { @MainActor in self?.pollVirtualCamera() }
        }
    }

    private func pollVirtualCamera() {
        let connected = pipeline.sink.connectIfAvailable()
        if connected != cameraConnected {
            cameraConnected = connected
            extensionStatus = connected
                ? "Live: meeting apps can pick “StageCam” as their camera."
                : "The StageCam camera isn't installed yet. Click Install."
        } else if !connected && extensionStatus.hasPrefix("Checking") {
            extensionStatus = "The StageCam camera isn't installed yet. Click Install."
        }
    }

    // MARK: Screen

    func refreshScreenSources() async {
        do {
            screenSources = try await ScreenCapture.loadSources()
            screenError = nil
            if screenSource == nil || !screenSources.contains(where: { $0.id == screenSource }) {
                screenSource = screenSources.first?.id
            }
        } catch {
            screenError = "Allow screen recording for StageCam in System Settings → Privacy & Security → Screen & System Audio Recording, then reopen StageCam."
        }
    }

    var canSelectRegion: Bool {
        if case .display = screenSource { return true }
        return false
    }

    func selectRegion() {
        guard case .display(let displayID) = screenSource else { return }
        Task {
            if let rect = await regionSelector.select(on: displayID) {
                screenRegion = rect
            }
        }
    }

    func clearRegion() { screenRegion = nil }

    private func updateScreenCapture() {
        let wantsScreen = settings.background == .screen
        let source = screenSource
        let region: CGRect?
        if case .display = source { region = screenRegion } else { region = nil }
        Task {
            if wantsScreen, let source {
                do {
                    try await pipeline.screen.start(source: source, region: region)
                    screenError = nil
                } catch {
                    screenError = error.localizedDescription
                }
            } else {
                await pipeline.screen.stop()
            }
        }
    }

    // MARK: Positioning

    func move(by delta: CGSize) {
        var c = settings.personCenter
        c.x = min(1.2, max(-0.2, c.x + delta.width))
        c.y = min(1.2, max(-0.2, c.y + delta.height))
        settings.personCenter = c
    }

    func zoom(by factor: Double) {
        settings.personScale = min(1.6, max(0.12, settings.personScale * factor))
    }

    func apply(_ preset: LayoutPreset) {
        settings.personScale = preset.scale
        settings.personCenter = preset.center
    }

    func chooseBackgroundImage() {
        let panel = NSOpenPanel()
        panel.allowedContentTypes = [.image]
        panel.allowsMultipleSelection = false
        if panel.runModal() == .OK, let url = panel.url {
            settings.backgroundImagePath = url.path
            settings.background = .image
        }
    }
}
