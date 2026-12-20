import Foundation

struct StabilizationSettings: Codable, Hashable {
    enum Mode: String, Codable, CaseIterable { case translation = "Translation", similarity = "Similarity", perspective = "Perspective" }
    var mode = Mode.similarity
    var optimizePath: Bool?
    var cameraLock = false
    var autoZoom = true
    var smooth = 0.25
    var strength = 1.0
    var croppingRatio = 0.5
    struct Key: Codable, Hashable {
        let time, value: Double
    }
    var keys: [Key]?

    func strength(at time: Double) -> Double {
        guard let keys, let first = keys.first, let last = keys.last else { return strength }
        if time <= first.time { return first.value }
        if time >= last.time { return last.value }
        var lo = 0, hi = keys.count-1
        while hi-lo > 1 {
            let mid = (lo+hi)/2
            if keys[mid].time <= time { lo = mid } else { hi = mid }
        }
        let a = keys[lo], b = keys[hi]
        return a.value + (b.value-a.value) * ((time-a.time)/max(1e-9,b.time-a.time))
    }
}

/// Both motion models share the same optical flow pass. Units for x/y are frame heights.
struct CameraMotion: Codable, Hashable {
    struct Step: Codable, Hashable {
        let time: Double
        let segment: Int
        let dx, dy: Double
        let x, y, angle, logScale: Double
        // nil for older analyses, empty when the similarity fallback was used.
        var homography: [Double]? = nil
    }
    let aspect: Double
    let steps: [Step]

    // Inverse poses map the current frame center into a common reference space.
    // Use continuous angles and log scales to avoid wraparound and negative scales.
    typealias Pose = SIMD4<Double>
    private func poses(_ mode: StabilizationSettings.Mode) -> [Pose] {
        var p = Pose.zero
        var segment = -1
        return steps.map { s in
            if s.segment != segment {
                segment = s.segment
                p = .zero
            } else if mode == .translation {
                p.x -= s.dx
                p.y -= s.dy
            } else {
                p.z -= s.angle
                p.w -= s.logScale
                let a = exp(p.w) * cos(p.z), b = exp(p.w) * sin(p.z)
                p.x -= a * s.x - b * s.y
                p.y -= b * s.x + a * s.y
            }
            return p
        }
    }

    // A local linear fit preserves constant-speed pans, including near shot boundaries.
    // Smooth controls the temporal horizon (DaVinci-aligned nonlinear curve), while
    // Cropping Ratio scales both the spatial headroom budget and final max zoom.
    func targets(_ path: [Pose], _ settings: StabilizationSettings, cornerAxes: Bool = false) throws -> [Pose] {
        var result = path
        var start = 0
        let smooth = max(0, min(1, settings.smooth))
        let ratio = max(0, min(1, settings.croppingRatio))
        let headroom = 1.0 - ratio
        let cropScale = settings.autoZoom ? (0.15 + 1.70 * headroom) : 1.0
        let sigma = (0.03 + 0.35 * smooth + 1.80 * smooth * smooth) * cropScale
        while start < path.count {
            var end = start + 1
            while end < path.count && steps[end].segment == steps[start].segment { end += 1 }
            var left = start
            for i in start..<end {
                if i % 100 == 0 { try Task.checkCancellation() }
                if settings.cameraLock {
                    result[i] = path[(start + end) / 2]
                    continue
                }
                if smooth == 0 { continue }
                let time = steps[i].time
                while left < i && time - steps[left].time > 3 * sigma { left += 1 }
                var w = 0.0, wt = 0.0, wtt = 0.0
                var v = Pose.zero, vt = Pose.zero
                for j in left..<end {
                    let t = steps[j].time - time
                    if t > 3 * sigma { break }
                    let weight = exp(-0.5 * t * t / (sigma * sigma))
                    w += weight
                    wt += weight * t
                    wtt += weight * t * t
                    let delta = (path[j] - path[i]) * weight
                    v += delta
                    vt += delta * t
                }
                let det = w * wtt - wt * wt
                if det > 1e-12 { result[i] += (v * wtt - vt * wt) / det }
            }
            if settings.optimizePath != false && !settings.cameraLock && smooth > 0 {
                let times = steps[start..<end].map(\.time)
                let axisBudgets: [Double] = !settings.autoZoom ? [1e6, 1e6, 1e6, 1e6] :
                    cornerAxes ? [0.5 * headroom, 0.5 * headroom, 0.5 * headroom, 0.5 * headroom] :
                    [0.5 * headroom * aspect, 0.5 * headroom, 0.35 * headroom, 0.5 * headroom]
                let effectiveSmooth = min(1.5, smooth * cropScale)
                for axis in 0..<4 {
                    try Task.checkCancellation()
                    let raw = path[start..<end].map { $0[axis] }
                    var values = result[start..<end].map { $0[axis] }
                    if GCRefineAxis(times, raw, &values, Int32(times.count), effectiveSmooth, axisBudgets[axis]) == 1 {
                        for (j,value) in values.enumerated() where value.isFinite { result[start+j][axis] = value }
                    }
                }
            }
            start = end
        }
        return result
    }

    // A failed frame pair separates independent reference planes. Fade the
    // correction on either side, so a blur or cut cannot inject a one-frame jump.
    func confidenceWeights(_ settings: StabilizationSettings) -> [Double] {
        var weights = steps.map { settings.strength(at: $0.time) }
        guard settings.optimizePath != false else { return weights }
        var start = 0
        while start < steps.count {
            var end = start + 1
            while end < steps.count && steps[end].segment == steps[start].segment { end += 1 }
            for i in start..<end {
                let left = start == 0 ? 1 : (steps[i].time - steps[start].time) / 0.16
                let right = end == steps.count ? 1 : (steps[end-1].time - steps[i].time) / 0.16
                let t = min(1, max(0, min(left,right)))
                weights[i] *= t*t*(3-2*t)
            }
            start = end
        }
        return weights
    }

    typealias Sample = TranslationStabilization.Sample

    // Map the four output corners back into the source. A single zoom for the
    // whole shot avoids pumping. Reduce correction when the crop budget is exceeded.
    private func correction(time: Double, pose: Pose, delta: Pose) -> (Sample, Double) {
        let a = cos(delta.z) * exp(delta.w), b = sin(delta.z) * exp(delta.w)
        let u = cos(pose.z - delta.z) * exp(delta.w - pose.w)
        let v = sin(pose.z - delta.z) * exp(delta.w - pose.w)
        let x = u * delta.x + v * delta.y
        let y = u * delta.y - v * delta.x
        let sample = Sample(time: time, x: x / aspect, y: y, a: a, b: b)
        let scale2 = a*a + b*b
        let roomX = scale2 - 2 * abs(a*x + b*y) / aspect
        let roomY = scale2 - 2 * abs(a*y - b*x)
        guard roomX > 0, roomY > 0 else { return (sample, .infinity) }
        let zoom = max((abs(a) + abs(b)/aspect) / roomX, (abs(a) + abs(b)*aspect) / roomY)
        return (sample, max(1, zoom))
    }

    func solve(_ settings: StabilizationSettings, asset: UUID, start: Double, end: Double,
               fitFrame: Bool = true) throws -> TranslationStabilization {
        if settings.mode == .perspective {
            return try solvePerspective(settings, asset: asset, start: start, end: end)
        }
        let path = poses(settings.mode)
        let weights = confidenceWeights(settings)
        var solution = settings
        // Repeated loss of global support often means parallax or large moving
        // subjects. Avoid fitting a rigid pan across those interruptions.
        let uncertain = steps.dropFirst().filter { $0.homography?.isEmpty == true }.count
        if uncertain > max(3, steps.count/20) { solution.optimizePath = false }
        let target = try targets(path, solution)
        var zoom = 1.0
        // DaVinci-aligned Cropping Ratio: minimum retained frame ratio (clamped to [0.25, 1.0]).
        let retainedMin = max(0.25, min(1.0, settings.croppingRatio))
        let maximum = 1.0 / retainedMin
        var samples = [Sample]()
        samples.reserveCapacity(path.count)
        for i in path.indices {
            let delta = (path[i] - target[i]) * weights[i]
            func candidate(_ amount: Double) -> (Sample, Double) {
                correction(time: steps[i].time, pose: path[i], delta: delta * amount)
            }
            var frame = candidate(1)
            if settings.autoZoom && frame.1 > maximum {
                var low = 0.0, high = 1.0
                frame = candidate(0)
                for _ in 0..<14 {
                    let mid = (low + high) / 2
                    let test = candidate(mid)
                    if test.1 <= maximum { low = mid; frame = test } else { high = mid }
                }
            }
            samples.append(frame.0)
            if settings.autoZoom { zoom = max(zoom, frame.1) }
        }
        if fitFrame { fitFraming(&samples, zoom:&zoom, settings:settings) }
        return TranslationStabilization(asset: asset, start: start, end: end, samples: samples,
                                         zoom: zoom, motion: self, settings: settings)
    }
}
