import Foundation
import ScreenCaptureKit
import CoreMedia

enum ScreenSourceID: Hashable {
    case display(CGDirectDisplayID)
    case window(CGWindowID)
}

struct ScreenSourceInfo: Identifiable, Hashable {
    let id: ScreenSourceID
    let name: String
}

enum ScreenCaptureError: LocalizedError {
    case sourceNotFound
    var errorDescription: String? { "That screen or window is no longer available." }
}

/// Captures a whole display, a region of a display, or a single window with ScreenCaptureKit.
/// Only the most recent frame is kept; the compositor pulls it when it needs it.
final class ScreenCapture: NSObject, SCStreamOutput, SCStreamDelegate {
    private var stream: SCStream?
    private let queue = DispatchQueue(label: "StageCam.screen", qos: .userInteractive)
    private let lock = NSLock()
    private var latest: CVPixelBuffer?

    var onError: ((Error) -> Void)?

    var latestFrame: CVPixelBuffer? {
        lock.lock(); defer { lock.unlock() }
        return latest
    }

    static func loadSources() async throws -> [ScreenSourceInfo] {
        let content = try await SCShareableContent.excludingDesktopWindows(true, onScreenWindowsOnly: true)
        let myBundle = Bundle.main.bundleIdentifier

        let displays = content.displays.enumerated().map { index, d in
            ScreenSourceInfo(id: .display(d.displayID),
                             name: "Display \(index + 1)  (\(d.width)×\(d.height))")
        }
        let windows = content.windows
            .filter { w in
                w.windowLayer == 0 && w.frame.width > 120 && w.frame.height > 80
                    && w.owningApplication?.bundleIdentifier != myBundle
                    && !(w.title ?? "").isEmpty
            }
            .sorted { ($0.owningApplication?.applicationName ?? "") < ($1.owningApplication?.applicationName ?? "") }
            .map { w in
                ScreenSourceInfo(id: .window(w.windowID),
                                 name: "\(w.owningApplication?.applicationName ?? "App") — \(w.title ?? "")")
            }
        return displays + windows
    }

    /// - Parameter region: for displays only — a rectangle in display points, top-left origin.
    func start(source: ScreenSourceID, region: CGRect?) async throws {
        await stop()

        let content = try await SCShareableContent.excludingDesktopWindows(false, onScreenWindowsOnly: true)
        let config = SCStreamConfiguration()
        let filter: SCContentFilter
        var pixelSize: CGSize

        switch source {
        case .display(let displayID):
            guard let display = content.displays.first(where: { $0.displayID == displayID }) else {
                throw ScreenCaptureError.sourceNotFound
            }
            // Leave StageCam's own window out of the capture so the preview can't capture itself.
            let mine = content.applications.filter { $0.bundleIdentifier == Bundle.main.bundleIdentifier }
            filter = SCContentFilter(display: display, excludingApplications: mine, exceptingWindows: [])
            let scale = CGFloat(filter.pointPixelScale)
            if let region, region.width >= 10, region.height >= 10 {
                config.sourceRect = region
                pixelSize = CGSize(width: region.width * scale, height: region.height * scale)
            } else {
                pixelSize = CGSize(width: CGFloat(display.width) * scale, height: CGFloat(display.height) * scale)
            }

        case .window(let windowID):
            guard let window = content.windows.first(where: { $0.windowID == windowID }) else {
                throw ScreenCaptureError.sourceNotFound
            }
            filter = SCContentFilter(desktopIndependentWindow: window)
            let scale = CGFloat(filter.pointPixelScale)
            pixelSize = CGSize(width: window.frame.width * scale, height: window.frame.height * scale)
        }

        // The output is 1080p, so anything much larger than 2560 wide is wasted work.
        let maxWidth: CGFloat = 2560
        if pixelSize.width > maxWidth {
            pixelSize = CGSize(width: maxWidth, height: pixelSize.height * maxWidth / pixelSize.width)
        }
        config.width = max(2, Int(pixelSize.width.rounded()))
        config.height = max(2, Int(pixelSize.height.rounded()))
        config.minimumFrameInterval = CMTime(value: 1, timescale: 30)
        config.pixelFormat = kCVPixelFormatType_32BGRA
        config.showsCursor = true
        config.queueDepth = 5

        let newStream = SCStream(filter: filter, configuration: config, delegate: self)
        try newStream.addStreamOutput(self, type: .screen, sampleHandlerQueue: queue)
        try await newStream.startCapture()
        stream = newStream
    }

    func stop() async {
        if let stream {
            try? await stream.stopCapture()
        }
        stream = nil
        lock.lock(); latest = nil; lock.unlock()
    }

    // MARK: SCStreamOutput

    func stream(_ stream: SCStream, didOutputSampleBuffer sampleBuffer: CMSampleBuffer, of type: SCStreamOutputType) {
        guard type == .screen, sampleBuffer.isValid,
              let attachments = CMSampleBufferGetSampleAttachmentsArray(sampleBuffer, createIfNecessary: false) as? [[SCStreamFrameInfo: Any]],
              let rawStatus = attachments.first?[.status] as? Int,
              let status = SCFrameStatus(rawValue: rawStatus),
              status == .complete,
              let pixelBuffer = sampleBuffer.imageBuffer
        else { return }
        lock.lock(); latest = pixelBuffer; lock.unlock()
    }

    // MARK: SCStreamDelegate

    func stream(_ stream: SCStream, didStopWithError error: Error) {
        onError?(error)
    }
}
