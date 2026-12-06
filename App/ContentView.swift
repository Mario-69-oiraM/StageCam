import SwiftUI

struct ContentView: View {
    @EnvironmentObject var model: AppModel

    var body: some View {
        HStack(spacing: 0) {
            previewPane
            Divider()
            ScrollView {
                ControlsView()
                    .padding(.vertical, 8)
            }
            .frame(width: 340)
        }
    }

    private var previewPane: some View {
        VStack(alignment: .leading, spacing: 10) {
            PreviewView(image: model.preview,
                        onDrag: { model.move(by: $0) },
                        onZoom: { model.zoom(by: $0) },
                        onReset: { model.apply(.full) })
                .aspectRatio(16.0 / 9.0, contentMode: .fit)
                .overlay {
                    if model.preview == nil {
                        Text(model.cameraPermissionDenied
                             ? "Camera access is off. Turn it on in System Settings → Privacy & Security → Camera."
                             : "Starting camera…")
                            .foregroundStyle(.secondary)
                            .padding()
                    }
                }

            HStack(spacing: 8) {
                Circle()
                    .fill(model.cameraConnected ? Color.green : Color.orange)
                    .frame(width: 9, height: 9)
                Text(model.cameraConnected ? "Sending to StageCam camera" : "Not connected to the virtual camera")
                    .font(.callout)
                Spacer()
                Text(String(format: "%.0f fps", model.outputFPS))
                    .font(.callout.monospacedDigit())
                    .foregroundStyle(.secondary)
            }

            Text("Drag to move yourself · scroll or pinch to resize · double-click to reset")
                .font(.caption)
                .foregroundStyle(.secondary)
            Spacer(minLength: 0)
        }
        .padding(16)
        .frame(minWidth: 620)
    }
}

struct ControlsView: View {
    @EnvironmentObject var model: AppModel

    var body: some View {
        Form {
            Section("Virtual camera") {
                Text(model.extensionStatus)
                    .font(.callout)
                    .fixedSize(horizontal: false, vertical: true)
                HStack {
                    Button(model.cameraConnected ? "Reinstall" : "Install") { model.installVirtualCamera() }
                    Button("Remove", role: .destructive) { model.uninstallVirtualCamera() }
                }
            }

            Section("Webcam") {
                Picker("Camera", selection: $model.selectedCameraID) {
                    Text("System default").tag(String?.none)
                    ForEach(model.cameras) { camera in
                        Text(camera.name).tag(String?.some(camera.id))
                    }
                }
                Toggle("Mirror output", isOn: $model.settings.mirror)
                Button("Refresh cameras") { model.refreshCameras() }
            }

            Section("Background") {
                Picker("Background", selection: $model.settings.background) {
                    ForEach(BackgroundKind.allCases) { Text($0.label).tag($0) }
                }
                switch model.settings.background {
                case .blur:
                    LabeledContent("Blur") {
                        Slider(value: $model.settings.blurRadius, in: 4...40)
                    }
                case .color:
                    ColorPicker("Color", selection: colorBinding, supportsOpacity: false)
                case .image:
                    Button("Choose image…") { model.chooseBackgroundImage() }
                    if let path = model.settings.backgroundImagePath {
                        Text(URL(fileURLWithPath: path).lastPathComponent)
                            .font(.caption)
                            .foregroundStyle(.secondary)
                    }
                case .screen:
                    screenControls
                case .original:
                    EmptyView()
                }
            }

            if model.settings.background != .original {
                Section("You") {
                    Picker("Style", selection: $model.settings.personStyle) {
                        ForEach(PersonStyle.allCases) { Text($0.label).tag($0) }
                    }
                    .pickerStyle(.segmented)
                    LabeledContent("Size") {
                        Slider(value: $model.settings.personScale, in: 0.12...1.6)
                    }
                    HStack(spacing: 4) {
                        Text("Position")
                        Spacer()
                        ForEach(LayoutPreset.allCases) { preset in
                            Button(preset.shortLabel) { model.apply(preset) }
                                .controlSize(.small)
                                .help(preset.label)
                        }
                    }
                    if model.settings.personStyle == .cutout {
                        LabeledContent("Edge softness") {
                            Slider(value: $model.settings.edgeSoftness, in: 0...12)
                        }
                        Picker("Cut-out quality", selection: $model.settings.quality) {
                            ForEach(SegmentationQuality.allCases) { Text($0.label).tag($0) }
                        }
                    }
                }
            }
        }
        .formStyle(.grouped)
    }

    @ViewBuilder
    private var screenControls: some View {
        Picker("Share", selection: $model.screenSource) {
            ForEach(model.screenSources) { source in
                Text(source.name).lineLimit(1).tag(ScreenSourceID?.some(source.id))
            }
        }
        if model.canSelectRegion {
            HStack {
                Button("Select region…") { model.selectRegion() }
                if model.screenRegion != nil {
                    Button("Whole display") { model.clearRegion() }
                }
            }
            if let r = model.screenRegion {
                Text("Region: \(Int(r.width)) × \(Int(r.height)) at (\(Int(r.minX)), \(Int(r.minY)))")
                    .font(.caption)
                    .foregroundStyle(.secondary)
            }
        }
        Button("Refresh windows") {
            Task { await model.refreshScreenSources() }
        }
        if let error = model.screenError {
            Text(error)
                .font(.caption)
                .foregroundStyle(.red)
                .fixedSize(horizontal: false, vertical: true)
        }
    }

    private var colorBinding: Binding<Color> {
        Binding(
            get: {
                let c = model.settings.backgroundColor
                return Color(.sRGB, red: c.r, green: c.g, blue: c.b, opacity: 1)
            },
            set: { newColor in
                guard let ns = NSColor(newColor).usingColorSpace(.sRGB) else { return }
                model.settings.backgroundColor = RGBA(r: Double(ns.redComponent), g: Double(ns.greenComponent),
                                                      b: Double(ns.blueComponent), a: 1)
            })
    }
}
