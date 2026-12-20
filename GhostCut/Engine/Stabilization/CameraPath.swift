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
    // Despike 1-2 frame rotational/scale outliers (e.g. animated burned-in captions or
    // foreground parallax) by cross-checking against translation RANSAC consensus and local MAD.
    typealias Pose = SIMD4<Double>
    private static func median(_ values: [Double]) -> Double {
        guard !values.isEmpty else { return 0 }
        let s = values.sorted()
        let m = s.count / 2
        return s.count % 2 == 1 ? s[m] : 0.5 * (s[m - 1] + s[m])
    }

    private func poses(_ mode: StabilizationSettings.Mode) -> [Pose] {
        var out = Array(repeating: Pose.zero, count: steps.count)
        var start = 0
        while start < steps.count {
            var end = start + 1
            while end < steps.count && steps[end].segment == steps[start].segment { end += 1 }
            if mode == .translation {
                var p = Pose.zero
                for i in (start + 1)..<end {
                    p.x -= steps[i].dx
                    p.y -= steps[i].dy
                    out[i] = p
                }
            } else {
                var medAng = Array(repeating: 0.0, count: end - start)
                var medSc = Array(repeating: 0.0, count: end - start)
                var devAng = [Double](), devSc = [Double]()
                for i in (start + 1)..<end {
                    let lo = max(start + 1, i - 4), hi = min(end - 1, i + 4)
                    let ma = Self.median((lo...hi).map { steps[$0].angle })
                    let ms = Self.median((lo...hi).map { steps[$0].logScale })
                    medAng[i - start] = ma
                    medSc[i - start] = ms
                    devAng.append(abs(steps[i].angle - ma))
                    devSc.append(abs(steps[i].logScale - ms))
                }
                let madAng = max(0.0010, 1.4826 * Self.median(devAng))
                let madSc = max(0.0012, 1.4826 * Self.median(devSc))
                var p = Pose.zero
                for i in (start + 1)..<end {
                    let s = steps[i]
                    let ma = medAng[i - start], ms = medSc[i - start]
                    let ca = min(ma + 2.2 * madAng, max(ma - 2.2 * madAng, s.angle))
                    let cs = min(ms + 2.2 * madSc, max(ms - 2.2 * madSc, s.logScale))
                    // s.dx and s.x share frame-height units; large disagreement or missing 4-quadrant
                    // projective support flags foreground/caption leverage.
                    let disc = hypot(s.x - s.dx, s.y - s.dy)
                    var trust: Double
                    if disc <= 0.0010 {
                        trust = 1.0
                    } else {
                        let r = (disc - 0.0010) / 0.0010
                        trust = 1.0 / (1.0 + r * r)
                    }
                    if s.homography?.isEmpty == true { trust *= 0.2 }
                    let ux = s.dx + trust * (s.x - s.dx)
                    let uy = s.dy + trust * (s.y - s.dy)
                    let ua = ma + trust * (ca - ma)
                    let us = ms + trust * (cs - ms)
                    p.z -= ua
                    p.w -= us
                    let a = exp(p.w) * cos(p.z), b = exp(p.w) * sin(p.z)
                    p.x -= a * ux - b * uy
                    p.y -= b * ux + a * uy
                    out[i] = p
                }
            }
            start = end
        }
        return out
    }

    // Blend local-linear pan preservation (at low/moderate Smooth) with Gaussian tripod
    // damping (at high Smooth + high Cropping Ratio), while keeping logScale on a tight
    // local-linear filter so 3D forward dolly walks never suffer digital zoom-pumping.
    func targets(_ path: [Pose], _ settings: StabilizationSettings, cornerAxes: Bool = false) throws -> [Pose] {
        var result = path
        var start = 0
        let smooth = max(0, min(1, settings.smooth))
        let ratio = max(0, min(1, settings.croppingRatio))
        // Higher Cropping Ratio allows more cropping headroom and stronger stabilization.
        let headroom = ratio
        let cropScale = settings.autoZoom ? (0.15 + 1.70 * headroom) : 1.0
        let sigma = (0.04 + 0.40 * smooth + 1.80 * smooth * smooth) * cropScale
        let sigmaScale = min(0.20, sigma)
        let tripod = pow(smooth, 1.3) * (settings.autoZoom ? min(1.0, headroom * 1.25) : 0.0)
        while start < path.count {
            var end = start + 1
            while end < path.count && steps[end].segment == steps[start].segment { end += 1 }
            var left = start
            var leftSc = start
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
                    w += weight; wt += weight * t; wtt += weight * t * t
                    let d = (path[j] - path[i]) * weight
                    v += d; vt += d * t
                }
                let avg = w > 1e-12 ? v / w : .zero
                let det = w * wtt - wt * wt
                let lin = det > 1e-12 ? (v * wtt - vt * wt) / det : avg
                if cornerAxes {
                    result[i] = path[i] + lin * (1.0 - tripod) + avg * tripod
                } else {
                    result[i].x = path[i].x + (1.0 - tripod) * lin.x + tripod * avg.x
                    result[i].y = path[i].y + (1.0 - tripod) * lin.y + tripod * avg.y
                    let rotTripod = 0.35 * tripod
                    result[i].z = path[i].z + (1.0 - rotTripod) * lin.z + rotTripod * avg.z
                    // Tight local-linear smoothing on logScale removes scale jitter without counter-zooming dolly moves.
                    while leftSc < i && time - steps[leftSc].time > 3 * sigmaScale { leftSc += 1 }
                    var sw = 0.0, swt = 0.0, swtt = 0.0, sv = 0.0, svt = 0.0
                    for j in leftSc..<end {
                        let t = steps[j].time - time
                        if t > 3 * sigmaScale { break }
                        let weight = exp(-0.5 * t * t / (sigmaScale * sigmaScale))
                        sw += weight; swt += weight * t; swtt += weight * t * t
                        let dw = (path[j].w - path[i].w) * weight
                        sv += dw; svt += dw * t
                    }
                    let sdet = sw * swtt - swt * swt
                    let slin = sdet > 1e-12 ? (sv * swtt - svt * swt) / sdet : (sw > 1e-12 ? sv / sw : 0)
                    result[i].w = path[i].w + slin
                }
            }
            if settings.optimizePath != false && !settings.cameraLock && smooth > 0 {
                let times = steps[start..<end].map(\.time)
                let axisBudgets: [Double] = !settings.autoZoom ? [1e6, 1e6, 1e6, 1e6] :
                    cornerAxes ? [0.5 * headroom, 0.5 * headroom, 0.5 * headroom, 0.5 * headroom] :
                    [0.5 * headroom * aspect, 0.5 * headroom, 0.35 * headroom, 0.15 * headroom]
                let effectiveSmooth = min(1.5, smooth * cropScale)
                let axisCount = cornerAxes ? 4 : 3 // Keep logScale purely on its dolly-preserving filter.
                for axis in 0..<axisCount {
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
        let target = try targets(path, settings)
        var zoom = 1.0
        // Higher Cropping Ratio allows more cropping (0.0 = no crop, 0.5 = up to 50% crop, 0.75+ = up to 75% crop).
        let retainedMin = max(0.25, min(1.0, 1.0 - max(0, min(1, settings.croppingRatio))))
        let maximum = 1.0 / retainedMin
        var amounts = Array(repeating: 1.0, count: path.count)
        if settings.autoZoom {
            for i in path.indices {
                let delta = (path[i] - target[i]) * weights[i]
                if correction(time: steps[i].time, pose: path[i], delta: delta).1 > maximum {
                    var low = 0.0, high = 1.0
                    for _ in 0..<14 {
                        let mid = (low + high) / 2
                        if correction(time: steps[i].time, pose: path[i], delta: delta * mid).1 <= maximum { low = mid } else { high = mid }
                    }
                    amounts[i] = low
                }
            }
            // Smooth per-frame attenuation factors so riding the crop ceiling never injects raw frame-to-frame jitter.
            let rawAmounts = amounts
            for i in path.indices {
                let lo = max(0, i - 3), hi = min(path.count - 1, i + 3)
                var wsum = 0.0, asum = 0.0
                for j in lo...hi where steps[j].segment == steps[i].segment {
                    let d = Double(j - i)
                    let k = exp(-0.5 * d * d / 2.25)
                    wsum += k; asum += rawAmounts[j] * k
                }
                if wsum > 0 { amounts[i] = min(rawAmounts[i], asum / wsum) }
            }
        }
        var samples = [Sample]()
        samples.reserveCapacity(path.count)
        for i in path.indices {
            let delta = (path[i] - target[i]) * (weights[i] * amounts[i])
            let frame = correction(time: steps[i].time, pose: path[i], delta: delta)
            samples.append(frame.0)
            if settings.autoZoom { zoom = max(zoom, frame.1) }
        }
        if fitFrame { fitFraming(&samples, zoom:&zoom, settings:settings) }
        return TranslationStabilization(asset: asset, start: start, end: end, samples: samples,
                                         zoom: zoom, motion: self, settings: settings)
    }
}
