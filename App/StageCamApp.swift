import SwiftUI

@main
struct StageCamApp: App {
    @StateObject private var model = AppModel()

    var body: some Scene {
        WindowGroup("StageCam") {
            ContentView()
                .environmentObject(model)
                .frame(minWidth: 980, minHeight: 560)
                .task { await model.start() }
        }
        .windowResizability(.contentMinSize)

        // Keeps the virtual camera fed and adjustable when the main window is closed.
        MenuBarExtra("StageCam", systemImage: "video.circle") {
            MenuBarControls()
                .environmentObject(model)
        }
    }
}

private struct MenuBarControls: View {
    @EnvironmentObject var model: AppModel

    var body: some View {
        Text(model.cameraConnected ? "StageCam is live" : "Virtual camera not connected")
        Divider()
        Picker("Background", selection: $model.settings.background) {
            ForEach(BackgroundKind.allCases) { Text($0.label).tag($0) }
        }
        Menu("Position") {
            ForEach(LayoutPreset.allCases) { preset in
                Button(preset.label) { model.apply(preset) }
            }
        }
        Divider()
        Button("Quit StageCam") { NSApplication.shared.terminate(nil) }
            .keyboardShortcut("q")
    }
}
