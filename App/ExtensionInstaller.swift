import Foundation
import SystemExtensions

/// Installs / removes the StageCam camera extension that's embedded in this app.
final class ExtensionInstaller: NSObject, OSSystemExtensionRequestDelegate {
    var onStatus: ((String) -> Void)?

    private var extensionIdentifier: String {
        (Bundle.main.bundleIdentifier ?? "") + ".CameraExtension"
    }

    func install() {
        guard Bundle.main.bundlePath.hasPrefix("/Applications/") else {
            onStatus?("Move StageCam.app into /Applications first. macOS only installs camera extensions from there.")
            return
        }
        let request = OSSystemExtensionRequest.activationRequest(forExtensionWithIdentifier: extensionIdentifier, queue: .main)
        request.delegate = self
        OSSystemExtensionManager.shared.submitRequest(request)
        onStatus?("Installing virtual camera…")
    }

    func uninstall() {
        let request = OSSystemExtensionRequest.deactivationRequest(forExtensionWithIdentifier: extensionIdentifier, queue: .main)
        request.delegate = self
        OSSystemExtensionManager.shared.submitRequest(request)
        onStatus?("Removing virtual camera…")
    }

    // MARK: OSSystemExtensionRequestDelegate

    func request(_ request: OSSystemExtensionRequest,
                 actionForReplacingExtension existing: OSSystemExtensionProperties,
                 withExtension ext: OSSystemExtensionProperties) -> OSSystemExtensionRequest.ReplacementAction {
        .replace
    }

    func requestNeedsUserApproval(_ request: OSSystemExtensionRequest) {
        onStatus?("Approve it in System Settings → General → Login Items & Extensions → Camera Extensions.")
    }

    func request(_ request: OSSystemExtensionRequest, didFinishWithResult result: OSSystemExtensionRequest.Result) {
        switch result {
        case .completed:
            onStatus?("Virtual camera ready. Choose “StageCam” as the camera in your meeting app.")
        case .willCompleteAfterReboot:
            onStatus?("Restart your Mac to finish installing the camera.")
        @unknown default:
            onStatus?("Install finished: \(result.rawValue)")
        }
    }

    func request(_ request: OSSystemExtensionRequest, didFailWithError error: Error) {
        onStatus?("Install failed: \(error.localizedDescription)")
    }
}
