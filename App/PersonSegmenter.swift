import Vision
import CoreVideo

/// Apple's built-in person segmentation (Vision). Runs on the Neural Engine / GPU.
final class PersonSegmenter {
    private let request = VNGeneratePersonSegmentationRequest()
    private let handler = VNSequenceRequestHandler()

    init() {
        request.qualityLevel = .balanced
        request.outputPixelFormat = kCVPixelFormatType_OneComponent8
    }

    var quality: SegmentationQuality = .balanced {
        didSet {
            guard quality != oldValue else { return }
            switch quality {
            case .fast: request.qualityLevel = .fast
            case .balanced: request.qualityLevel = .balanced
            case .accurate: request.qualityLevel = .accurate
            }
        }
    }

    /// Returns an 8-bit mask (white = person). Usually lower resolution than the input.
    func mask(for pixelBuffer: CVPixelBuffer) -> CVPixelBuffer? {
        do {
            try handler.perform([request], on: pixelBuffer)
            return request.results?.first?.pixelBuffer
        } catch {
            return nil
        }
    }
}
