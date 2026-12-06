import CoreImage
import CoreImage.CIFilterBuiltins
import CoreVideo
import Metal

/// Builds each output frame: background (blur / colour / image / screen) plus your video
/// placed, scaled and shaped as the settings say. Renders on the GPU into IOSurface-backed
/// pixel buffers that can go straight to the virtual camera.
final class Compositor {
    let canvas = CGRect(x: 0, y: 0, width: CGFloat(StageCamConfig.width), height: CGFloat(StageCamConfig.height))
    let context: CIContext

    private var pool: CVPixelBufferPool?
    private let colorSpace = CGColorSpace(name: CGColorSpace.sRGB)!
    private var cachedImagePath: String?
    private var cachedImage: CIImage?

    init() {
        if let device = MTLCreateSystemDefaultDevice() {
            context = CIContext(mtlDevice: device, options: [.cacheIntermediates: false, .workingColorSpace: colorSpace])
        } else {
            context = CIContext()
        }
        let attributes: NSDictionary = [
            kCVPixelBufferWidthKey: StageCamConfig.width,
            kCVPixelBufferHeightKey: StageCamConfig.height,
            kCVPixelBufferPixelFormatTypeKey: kCVPixelFormatType_32BGRA,
            kCVPixelBufferIOSurfacePropertiesKey: [:] as NSDictionary,
            kCVPixelBufferMetalCompatibilityKey: true
        ]
        CVPixelBufferPoolCreate(kCFAllocatorDefault, nil, attributes, &pool)
    }

    // MARK: Frame assembly

    func compose(camera: CVPixelBuffer, mask: CVPixelBuffer?, screen: CVPixelBuffer?, settings s: CompositionSettings) -> CIImage {
        var cam = CIImage(cvPixelBuffer: camera)
        var personMask = mask.map { scaledMask(CIImage(cvPixelBuffer: $0), to: cam.extent, softness: s.edgeSoftness) }
        if s.mirror {
            cam = mirrored(cam)
            personMask = personMask.map(mirrored)
        }

        let background = makeBackground(cam: cam, screen: screen, settings: s)
        if s.background == .original { return background }

        let person = place(makePerson(cam: cam, mask: personMask, style: s.personStyle), settings: s)
        return person.composited(over: background).cropped(to: canvas)
    }

    func render(_ image: CIImage) -> CVPixelBuffer? {
        guard let pool else { return nil }
        var pixelBuffer: CVPixelBuffer?
        CVPixelBufferPoolCreatePixelBuffer(kCFAllocatorDefault, pool, &pixelBuffer)
        guard let pixelBuffer else { return nil }
        context.render(image, to: pixelBuffer, bounds: canvas, colorSpace: colorSpace)
        return pixelBuffer
    }

    func previewImage(from pixelBuffer: CVPixelBuffer, scale: CGFloat = 0.5) -> CGImage? {
        let image = CIImage(cvPixelBuffer: pixelBuffer).transformed(by: CGAffineTransform(scaleX: scale, y: scale))
        return context.createCGImage(image, from: image.extent, format: .BGRA8, colorSpace: colorSpace)
    }

    // MARK: Background

    private func makeBackground(cam: CIImage, screen: CVPixelBuffer?, settings s: CompositionSettings) -> CIImage {
        switch s.background {
        case .original:
            return aspectFill(cam, in: canvas)

        case .blur:
            // Blur a quarter-size copy, which is much cheaper and looks the same.
            let small = cam.transformed(by: CGAffineTransform(scaleX: 0.25, y: 0.25))
            let blurred = small.clampedToExtent()
                .applyingGaussianBlur(sigma: max(0.5, s.blurRadius / 4))
                .cropped(to: small.extent)
            return aspectFill(blurred, in: canvas)

        case .color:
            return solid(s.backgroundColor)

        case .image:
            if let image = loadImage(s.backgroundImagePath) { return aspectFill(image, in: canvas) }
            return solid(s.backgroundColor)

        case .screen:
            let base = solid(RGBA(r: 0.05, g: 0.05, b: 0.06, a: 1))
            guard let screen else { return base }
            return aspectFit(CIImage(cvPixelBuffer: screen), in: canvas).composited(over: base)
        }
    }

    // MARK: Person layer

    private func makePerson(cam: CIImage, mask: CIImage?, style: PersonStyle) -> CIImage {
        switch style {
        case .cutout:
            guard let mask else { return cam }
            return cam.applyingFilter("CIBlendWithMask", parameters: [
                kCIInputBackgroundImageKey: CIImage.empty(),
                kCIInputMaskImageKey: mask
            ])
        case .rounded:
            let e = cam.extent
            return shapeMasked(cam, rect: e, radius: min(e.width, e.height) * 0.06)
        case .circle:
            let e = cam.extent
            let side = min(e.width, e.height)
            let square = CGRect(x: e.midX - side / 2, y: e.midY - side / 2, width: side, height: side)
            return shapeMasked(cam.cropped(to: square), rect: square, radius: side / 2)
        }
    }

    /// Scales the layer so its height is `personScale × output height` and centres it on `personCenter`.
    private func place(_ person: CIImage, settings s: CompositionSettings) -> CIImage {
        let e = person.extent
        guard e.height > 0 else { return person }
        let k = s.personScale * canvas.height / e.height
        let transform = CGAffineTransform(translationX: -e.midX, y: -e.midY)
            .concatenating(CGAffineTransform(scaleX: k, y: k))
            .concatenating(CGAffineTransform(translationX: s.personCenter.x * canvas.width,
                                             y: (1 - s.personCenter.y) * canvas.height))
        return person.transformed(by: transform)
    }

    // MARK: Helpers

    private func scaledMask(_ mask: CIImage, to rect: CGRect, softness: Double) -> CIImage {
        let sx = rect.width / mask.extent.width
        let sy = rect.height / mask.extent.height
        var m = mask.transformed(by: CGAffineTransform(scaleX: sx, y: sy))
            .transformed(by: CGAffineTransform(translationX: rect.minX, y: rect.minY))
        if softness > 0 {
            m = m.clampedToExtent().applyingGaussianBlur(sigma: softness).cropped(to: rect)
        }
        return m
    }

    private func shapeMasked(_ image: CIImage, rect: CGRect, radius: CGFloat) -> CIImage {
        let generator = CIFilter.roundedRectangleGenerator()
        generator.extent = rect
        generator.radius = Float(radius)
        generator.color = .white
        guard let shape = generator.outputImage?.cropped(to: rect) else { return image }
        return image.applyingFilter("CIBlendWithMask", parameters: [
            kCIInputBackgroundImageKey: CIImage.empty(),
            kCIInputMaskImageKey: shape
        ])
    }

    private func mirrored(_ image: CIImage) -> CIImage {
        let e = image.extent
        return image.transformed(by: CGAffineTransform(translationX: e.minX + e.maxX, y: 0).scaledBy(x: -1, y: 1))
    }

    private func solid(_ c: RGBA) -> CIImage {
        CIImage(color: CIColor(red: c.r, green: c.g, blue: c.b, alpha: 1)).cropped(to: canvas)
    }

    private func aspectFill(_ image: CIImage, in rect: CGRect) -> CIImage {
        fit(image, in: rect, fill: true).cropped(to: rect)
    }

    private func aspectFit(_ image: CIImage, in rect: CGRect) -> CIImage {
        fit(image, in: rect, fill: false)
    }

    private func fit(_ image: CIImage, in rect: CGRect, fill: Bool) -> CIImage {
        let e = image.extent
        guard e.width > 0, e.height > 0 else { return image }
        let sx = rect.width / e.width, sy = rect.height / e.height
        let k = fill ? max(sx, sy) : min(sx, sy)
        let transform = CGAffineTransform(translationX: -e.minX, y: -e.minY)
            .concatenating(CGAffineTransform(scaleX: k, y: k))
            .concatenating(CGAffineTransform(translationX: rect.minX + (rect.width - e.width * k) / 2,
                                             y: rect.minY + (rect.height - e.height * k) / 2))
        return image.transformed(by: transform)
    }

    private func loadImage(_ path: String?) -> CIImage? {
        guard let path else { return nil }
        if path == cachedImagePath { return cachedImage }
        cachedImagePath = path
        cachedImage = CIImage(contentsOf: URL(fileURLWithPath: path), options: [.applyOrientationProperty: true])
        return cachedImage
    }
}
