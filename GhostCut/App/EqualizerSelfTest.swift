import Foundation

/// The equalizer's checks, run at the end of the self-test.
extension SelfTest {
    static func equalizerChecks(project: Project, media: MediaStore) -> Bool {
        // The filter does what the settings say: a 1 kHz tone with Mid up, on one clip's stretch, then past its end.
        var eq = Equalizer()
        eq.mid = 6
        // Stereo, as the sound is: each channel filtered once.
        let rate = 48000.0, n = 48000
        var tone = (0..<n * 2).map { Float(0.1 * sin(2 * Double.pi * 1000 * Double($0 / 2) / rate)) }
        let filter = EqualizerFilter()
        tone.withUnsafeMutableBufferPointer {
            filter.process($0.baseAddress!, frames: n, channels: 2, rate: rate, at: 0, spans: [EqualizerSpan(start: 0, end: 0.5, eq: eq)])
        }
        func db(_ from: Int, _ to: Int) -> Double { 20 * log10(Double(tone[from * 2..<to * 2].map { abs($0) }.max() ?? 0) / 0.1) }
        let inside = db(12000, 24000), after = db(36000, 48000)
        let filtered = abs(inside - 6) < 0.3 && abs(after) < 0.3

        // Saved with the clip, and left out of a clip without one.
        var clip = Clip(trackID: UUID(), kind: .audio, start: 0, duration: 1)
        let plain = (try? JSONSerialization.jsonObject(with: JSONEncoder().encode(clip))) as? [String: Any]
        clip.eq = Equalizer.Preset.phoneCall.equalizer
        let kept = (try? JSONDecoder().decode(Clip.self, from: JSONEncoder().encode(clip)))?.eq == clip.eq
        let saved = kept && plain?["eq"] == nil && clip.eq?.preset == .phoneCall

        // An export's sound goes through it: everything turned down, the mix is much quieter.
        let down = Equalizer(-12, -12, -12)
        var phoned = project
        for i in phoned.clips.indices where phoned.clips[i].kind == .audio { phoned.clips[i].eq = down }
        func loudness(_ p: Project) -> Double? {
            CompositionBuilder.build(project: p, media: media, renderSize: CGSize(width: 16, height: 16), includeVideo: false, includeAudio: true)
                .flatMap { LoudnessMeter.measure($0) }?.lufs
        }
        let before = loudness(project), with = loudness(phoned)
        let exported = before != nil && with != nil && with! < before! - 3

        let good = filtered && saved && exported
        log("EQUALIZER \(good ? "OK" : "FAIL") filtered=\(filtered) (\(String(format: "%.2f", inside)) dB, after \(String(format: "%.2f", after))) saved=\(saved) exported=\(exported) \(before.map { String(format: "%.1f", $0) } ?? "-") → \(with.map { String(format: "%.1f", $0) } ?? "-") LUFS")
        return good
    }
}
