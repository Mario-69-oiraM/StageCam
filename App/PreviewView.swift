import SwiftUI
import AppKit

/// Shows the live output. Drag to move yourself, scroll or pinch to resize, double-click to reset.
struct PreviewView: NSViewRepresentable {
    var image: CGImage?
    var onDrag: (CGSize) -> Void
    var onZoom: (Double) -> Void
    var onReset: () -> Void

    func makeNSView(context: Context) -> PreviewNSView {
        PreviewNSView()
    }

    func updateNSView(_ view: PreviewNSView, context: Context) {
        view.image = image
        view.onDrag = onDrag
        view.onZoom = onZoom
        view.onReset = onReset
    }
}

final class PreviewNSView: NSView {
    var image: CGImage? {
        didSet { layer?.contents = image }
    }
    var onDrag: ((CGSize) -> Void)?
    var onZoom: ((Double) -> Void)?
    var onReset: (() -> Void)?

    private var lastPoint: NSPoint?

    override init(frame frameRect: NSRect) {
        super.init(frame: frameRect)
        wantsLayer = true
        layer?.contentsGravity = .resizeAspect
        layer?.backgroundColor = NSColor.black.cgColor
        layer?.cornerRadius = 10
        layer?.masksToBounds = true
    }

    required init?(coder: NSCoder) { fatalError("init(coder:) is not used") }

    /// The area actually covered by the 16:9 video inside the view.
    private var videoRect: NSRect {
        let aspect = CGFloat(StageCamConfig.width) / CGFloat(StageCamConfig.height)
        var r = bounds
        if r.width / r.height > aspect {
            let w = r.height * aspect
            r = NSRect(x: r.midX - w / 2, y: r.minY, width: w, height: r.height)
        } else {
            let h = r.width / aspect
            r = NSRect(x: r.minX, y: r.midY - h / 2, width: r.width, height: h)
        }
        return r
    }

    override func resetCursorRects() {
        addCursorRect(videoRect, cursor: .openHand)
    }

    override func mouseDown(with event: NSEvent) {
        if event.clickCount == 2 {
            onReset?()
            return
        }
        lastPoint = convert(event.locationInWindow, from: nil)
        NSCursor.closedHand.push()
    }

    override func mouseDragged(with event: NSEvent) {
        let point = convert(event.locationInWindow, from: nil)
        guard let last = lastPoint else { return }
        let r = videoRect
        // View y grows upwards; the settings use a top-left origin.
        onDrag?(CGSize(width: (point.x - last.x) / r.width, height: -(point.y - last.y) / r.height))
        lastPoint = point
    }

    override func mouseUp(with event: NSEvent) {
        if lastPoint != nil { NSCursor.pop() }
        lastPoint = nil
    }

    override func scrollWheel(with event: NSEvent) {
        let delta = event.hasPreciseScrollingDeltas ? event.scrollingDeltaY : event.scrollingDeltaY * 8
        onZoom?(1 + Double(delta) * 0.006)
    }

    override func magnify(with event: NSEvent) {
        onZoom?(1 + Double(event.magnification))
    }
}
