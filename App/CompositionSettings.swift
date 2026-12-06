import Foundation
import CoreGraphics

enum BackgroundKind: String, Codable, CaseIterable, Identifiable {
    case original, blur, color, image, screen
    var id: String { rawValue }
    var label: String {
        switch self {
        case .original: return "Original"
        case .blur: return "Blur"
        case .color: return "Solid color"
        case .image: return "Image"
        case .screen: return "My screen"
        }
    }
}

enum PersonStyle: String, Codable, CaseIterable, Identifiable {
    case cutout, rounded, circle
    var id: String { rawValue }
    var label: String {
        switch self {
        case .cutout: return "Cut-out"
        case .rounded: return "Box"
        case .circle: return "Bubble"
        }
    }
}

enum SegmentationQuality: String, Codable, CaseIterable, Identifiable {
    case fast, balanced, accurate
    var id: String { rawValue }
    var label: String { rawValue.capitalized }
}

struct RGBA: Codable, Equatable {
    var r: Double, g: Double, b: Double, a: Double
}

struct CompositionSettings: Codable, Equatable {
    var background: BackgroundKind = .blur
    var blurRadius: Double = 18
    var backgroundColor = RGBA(r: 0.12, g: 0.14, b: 0.18, a: 1)
    var backgroundImagePath: String?

    var personStyle: PersonStyle = .cutout
    /// Height of your video layer relative to the output height (1.0 = full height).
    var personScale: Double = 1.0
    /// Centre of your video layer, normalised 0…1 with the origin at the top-left.
    var personCenter = CGPoint(x: 0.5, y: 0.5)
    var mirror = false
    var edgeSoftness: Double = 3
    var quality: SegmentationQuality = .balanced

    static let storageKey = "StageCam.settings"

    static func load() -> CompositionSettings {
        guard let data = UserDefaults.standard.data(forKey: storageKey),
              let settings = try? JSONDecoder().decode(CompositionSettings.self, from: data)
        else { return CompositionSettings() }
        return settings
    }

    func save() {
        if let data = try? JSONEncoder().encode(self) {
            UserDefaults.standard.set(data, forKey: Self.storageKey)
        }
    }
}

/// One-click positions for your video.
enum LayoutPreset: String, CaseIterable, Identifiable {
    case full, bottomRight, bottomLeft, rightSide, leftSide
    var id: String { rawValue }
    var label: String {
        switch self {
        case .full: return "Full"
        case .bottomRight: return "Corner ↘"
        case .bottomLeft: return "Corner ↙"
        case .rightSide: return "Right"
        case .leftSide: return "Left"
        }
    }
    var shortLabel: String {
        switch self {
        case .full: return "Full"
        case .bottomRight: return "↘"
        case .bottomLeft: return "↙"
        case .rightSide: return "Right"
        case .leftSide: return "Left"
        }
    }
    var scale: Double {
        switch self {
        case .full: return 1.0
        case .bottomRight, .bottomLeft: return 0.42
        case .rightSide, .leftSide: return 0.85
        }
    }
    var center: CGPoint {
        switch self {
        case .full: return CGPoint(x: 0.5, y: 0.5)
        case .bottomRight: return CGPoint(x: 0.84, y: 0.79)
        case .bottomLeft: return CGPoint(x: 0.16, y: 0.79)
        case .rightSide: return CGPoint(x: 0.8, y: 0.575)
        case .leftSide: return CGPoint(x: 0.2, y: 0.575)
        }
    }
}
