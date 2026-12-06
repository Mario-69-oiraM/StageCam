import AVFoundation

struct CameraInfo: Identifiable, Hashable {
    let id: String
    let name: String
}

/// Reads frames from a physical webcam (never from the StageCam virtual camera itself).
final class CameraCapture: NSObject, AVCaptureVideoDataOutputSampleBufferDelegate {
    let session = AVCaptureSession()
    private let output = AVCaptureVideoDataOutput()
    private let sessionQueue = DispatchQueue(label: "StageCam.camera.session")
    private let frameQueue: DispatchQueue
    private var currentInput: AVCaptureDeviceInput?

    /// Called on the frame queue for every camera frame.
    var onFrame: ((CVPixelBuffer) -> Void)?

    init(frameQueue: DispatchQueue) {
        self.frameQueue = frameQueue
        super.init()
        output.videoSettings = [kCVPixelBufferPixelFormatTypeKey as String: kCVPixelFormatType_32BGRA]
        output.alwaysDiscardsLateVideoFrames = true
        output.setSampleBufferDelegate(self, queue: frameQueue)
        sessionQueue.async { [self] in
            session.beginConfiguration()
            if session.canAddOutput(output) { session.addOutput(output) }
            session.commitConfiguration()
        }
    }

    static func availableDevices() -> [AVCaptureDevice] {
        let discovery = AVCaptureDevice.DiscoverySession(
            deviceTypes: [.builtInWideAngleCamera, .external, .continuityCamera],
            mediaType: .video,
            position: .unspecified)
        return discovery.devices.filter {
            $0.uniqueID != StageCamConfig.deviceUUID.uuidString && $0.localizedName != StageCamConfig.deviceName
        }
    }

    static func availableCameras() -> [CameraInfo] {
        availableDevices().map { CameraInfo(id: $0.uniqueID, name: $0.localizedName) }
    }

    /// Starts (or switches to) the given camera. Pass nil for the system default.
    func start(deviceID: String?) {
        sessionQueue.async { [self] in
            let devices = Self.availableDevices()
            let device = devices.first { $0.uniqueID == deviceID }
                ?? AVCaptureDevice.default(for: .video).flatMap { d in devices.contains(d) ? d : nil }
                ?? devices.first
            guard let device else { return }
            if currentInput?.device.uniqueID == device.uniqueID, session.isRunning { return }

            session.beginConfiguration()
            if let currentInput { session.removeInput(currentInput) }
            if let input = try? AVCaptureDeviceInput(device: device), session.canAddInput(input) {
                session.addInput(input)
                currentInput = input
            }
            for preset in [AVCaptureSession.Preset.hd1920x1080, .hd1280x720, .high] where session.canSetSessionPreset(preset) {
                session.sessionPreset = preset
                break
            }
            if let connection = output.connection(with: .video), connection.isVideoMirroringSupported {
                connection.automaticallyAdjustsVideoMirroring = false
                connection.isVideoMirrored = false
            }
            session.commitConfiguration()
            if !session.isRunning { session.startRunning() }
        }
    }

    func stop() {
        sessionQueue.async { [self] in
            if session.isRunning { session.stopRunning() }
        }
    }

    func captureOutput(_ output: AVCaptureOutput, didOutput sampleBuffer: CMSampleBuffer, from connection: AVCaptureConnection) {
        guard let pixelBuffer = sampleBuffer.imageBuffer else { return }
        onFrame?(pixelBuffer)
    }
}
