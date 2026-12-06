import Foundation
import CoreMediaIO
import CoreMedia
import CoreVideo
import CoreText
import IOKit.audio
import os.log

private let log = OSLog(subsystem: "StageCam.Extension", category: "camera")

// The virtual camera has two streams:
//   • source — what Zoom / Teams / Meet read from (the "camera")
//   • sink   — what the StageCam app writes composited frames into
// Frames arriving on the sink are forwarded to the source. When the app is not
// running, the source shows a placeholder card instead.

// MARK: - Device

final class DeviceSource: NSObject, CMIOExtensionDeviceSource {
    private(set) var device: CMIOExtensionDevice!
    private var sourceStream: SourceStream!
    private var sinkStream: SinkStream!

    private var formatDescription: CMFormatDescription!
    private var bufferPool: CVPixelBufferPool!

    private let queue = DispatchQueue(label: "StageCam.Extension.frames", qos: .userInteractive)
    private var timer: DispatchSourceTimer?

    // All of the following are only touched on `queue`.
    private var sourceClients = 0
    private var sinkClient: CMIOExtensionClient?
    private var consumeInFlight = false
    private var lastSinkFrameNs: UInt64 = 0
    private var lastPlaceholderNs: UInt64 = 0
    private var placeholderBuffer: CVPixelBuffer?

    private let frameIntervalNs = UInt64(1_000_000_000 / Int64(StageCamConfig.frameRate))

    init(localizedName: String) {
        super.init()
        device = CMIOExtensionDevice(localizedName: localizedName,
                                     deviceID: StageCamConfig.deviceUUID,
                                     legacyDeviceID: nil,
                                     source: self)

        CMVideoFormatDescriptionCreate(allocator: kCFAllocatorDefault,
                                       codecType: kCVPixelFormatType_32BGRA,
                                       width: StageCamConfig.width,
                                       height: StageCamConfig.height,
                                       extensions: nil,
                                       formatDescriptionOut: &formatDescription)

        let attributes: NSDictionary = [
            kCVPixelBufferWidthKey: StageCamConfig.width,
            kCVPixelBufferHeightKey: StageCamConfig.height,
            kCVPixelBufferPixelFormatTypeKey: kCVPixelFormatType_32BGRA,
            kCVPixelBufferIOSurfacePropertiesKey: [:] as NSDictionary
        ]
        CVPixelBufferPoolCreate(kCFAllocatorDefault, nil, attributes, &bufferPool)

        let frameDuration = CMTime(value: 1, timescale: StageCamConfig.frameRate)
        let format = CMIOExtensionStreamFormat(formatDescription: formatDescription,
                                               maxFrameDuration: frameDuration,
                                               minFrameDuration: frameDuration,
                                               validFrameDurations: nil)

        sourceStream = SourceStream(localizedName: "StageCam Video",
                                    streamID: StageCamConfig.sourceStreamUUID,
                                    format: format, deviceSource: self)
        sinkStream = SinkStream(localizedName: "StageCam Input",
                                streamID: StageCamConfig.sinkStreamUUID,
                                format: format, deviceSource: self)
        do {
            // Order matters: the app looks for the sink as the second stream.
            try device.addStream(sourceStream.stream)
            try device.addStream(sinkStream.stream)
        } catch {
            fatalError("StageCam: failed to add streams: \(error.localizedDescription)")
        }
    }

    // MARK: Device properties

    var availableProperties: Set<CMIOExtensionProperty> {
        [.deviceTransportType, .deviceModel]
    }

    func deviceProperties(forProperties properties: Set<CMIOExtensionProperty>) throws -> CMIOExtensionDeviceProperties {
        let props = CMIOExtensionDeviceProperties(dictionary: [:])
        if properties.contains(.deviceTransportType) {
            props.transportType = kIOAudioDeviceTransportTypeVirtual
        }
        if properties.contains(.deviceModel) {
            props.model = "StageCam Virtual Camera"
        }
        return props
    }

    func setDeviceProperties(_ deviceProperties: CMIOExtensionDeviceProperties) throws {}

    // MARK: Source (meeting app side)

    func sourceStarted() {
        queue.async {
            self.sourceClients += 1
            self.ensureTimer()
        }
    }

    func sourceStopped() {
        queue.async {
            self.sourceClients = max(0, self.sourceClients - 1)
            self.stopTimerIfIdle()
        }
    }

    // MARK: Sink (StageCam app side)

    func sinkStarted(client: CMIOExtensionClient) {
        queue.async {
            self.sinkClient = client
            self.ensureTimer()
        }
    }

    func sinkStopped() {
        queue.async {
            self.sinkClient = nil
            self.stopTimerIfIdle()
        }
    }

    // MARK: Frame pump

    private func ensureTimer() {
        guard timer == nil else { return }
        let t = DispatchSource.makeTimerSource(flags: .strict, queue: queue)
        // Tick at 2× the frame rate so the sink queue is drained promptly.
        t.schedule(deadline: .now(), repeating: .nanoseconds(Int(frameIntervalNs / 2)), leeway: .milliseconds(1))
        t.setEventHandler { [weak self] in self?.tick() }
        t.resume()
        timer = t
    }

    private func stopTimerIfIdle() {
        guard sourceClients == 0, sinkClient == nil else { return }
        timer?.cancel()
        timer = nil
    }

    private func tick() {
        if let client = sinkClient, !consumeInFlight {
            consumeInFlight = true
            sinkStream.stream.consumeSampleBuffer(from: client) { [weak self] sampleBuffer, sequence, _, _, _ in
                guard let self else { return }
                self.queue.async {
                    self.consumeInFlight = false
                    guard let sampleBuffer else { return }
                    let now = Self.hostTimeNs()
                    self.lastSinkFrameNs = now
                    if self.sourceClients > 0 {
                        self.sourceStream.stream.send(sampleBuffer, discontinuity: [], hostTimeInNanoseconds: now)
                    }
                    let output = CMIOExtensionScheduledOutput(sequenceNumber: sequence, hostTimeInNanoseconds: now)
                    self.sinkStream.stream.notifyScheduledOutputChanged(output)
                }
            }
        }

        // No fresh frames from the app: show the placeholder card.
        let now = Self.hostTimeNs()
        guard sourceClients > 0,
              now &- lastSinkFrameNs > 500_000_000,
              now &- lastPlaceholderNs >= frameIntervalNs else { return }
        lastPlaceholderNs = now
        sendPlaceholder(at: now)
    }

    private func sendPlaceholder(at hostNs: UInt64) {
        if placeholderBuffer == nil { placeholderBuffer = makePlaceholder() }
        guard let pixelBuffer = placeholderBuffer else { return }

        var timing = CMSampleTimingInfo(duration: CMTime(value: 1, timescale: StageCamConfig.frameRate),
                                        presentationTimeStamp: CMClockGetTime(CMClockGetHostTimeClock()),
                                        decodeTimeStamp: .invalid)
        var sampleBuffer: CMSampleBuffer?
        let status = CMSampleBufferCreateReadyWithImageBuffer(allocator: kCFAllocatorDefault,
                                                              imageBuffer: pixelBuffer,
                                                              formatDescription: formatDescription,
                                                              sampleTiming: &timing,
                                                              sampleBufferOut: &sampleBuffer)
        guard status == noErr, let sampleBuffer else {
            os_log(.error, log: log, "placeholder sample buffer failed: %d", status)
            return
        }
        sourceStream.stream.send(sampleBuffer, discontinuity: [], hostTimeInNanoseconds: hostNs)
    }

    private func makePlaceholder() -> CVPixelBuffer? {
        var pixelBuffer: CVPixelBuffer?
        CVPixelBufferPoolCreatePixelBuffer(kCFAllocatorDefault, bufferPool, &pixelBuffer)
        guard let pixelBuffer else { return nil }

        CVPixelBufferLockBaseAddress(pixelBuffer, [])
        defer { CVPixelBufferUnlockBaseAddress(pixelBuffer, []) }

        let width = CVPixelBufferGetWidth(pixelBuffer)
        let height = CVPixelBufferGetHeight(pixelBuffer)
        guard let context = CGContext(data: CVPixelBufferGetBaseAddress(pixelBuffer),
                                      width: width, height: height,
                                      bitsPerComponent: 8,
                                      bytesPerRow: CVPixelBufferGetBytesPerRow(pixelBuffer),
                                      space: CGColorSpaceCreateDeviceRGB(),
                                      bitmapInfo: CGImageAlphaInfo.premultipliedFirst.rawValue | CGBitmapInfo.byteOrder32Little.rawValue)
        else { return pixelBuffer }

        context.setFillColor(CGColor(red: 0.08, green: 0.09, blue: 0.11, alpha: 1))
        context.fill(CGRect(x: 0, y: 0, width: width, height: height))

        func drawCentered(_ text: String, size: CGFloat, y: CGFloat, gray: CGFloat) {
            let font = CTFontCreateWithName("Helvetica Neue" as CFString, size, nil)
            let attributed = NSAttributedString(string: text, attributes: [
                NSAttributedString.Key(kCTFontAttributeName as String): font,
                NSAttributedString.Key(kCTForegroundColorAttributeName as String): CGColor(gray: gray, alpha: 1)
            ])
            let line = CTLineCreateWithAttributedString(attributed)
            let bounds = CTLineGetBoundsWithOptions(line, .useOpticalBounds)
            context.textPosition = CGPoint(x: (CGFloat(width) - bounds.width) / 2, y: y)
            CTLineDraw(line, context)
        }
        drawCentered("StageCam", size: 72, y: CGFloat(height) / 2 + 10, gray: 0.9)
        drawCentered("Open the StageCam app to start your video", size: 34, y: CGFloat(height) / 2 - 60, gray: 0.55)
        return pixelBuffer
    }

    static func hostTimeNs() -> UInt64 {
        UInt64(CMClockGetTime(CMClockGetHostTimeClock()).seconds * Double(NSEC_PER_SEC))
    }
}

// MARK: - Source stream (read by meeting apps)

final class SourceStream: NSObject, CMIOExtensionStreamSource {
    private(set) var stream: CMIOExtensionStream!
    private let format: CMIOExtensionStreamFormat
    private unowned let deviceSource: DeviceSource

    init(localizedName: String, streamID: UUID, format: CMIOExtensionStreamFormat, deviceSource: DeviceSource) {
        self.format = format
        self.deviceSource = deviceSource
        super.init()
        stream = CMIOExtensionStream(localizedName: localizedName, streamID: streamID,
                                     direction: .source, clockType: .hostTime, source: self)
    }

    var formats: [CMIOExtensionStreamFormat] { [format] }

    var availableProperties: Set<CMIOExtensionProperty> {
        [.streamActiveFormatIndex, .streamFrameDuration]
    }

    func streamProperties(forProperties properties: Set<CMIOExtensionProperty>) throws -> CMIOExtensionStreamProperties {
        let props = CMIOExtensionStreamProperties(dictionary: [:])
        if properties.contains(.streamActiveFormatIndex) { props.activeFormatIndex = 0 }
        if properties.contains(.streamFrameDuration) {
            props.frameDuration = CMTime(value: 1, timescale: StageCamConfig.frameRate)
        }
        return props
    }

    func setStreamProperties(_ streamProperties: CMIOExtensionStreamProperties) throws {}

    func authorizedToStartStream(for client: CMIOExtensionClient) -> Bool { true }

    func startStream() throws { deviceSource.sourceStarted() }

    func stopStream() throws { deviceSource.sourceStopped() }
}

// MARK: - Sink stream (written by the StageCam app)

final class SinkStream: NSObject, CMIOExtensionStreamSource {
    private(set) var stream: CMIOExtensionStream!
    private let format: CMIOExtensionStreamFormat
    private unowned let deviceSource: DeviceSource
    private var pendingClient: CMIOExtensionClient?

    init(localizedName: String, streamID: UUID, format: CMIOExtensionStreamFormat, deviceSource: DeviceSource) {
        self.format = format
        self.deviceSource = deviceSource
        super.init()
        stream = CMIOExtensionStream(localizedName: localizedName, streamID: streamID,
                                     direction: .sink, clockType: .hostTime, source: self)
    }

    var formats: [CMIOExtensionStreamFormat] { [format] }

    var availableProperties: Set<CMIOExtensionProperty> {
        [.streamActiveFormatIndex, .streamFrameDuration,
         .streamSinkBufferQueueSize, .streamSinkBuffersRequiredForStartup,
         .streamSinkBufferUnderrunCount, .streamSinkEndOfData]
    }

    func streamProperties(forProperties properties: Set<CMIOExtensionProperty>) throws -> CMIOExtensionStreamProperties {
        let props = CMIOExtensionStreamProperties(dictionary: [:])
        if properties.contains(.streamActiveFormatIndex) { props.activeFormatIndex = 0 }
        if properties.contains(.streamFrameDuration) {
            props.frameDuration = CMTime(value: 1, timescale: StageCamConfig.frameRate)
        }
        if properties.contains(.streamSinkBufferQueueSize) { props.sinkBufferQueueSize = 2 }
        if properties.contains(.streamSinkBuffersRequiredForStartup) { props.sinkBuffersRequiredForStartup = 1 }
        return props
    }

    func setStreamProperties(_ streamProperties: CMIOExtensionStreamProperties) throws {}

    func authorizedToStartStream(for client: CMIOExtensionClient) -> Bool {
        pendingClient = client
        return true
    }

    func startStream() throws {
        guard let client = pendingClient else { return }
        deviceSource.sinkStarted(client: client)
    }

    func stopStream() throws {
        pendingClient = nil
        deviceSource.sinkStopped()
    }
}

// MARK: - Provider

final class ProviderSource: NSObject, CMIOExtensionProviderSource {
    private(set) var provider: CMIOExtensionProvider!
    private var deviceSource: DeviceSource!

    init(clientQueue: DispatchQueue?) {
        super.init()
        provider = CMIOExtensionProvider(source: self, clientQueue: clientQueue)
        deviceSource = DeviceSource(localizedName: StageCamConfig.deviceName)
        do {
            try provider.addDevice(deviceSource.device)
        } catch {
            fatalError("StageCam: failed to add device: \(error.localizedDescription)")
        }
    }

    func connect(to client: CMIOExtensionClient) throws {}

    func disconnect(from client: CMIOExtensionClient) {}

    var availableProperties: Set<CMIOExtensionProperty> { [.providerManufacturer] }

    func providerProperties(forProperties properties: Set<CMIOExtensionProperty>) throws -> CMIOExtensionProviderProperties {
        let props = CMIOExtensionProviderProperties(dictionary: [:])
        if properties.contains(.providerManufacturer) { props.manufacturer = StageCamConfig.manufacturer }
        return props
    }

    func setProviderProperties(_ providerProperties: CMIOExtensionProviderProperties) throws {}
}
