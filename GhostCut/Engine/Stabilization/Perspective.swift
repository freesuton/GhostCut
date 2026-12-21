import Foundation
import simd

/// Centered unit-frame coordinates, clockwise in source (top-down) order.
struct WarpQuad: Codable, Hashable {
    typealias Point = SIMD2<Double>
    var tl = Point(-0.5,-0.5), tr = Point(0.5,-0.5)
    var br = Point(0.5,0.5), bl = Point(-0.5,0.5)

    func projected(by h: simd_double3x3) -> WarpQuad? {
        func project(_ p: Point) -> Point? {
            let v = h * SIMD3(p.x,p.y,1)
            guard v.z > 0.1, v.z < 10, v.x.isFinite, v.y.isFinite else { return nil }
            return Point(v.x/v.z, v.y/v.z)
        }
        guard let a = project(tl), let b = project(tr), let c = project(br), let d = project(bl) else { return nil }
        return WarpQuad(tl:a,tr:b,br:c,bl:d)
    }

    // Map the centered unit square onto a four-corner trajectory target.
    func matrix() -> simd_double3x3? {
        let x = tr-br, y = bl-br, r = tl-tr+br-bl
        let det = cross(x,y)
        guard abs(det) > 1e-6 else { return nil }
        let g = cross(r,y)/det, h = cross(x,r)/det
        let u = SIMD3(tr*(1+g)-tl, g), v = SIMD3(bl*(1+h)-tl, h)
        return simd_double3x3(u, v, SIMD3(tl,1) + (u+v)*0.5)
    }

    func blend(_ weight: Double) -> WarpQuad {
        let q = WarpQuad()
        return WarpQuad(tl:q.tl+(tl-q.tl)*weight, tr:q.tr+(tr-q.tr)*weight,
                        br:q.br+(br-q.br)*weight, bl:q.bl+(bl-q.bl)*weight)
    }

    /// Limit the corner displacement contributed by shear, anisotropic scale
    /// and perspective. Fit in image coordinates so roll stays rigid at any aspect.
    func limitingDistortion(aspect: Double) -> WarpQuad {
        let center = (tl + tr + br + bl) * 0.25
        let right = (tr + br - tl - bl) * 0.5
        let down = (bl + br - tl - tr) * 0.5
        let a = (right.x * aspect * aspect + down.y) / (aspect * aspect + 1)
        let b = aspect * (right.y - down.x) / (aspect * aspect + 1)
        let halfRight = Point(a, b * aspect) * 0.5
        let halfDown = Point(-b / aspect, a) * 0.5
        let fitted = WarpQuad(tl: center - halfRight - halfDown, tr: center + halfRight - halfDown,
                              br: center + halfRight + halfDown, bl: center - halfRight + halfDown)
        let pixels = Point(aspect, 1)
        let residual = max(simd_length((tl - fitted.tl) * pixels), simd_length((tr - fitted.tr) * pixels),
                           simd_length((br - fitted.br) * pixels), simd_length((bl - fitted.bl) * pixels))
        // Leave moderate perspective keystone corrections intact. Ease into an 8.5% ceiling
        // so pitch/yaw stabilization works clearly without folding edges.
        let knee = 0.045, limit = 0.085
        guard residual > knee else { return self }
        let bounded = knee + (limit - knee) * (1 - exp(-(residual - knee) / (limit - knee)))
        let amount = bounded / residual
        return WarpQuad(tl: fitted.tl + amount * (tl - fitted.tl), tr: fitted.tr + amount * (tr - fitted.tr),
                        br: fitted.br + amount * (br - fitted.br), bl: fitted.bl + amount * (bl - fitted.bl))
    }

    private func cross(_ a: Point, _ b: Point) -> Double { a.x*b.y-a.y*b.x }

    // Each oriented edge defines a half plane. Its nearest output corner must
    // stay inside. Reject folds, severe stretch and opposing-edge imbalance.
    func requiredZoom() -> Double? {
        let p = [tl,tr,br,bl]
        var z = 1.0
        for i in 0..<4 {
            let side = p[(i+1)%4]-p[i]
            let next = p[(i+2)%4]-p[(i+1)%4]
            let opposite = p[(i+3)%4]-p[(i+2)%4]
            let room = cross(p[i],side)
            guard room > 0.01, cross(side,next) > 0.45,
                  simd_length(side) < 1.65, simd_length(side) < 1.32*simd_length(opposite) else { return nil }
            z = max(z, (abs(side.x)+abs(side.y))*0.5/room)
        }
        return z
    }
}

extension CameraMotion {
    private func matrix(_ s: Step) -> simd_double3x3 {
        if let h = s.homography, h.count == 8 {
            return simd_double3x3(SIMD3(h[0],h[3],h[6]), SIMD3(h[1],h[4],h[7]), SIMD3(h[2],h[5],1))
        }
        let a = cos(s.angle)*exp(s.logScale), b = sin(s.angle)*exp(s.logScale)
        return simd_double3x3(SIMD3(a,b*aspect,0), SIMD3(-b/aspect,a,0), SIMD3(s.x/aspect,s.y,1))
    }

    func solvePerspective(_ settings: StabilizationSettings, asset: UUID, start: Double, end: Double,
                          lockedZoom: Double? = nil) throws -> TranslationStabilization {
        var safe = settings
        safe.mode = .similarity
        let fallback = try solve(safe, asset: asset, start: start, end: end, fitFrame: false)
        var frames = [simd_double3x3]()
        var upper = [Pose](), lower = [Pose]()
        var accumulated = matrix_identity_double3x3
        var segment = -1
        var localSteps = [Step]()
        var group = 0
        let unit = WarpQuad()
        // Rebase before drift can take the reference plane through infinity.
        for s in steps {
            var h = matrix(s) * accumulated
            var corners = unit.projected(by: h)
            if segment != s.segment || corners == nil || abs(h.determinant) < 0.05 ||
                abs(h.determinant) > 20 || abs(h.columns.2.z) < 0.2 {
                h = matrix_identity_double3x3
                corners = unit
                group += 1
            }
            segment = s.segment
            accumulated = h * (1/h.columns.2.z)
            frames.append(accumulated)
            let q = corners ?? unit
            upper.append(Pose(q.tl.x,q.tl.y,q.tr.x,q.tr.y))
            lower.append(Pose(q.bl.x,q.bl.y,q.br.x,q.br.y))
            localSteps.append(Step(time:s.time, segment:group, dx:0, dy:0, x:0, y:0, angle:0, logScale:0))
        }
        let local = CameraMotion(aspect:aspect, steps:localSteps)
        let weights = local.confidenceWeights(settings)
        let top = try local.targets(upper, settings, cornerAxes: true), bottom = try local.targets(lower, settings, cornerAxes: true)
        var samples = fallback.samples
        let cap = 1.0 / max(0.25, min(1.0, 1.0 - max(0, min(1, settings.croppingRatio))))
        var zoom = 1.0
        for i in frames.indices {
            if i.isMultiple(of: 100) { try Task.checkCancellation() }
            let t = top[i], b = bottom[i]
            let target = WarpQuad(tl: .init(t.x,t.y), tr: .init(t.z,t.w), br: .init(b.z,b.w), bl: .init(b.x,b.y))
            guard let h = target.matrix(), let warp = unit.projected(by:h * frames[i].inverse) else {
                zoom = max(zoom, fallback.zoom)
                continue
            }
            let limited = warp.blend(weights[i]).limitingDistortion(aspect: aspect)
            guard let needed = limited.requiredZoom() else {
                zoom = max(zoom, fallback.zoom)
                continue
            }
            var weight = 1.0
            if settings.autoZoom && needed > cap {
                var lo = 0.0, hi = weight
                for _ in 0..<14 {
                    let mid = (lo+hi)/2
                    if (limited.blend(mid).requiredZoom() ?? .infinity) <= cap { lo = mid } else { hi = mid }
                }
                weight = lo
            }
            let q = limited.blend(weight)
            samples[i].quad = q
            if settings.autoZoom { zoom = max(zoom, q.requiredZoom() ?? cap) }
        }
        fitFraming(&samples, zoom:&zoom, settings:settings)
        if let lockedZoom, lockedZoom > 1.0 { zoom = max(zoom, lockedZoom) }
        return TranslationStabilization(asset: asset, start: start, end: end, samples: samples,
                                        zoom: zoom, motion: self, settings: settings)
    }
}

extension CameraMotion {
    /// Find a single small framing adjustment for the entire shot. Optimizing
    /// the worst edge over time reduces zoom without adding any camera motion.
    func fitFraming(_ samples: inout [Sample], zoom: inout Double, settings: StabilizationSettings) {
        guard settings.optimizePath != false, settings.autoZoom, !settings.cameraLock,
              zoom > 1.005, !samples.isEmpty else { return }
        typealias Point = SIMD2<Double>
        var planes = [SIMD3<Double>]()
        planes.reserveCapacity(4*samples.count)
        let unit = WarpQuad()
        for s in samples {
            func map(_ p: Point) -> Point {
                let a = s.a ?? 1, b = s.b ?? 0
                return Point(p.x*a - p.y*b/aspect + s.x, p.x*b*aspect + p.y*a + s.y)
            }
            let q = s.quad ?? WarpQuad(tl:map(unit.tl), tr:map(unit.tr), br:map(unit.br), bl:map(unit.bl))
            let points = [q.tl,q.tr,q.br,q.bl]
            for i in 0..<4 {
                let p = points[i], edge = points[(i+1)%4]-p
                let normal = Point(edge.y,-edge.x) * (2 / (abs(edge.x)+abs(edge.y)))
                planes.append(SIMD3(normal,simd_dot(normal,p)))
            }
        }
        var offset = Point.zero
        var retained = 1/zoom
        // Multiscale search bounded to 1.5% on each axis, favoring the original center on ties.
        for step in [0.01,0.005,0.0025,0.00125,0.000625] {
            let origin = offset
            for dx in [-step,0,step] {
                for dy in [-step,0,step] where dx != 0 || dy != 0 {
                    let trial = origin + Point(dx,dy)
                    if max(abs(trial.x),abs(trial.y)) > 0.015 { continue }
                    var room = 1.0
                    for plane in planes {
                        room = min(room, simd_dot(plane,SIMD3(trial,1)))
                        if room <= retained { break }
                    }
                    if room - 0.04 * simd_length(trial) > retained - 0.04 * simd_length(offset) + 1e-6 && room >= retained { retained = room; offset = trial }
                }
            }
        }
        guard offset != .zero else { return }
        zoom = 1/retained
        for i in samples.indices {
            let s = samples[i]
            var quad = s.quad
            if var q = quad {
                q.tl += offset; q.tr += offset; q.bl += offset; q.br += offset
                quad = q
            }
            samples[i] = Sample(time:s.time, x:s.x+offset.x, y:s.y+offset.y, a:s.a, b:s.b, quad:quad)
        }
    }
}
