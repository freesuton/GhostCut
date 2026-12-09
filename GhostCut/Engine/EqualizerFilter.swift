import Accelerate

/// The equalizer's sound: the low cut and the three bands as four filters in a row (Accelerate's biquads), run over
/// interleaved Float samples. New settings are glided to sample by sample, so a change never clicks.
/// Not safe across threads: each stream owns its own and uses it on one queue.
final class EqualizerFilter {
    /// One filter's coefficients (RBJ cookbook), divided by a0: b0, b1, b2, a1, a2.
    enum Co {
        static let flat: [Double] = [1, 0, 0, 0, 0]

        /// Filters need their frequency under half the sample rate; this keeps it clear of that edge.
        private static func angle(_ hz: Double, _ rate: Double) -> Double { 2 * Double.pi * min(hz, 0.45 * rate) / rate }

        static func bell(_ hz: Double, _ db: Double, _ q: Double, _ rate: Double) -> [Double] {
            let a = pow(10, db / 40), w = angle(hz, rate), al = sin(w) / (2 * q), c = cos(w), a0 = 1 + al / a
            return [(1 + al * a) / a0, -2 * c / a0, (1 - al * a) / a0, -2 * c / a0, (1 - al / a) / a0]
        }

        static func shelf(high: Bool, _ hz: Double, _ db: Double, _ q: Double, _ rate: Double) -> [Double] {
            let a = pow(10, db / 40), w = angle(hz, rate), c = (high ? -1 : 1) * cos(w), s = 2 * a.squareRoot() * sin(w) / (2 * q)
            let a0 = (a + 1) + (a - 1) * c + s, k: Double = high ? -1 : 1
            return [a * ((a + 1) - (a - 1) * c + s) / a0, k * 2 * a * ((a - 1) - (a + 1) * c) / a0,
                    a * ((a + 1) - (a - 1) * c - s) / a0, k * -2 * ((a - 1) + (a + 1) * c) / a0, ((a + 1) + (a - 1) * c - s) / a0]
        }

        static func highPass(_ hz: Double, _ q: Double, _ rate: Double) -> [Double] {
            let w = angle(hz, rate), c = cos(w), al = sin(w) / (2 * q), a0 = 1 + al
            return [(1 + c) / 2 / a0, -(1 + c) / a0, (1 + c) / 2 / a0, -2 * c / a0, (1 - al) / a0]
        }
    }

    private static let sections = 1 + Equalizer.bandCount
    private var setup: vDSP_biquadm_Setup?
    private var channels = 0, rate = 0.0
    private var target: Equalizer?
    /// The next settings land at once, not gliding: nothing has played yet, or it jumped elsewhere.
    private var jump = true
    /// Frames still to filter after the equalizer went, while the filters glide back to nothing.
    private var fading = 0

    /// Nothing to do: the caller can leave the samples alone.
    private(set) var passes = true

    deinit { if let setup { vDSP_biquadm_DestroySetup(setup) } }

    /// Every section's coefficients, for every channel (section by section).
    private func coefficients() -> [Double] {
        var one = Array(repeating: Co.flat, count: Self.sections)
        if let eq = target {
            if eq.cutRumble { one[0] = Co.highPass(Equalizer.rumbleHz, Equalizer.rumbleQ, rate) }
            for (i, b) in eq.bands.enumerated() where abs(b.db) > 0.001 {
                one[i + 1] = i == 1 ? Co.bell(b.hz, b.db, b.q, rate) : Co.shelf(high: i == 2, b.hz, b.db, b.q, rate)
            }
        }
        return one.flatMap { Array(repeating: $0, count: channels).flatMap { $0 } }
    }

    private func apply() {
        guard let setup else { return }
        let c = coefficients(), s = vDSP_Length(Self.sections), n = vDSP_Length(channels)
        if jump {
            vDSP_biquadm_SetCoefficientsDouble(setup, c, 0, 0, s, n)
        } else {
            // About 10 ms to arrive.
            vDSP_biquadm_SetTargetsDouble(setup, c, Float(1 / (0.003 * rate)), 1e-6, 0, 0, s, n)
        }
    }

    /// The settings to play. Nil, or one that's switched off or flat, leaves the sound alone.
    func set(_ eq: Equalizer?) {
        let live = eq?.active == true ? eq : nil
        guard live != target else { return }
        if live == nil, !jump { fading = Int(0.05 * max(rate, 48000)) }
        target = live
        apply()
        passes = target == nil && fading == 0
    }

    /// Forgets what went through: for a jump to another place in the sound. Settings land at once after it.
    func reset() {
        if let setup { vDSP_biquadm_ResetState(setup) }
        jump = true
        fading = 0
        apply()
        passes = target == nil
    }

    /// Filters `frames` frames of interleaved samples in place.
    func process(_ samples: UnsafeMutablePointer<Float>, frames: Int, channels ch: Int, rate r: Double) {
        guard frames > 0, ch > 0, r > 0 else { return }
        if setup == nil || ch != channels || r != rate {
            if let setup { vDSP_biquadm_DestroySetup(setup) }
            channels = ch
            rate = r
            jump = true
            setup = vDSP_biquadm_CreateSetup(coefficients(), vDSP_Length(Self.sections), vDSP_Length(ch))
        }
        guard let setup else { return }
        jump = false
        let ins = (0..<ch).map { UnsafePointer(samples + $0) }, outs = (0..<ch).map { samples + $0 }
        ins.withUnsafeBufferPointer { i in
            outs.withUnsafeBufferPointer { o in
                vDSP_biquadm(setup, UnsafeMutablePointer(mutating: i.baseAddress!), vDSP_Stride(ch),
                             UnsafeMutablePointer(mutating: o.baseAddress!), vDSP_Stride(ch), vDSP_Length(frames))
            }
        }
        if target == nil { fading = max(0, fading - frames) }
        passes = target == nil && fading == 0
    }
}
