import AppKit

/// A full-screen overlay where you drag a rectangle to pick the part of a display to share,
/// like the macOS screenshot tool. Esc cancels.
@MainActor
final class RegionSelector {
    private var window: NSWindow?
    private var continuation: CheckedContinuation<CGRect?, Never>?

    /// Returns the selected rectangle in display points with a top-left origin, or nil if cancelled.
    func select(on displayID: CGDirectDisplayID) async -> CGRect? {
        guard continuation == nil,
              let screen = NSScreen.screens.first(where: {
                  ($0.deviceDescription[NSDeviceDescriptionKey("NSScreenNumber")] as? NSNumber)?.uint32Value == displayID
              })
        else { return nil }

        return await withCheckedContinuation { cont in
            continuation = cont
            let overlay = OverlayWindow(contentRect: screen.frame, styleMask: .borderless, backing: .buffered, defer: false)
            overlay.level = .screenSaver
            overlay.isOpaque = false
            overlay.backgroundColor = .clear
            overlay.hasShadow = false
            overlay.collectionBehavior = [.canJoinAllSpaces, .fullScreenAuxiliary]

            let view = RegionSelectionView(frame: NSRect(origin: .zero, size: screen.frame.size))
            view.onFinish = { [weak self] rect in
                self?.finish(rect, screenHeight: screen.frame.height)
            }
            overlay.contentView = view
            overlay.makeKeyAndOrderFront(nil)
            overlay.makeFirstResponder(view)
            NSApp.activate(ignoringOtherApps: true)
            window = overlay
        }
    }

    private func finish(_ rect: NSRect?, screenHeight: CGFloat) {
        window?.orderOut(nil)
        window = nil
        // AppKit has a bottom-left origin; ScreenCaptureKit wants top-left.
        let converted = rect.map { CGRect(x: $0.minX, y: screenHeight - $0.maxY, width: $0.width, height: $0.height) }
        continuation?.resume(returning: converted)
        continuation = nil
    }
}

private final class OverlayWindow: NSWindow {
    override var canBecomeKey: Bool { true }
}

private final class RegionSelectionView: NSView {
    var onFinish: ((NSRect?) -> Void)?
    private var start: NSPoint?
    private var current: NSPoint?

    override var acceptsFirstResponder: Bool { true }

    private var selection: NSRect? {
        guard let start, let current else { return nil }
        return NSRect(x: min(start.x, current.x), y: min(start.y, current.y),
                      width: abs(start.x - current.x), height: abs(start.y - current.y))
    }

    override func resetCursorRects() {
        addCursorRect(bounds, cursor: .crosshair)
    }

    override func draw(_ dirtyRect: NSRect) {
        NSColor.black.withAlphaComponent(0.4).setFill()
        bounds.fill()

        if let sel = selection {
            NSColor.clear.setFill()
            sel.fill(using: .copy)
            NSColor.white.setStroke()
            let path = NSBezierPath(rect: sel.insetBy(dx: -1, dy: -1))
            path.lineWidth = 2
            path.stroke()
            let label = "\(Int(sel.width)) × \(Int(sel.height))" as NSString
            label.draw(at: NSPoint(x: sel.minX + 6, y: sel.maxY + 6),
                       withAttributes: [.foregroundColor: NSColor.white, .font: NSFont.systemFont(ofSize: 13, weight: .medium)])
        } else {
            let text = "Drag to select the area to share.  Esc to cancel." as NSString
            let attrs: [NSAttributedString.Key: Any] = [.foregroundColor: NSColor.white,
                                                        .font: NSFont.systemFont(ofSize: 22, weight: .semibold)]
            let size = text.size(withAttributes: attrs)
            text.draw(at: NSPoint(x: bounds.midX - size.width / 2, y: bounds.midY - size.height / 2), withAttributes: attrs)
        }
    }

    override func mouseDown(with event: NSEvent) {
        start = convert(event.locationInWindow, from: nil)
        current = start
        needsDisplay = true
    }

    override func mouseDragged(with event: NSEvent) {
        current = convert(event.locationInWindow, from: nil)
        needsDisplay = true
    }

    override func mouseUp(with event: NSEvent) {
        current = convert(event.locationInWindow, from: nil)
        if let sel = selection, sel.width >= 20, sel.height >= 20 {
            onFinish?(sel)
        } else {
            start = nil
            current = nil
            needsDisplay = true
        }
    }

    override func keyDown(with event: NSEvent) {
        if event.keyCode == 53 { onFinish?(nil) } else { super.keyDown(with: event) }
    }
}
