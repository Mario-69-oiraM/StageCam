import Foundation

/// Values shared by the app and the camera extension. Both sides must agree on them.
enum StageCamConfig {
    /// Fixed so meeting apps remember "StageCam" as the selected camera across launches.
    static let deviceUUID = UUID(uuidString: "8A4E6A1C-3C2B-4F5E-9D7A-6B1E2C3D4F50")!
    static let sourceStreamUUID = UUID(uuidString: "8A4E6A1C-3C2B-4F5E-9D7A-6B1E2C3D4F51")!
    static let sinkStreamUUID = UUID(uuidString: "8A4E6A1C-3C2B-4F5E-9D7A-6B1E2C3D4F52")!

    static let deviceName = "StageCam"
    static let manufacturer = "StageCam"

    static let width: Int32 = 1920
    static let height: Int32 = 1080
    static let frameRate: Int32 = 30
}
