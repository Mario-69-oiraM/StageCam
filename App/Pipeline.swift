import Foundation
import CoreVideo
import CoreGraphics
import QuartzCore

/// Camera frame → segmentation → composite → virtual camera (+ preview).
/// Everything heavy runs on `processingQueue`; the camera's frame rate drives the output.
final class Pipeline {
    let processingQueue = DispatchQueue(label: "StageCam.processing", qos: .userInteractive)
    let camera: CameraCapture
    let screen = ScreenCapture()
    let segmenter = PersonSegmenter()
    let compositor = Compositor()
    let sink = VirtualCameraSink()

    /// Called on an arbitrary queue with a half-size preview, about 15 times a second.
    var onPreview: ((CGImage) -> Void)?
    /// Called about once a second with the output frame rate.
    var onStats: ((Double) -> Void)?

    private let settingsLock = NSLock()
    private var _settings = CompositionSettings()
    var settings: CompositionSettings {
        get { settingsLock.lock(); defer { settingsLock.unlock() }; return _settings }
        set { settingsLock.lock(); _settings = newValue; settingsLock.unlock() }
    }

    private var lastPreviewTime: CFTimeInterval = 0
    private var frameCount = 0
    private var statsWindowStart: CFTimeInterval = CACurrentMediaTime()

    init() {
        camera = CameraCapture(frameQueue: processingQueue)
        camera.onFrame = { [weak self] pixelBuffer in
            self?.process(pixelBuffer)
        }
    }

    private func process(_ cameraBuffer: CVPixelBuffer) {
        let s = settings
        let needsMask = s.background != .original && s.personStyle == .cutout
        segmenter.quality = s.quality
        let mask = needsMask ? segmenter.mask(for: cameraBuffer) : nil
        let screenFrame = s.background == .screen ? screen.latestFrame : nil

        let image = compositor.compose(camera: cameraBuffer, mask: mask, screen: screenFrame, settings: s)
        guard let output = compositor.render(image) else { return }
        sink.send(output)

        let now = CACurrentMediaTime()
        if now - lastPreviewTime > 1.0 / 15.0, let preview = compositor.previewImage(from: output) {
            lastPreviewTime = now
            onPreview?(preview)
        }

        frameCount += 1
        if now - statsWindowStart >= 1 {
            onStats?(Double(frameCount) / (now - statsWindowStart))
            frameCount = 0
            statsWindowStart = now
        }
    }
}
