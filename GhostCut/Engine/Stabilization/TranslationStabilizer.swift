import AVFoundation
import CoreImage
import CoreImage.CIFilterBuiltins

/// Source-space offsets, independent of preview resolution, timeline placement and user Transform.
struct TranslationStabilization: Codable, Hashable {
    struct Sample: Codable, Hashable {
        let time: Double
        let x, y: Double
        var a: Double? = nil
        var b: Double? = nil
        var quad: WarpQuad? = nil
    }
    let asset: UUID
    let start, end: Double
    let samples: [Sample]
    let zoom: Double
    var enabled = true
    // Optional for projects created before similarity tracking was available.
    var motion: CameraMotion?
    var settings: StabilizationSettings?

    // The player fingerprints the whole edit on each update. Avoid hashing
    // thousands of frames. Equality still compares the complete stored data.
    func hash(into h: inout Hasher) {
        h.combine(asset); h.combine(start); h.combine(end); h.combine(enabled)
        h.combine(settings); h.combine(zoom); h.combine(samples.count)
        h.combine(samples.first); h.combine(samples.last); h.combine(revision)
    }
    var revision: UUID? = nil
    var sourceStamp: String? = nil

    func covers(_ clip: Clip, length: Double? = nil) -> Bool {
        guard asset == clip.assetID, let span = clip.stabilizationRange(length: length) else { return false }
        return span.lowerBound >= start - 0.0001 && span.upperBound <= end + 0.0001
    }

    func sampleIndex(at time: Double, backwards: Bool = false) -> Int {
        var lo = 0, hi = samples.count
        while lo < hi {
            let mid = (lo + hi) / 2
            let t = samples[mid].time
            if backwards ? t < time - 1e-6 : t <= time + 1e-6 { lo = mid + 1 } else { hi = mid }
        }
        return max(0, lo - 1)
    }

    func apply(_ input: CIImage, at time: Double, backwards: Bool = false) -> CIImage {
        guard enabled, !samples.isEmpty else { return input }
        let sample = samples[sampleIndex(at: time, backwards: backwards)]
        if zoom == 1 && sample.x == 0 && sample.y == 0 && (sample.a ?? 1) == 1 &&
            (sample.b ?? 0) == 0 && (sample.quad == nil || sample.quad == WarpQuad()) { return input }
        let e = input.extent
        if let quad = sample.quad {
            let filter = CIFilter.perspectiveTransform()
            filter.inputImage = input
            func point(_ p: SIMD2<Double>) -> CGPoint {
                CGPoint(x: e.midX + zoom * p.x * e.width, y: e.midY - zoom * p.y * e.height)
            }
            filter.topLeft = point(quad.tl)
            filter.topRight = point(quad.tr)
            filter.bottomRight = point(quad.br)
            filter.bottomLeft = point(quad.bl)
            if let output = filter.outputImage { return output.cropped(to: e) }
        }
        // The tracker counts down from the top. Core Image's Y axis points up.
        let a = (sample.a ?? 1) * zoom, b = (sample.b ?? 0) * zoom
        let m = CGAffineTransform(a: a, b: -b, c: b, d: a,
                                  tx: e.midX * (1 - a) - b * e.midY + sample.x * e.width * zoom,
                                  ty: e.midY * (1 - a) + b * e.midX - sample.y * e.height * zoom)
        let source = settings?.autoZoom == false ? input : input.clampedToExtent()
        return source.transformed(by: m).cropped(to: e)
    }
}

enum TranslationStabilizer {
    enum Failure: LocalizedError {
        case decode, noMotionData
        var errorDescription: String? {
            switch self {
            case .decode: return "Could not read video frames for stabilization."
            case .noMotionData: return "Too few reliable features. Try a longer or more detailed shot."
            }
        }
    }
    static func analyze(url: URL, assetID: UUID, start: Double, end: Double,
                        settings: StabilizationSettings = .init(), progress: @Sendable (Double) -> Void) async throws -> TranslationStabilization {
        let asset = AVURLAsset(url: url)
        guard end > start, let track = try await asset.loadTracks(withMediaType: .video).first,
              let tracker = GCTrackerCreate() else { throw Failure.decode }
        defer { GCTrackerDestroy(tracker) }
        let reader = try AVAssetReader(asset: asset)
        let output = AVAssetReaderTrackOutput(track: track, outputSettings: [
            kCVPixelBufferPixelFormatTypeKey as String: kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange
        ])
        output.alwaysCopiesSampleData = false
        guard reader.canAdd(output) else { throw Failure.decode }
        reader.add(output)
        reader.timeRange = CMTimeRange(start: CMTime(seconds: start, preferredTimescale: 60000),
                                       end: CMTime(seconds: end, preferredTimescale: 60000))
        guard reader.startReading() else { throw reader.error ?? Failure.decode }
        defer { reader.cancelReading() }
        var path = [CameraMotion.Step]()
        var aspect = 1.0
        var segment = 0, reliable = 0
        var lastProgress = -1.0
        while let sample = output.copyNextSampleBuffer() {
            try Task.checkCancellation()
            let t = CMSampleBufferGetPresentationTimeStamp(sample).seconds
            guard t.isFinite, t > (path.last?.time ?? -.infinity) else { continue }
            guard let image = CMSampleBufferGetImageBuffer(sample),
                  CVPixelBufferGetPlaneCount(image) >= 1,
                  CVPixelBufferLockBaseAddress(image, .readOnly) == kCVReturnSuccess else { throw Failure.decode }
            defer { CVPixelBufferUnlockBaseAddress(image, .readOnly) }
            let bytes = CVPixelBufferGetBaseAddressOfPlane(image, 0)?.assumingMemoryBound(to: UInt8.self)
            var dx = 0.0, dy = 0.0
            var similarity = GCSimilarity()
            aspect = Double(CVPixelBufferGetWidth(image)) / Double(CVPixelBufferGetHeight(image))
            let result = GCTrack(tracker, bytes, Int32(CVPixelBufferGetWidthOfPlane(image, 0)),
                                 Int32(CVPixelBufferGetHeightOfPlane(image, 0)),
                                 Int32(CVPixelBufferGetBytesPerRowOfPlane(image, 0)), &dx, &dy, &similarity)
            if result < 0 { throw Failure.decode }
            if result == 1 { reliable += 1 } else { segment += 1 }
            let h = similarity
            let matrix = h.projective == 0 ? [] : [h.h00,h.h01,h.h02,h.h10,h.h11,h.h12,h.h20,h.h21]
            path.append(.init(time: t, segment: segment, dx: dx * aspect, dy: dy,
                              x: similarity.x, y: similarity.y, angle: similarity.angle, logScale: similarity.logScale, homography: matrix))
            let fraction = min(0.99, max(0, (t - start) / (end - start)))
            if fraction - lastProgress >= 0.01 { progress(fraction); lastProgress = fraction }
        }
        guard reader.status == .completed else { throw reader.error ?? Failure.decode }
        guard reliable >= 2, reliable * 4 >= path.count else { throw Failure.noMotionData }
        return try CameraMotion(aspect: aspect, steps: path).solve(settings, asset: assetID, start: start, end: end)
    }
}
