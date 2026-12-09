import Foundation

/// A clip's equalizer: Bass, Mid and Treble, each boosted or cut, and a low cut under the rumble.
struct Equalizer: Codable, Hashable {
    /// One band as the filter plays it.
    struct Band: Hashable {
        let hz: Double
        let db: Double
        /// How narrow the band is: higher is narrower.
        let q: Double
    }

    enum Preset: String, CaseIterable {
        case clearerVoice, backgroundMusic, fuller, crisper, phoneCall

        var title: String {
            switch self {
            case .clearerVoice: "Clearer Voice"
            case .backgroundMusic: "Background Music"
            case .phoneCall: "Phone Call"
            case .fuller: "Fuller"
            case .crisper: "Crisper"
            }
        }

        /// The name agents use: clearer_voice.
        var key: String { title.lowercased().replacingOccurrences(of: " ", with: "_") }

        var equalizer: Equalizer {
            switch self {
            case .clearerVoice: Equalizer(-2, 1.5, 2.5, cutRumble: true)
            case .backgroundMusic: Equalizer(1, -4, 1.5)
            case .phoneCall: Equalizer(-12, 4, -12, cutRumble: true)
            case .fuller: Equalizer(3, -1, -3)
            case .crisper: Equalizer(-1, 1, 4)
            }
        }
    }

    static let dbRange = -12.0...12.0
    /// The low cut: a high-pass at this frequency.
    static let rumbleHz = 80.0, rumbleQ = 0.71

    /// Off keeps the settings and leaves the sound alone.
    var on = true
    var cutRumble = false
    /// Below about 150 Hz, around 1 kHz, and above about 5 kHz, in dB.
    var bass = 0.0, mid = 0.0, treble = 0.0

    init() {}

    init(_ bass: Double, _ mid: Double, _ treble: Double, cutRumble: Bool = false) {
        self.bass = bass; self.mid = mid; self.treble = treble
        self.cutRumble = cutRumble
    }

    init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        func db(_ key: CodingKeys) throws -> Double {
            min(max(try c.decodeIfPresent(Double.self, forKey: key) ?? 0, Equalizer.dbRange.lowerBound), Equalizer.dbRange.upperBound)
        }
        on = try c.decodeIfPresent(Bool.self, forKey: .on) ?? true
        cutRumble = try c.decodeIfPresent(Bool.self, forKey: .cutRumble) ?? false
        bass = try db(.bass); mid = try db(.mid); treble = try db(.treble)
    }

    /// The bands the filter plays: a low shelf, a broad bell and a high shelf.
    var bands: [Band] { [Band(hz: 150, db: bass, q: 0.7), Band(hz: 1000, db: mid, q: 0.7), Band(hz: 5000, db: treble, q: 0.7)] }
    static let bandCount = 3

    /// It changes the sound: on, with the low cut or a slider off zero.
    var active: Bool { on && (cutRumble || bands.contains { abs($0.db) > 0.001 }) }

    /// The preset these settings are, if they're one.
    var preset: Preset? { Preset.allCases.first { $0.equalizer == self.with(on: true) } }

    private func with(on: Bool) -> Equalizer { var e = self; e.on = on; return e }
}

/// A clip's equalizer over its stretch of the timeline.
struct EqualizerSpan: Hashable {
    let start: Double
    let end: Double
    let eq: Equalizer
}

extension Project {
    /// The equalizers that change the sound, by audio track, in timeline order.
    var equalizerSpans: [UUID: [EqualizerSpan]] {
        var out: [UUID: [EqualizerSpan]] = [:]
        for c in clips where c.kind == .audio {
            if let eq = c.eq, eq.active { out[c.trackID, default: []].append(EqualizerSpan(start: c.start, end: c.end, eq: eq)) }
        }
        return out.mapValues { $0.sorted { $0.start < $1.start } }
    }
}

extension EqualizerFilter {
    /// Filters interleaved samples that start at timeline time `at`, each clip's stretch with its own settings (and
    /// none between them), gliding from one to the next.
    func process(_ samples: UnsafeMutablePointer<Float>, frames: Int, channels: Int, rate: Double, at: Double, spans: [EqualizerSpan]) {
        var done = 0
        while done < frames {
            let now = at + Double(done) / rate
            let span = spans.first { now >= $0.start - 1e-9 && now < $0.end }
            let next = spans.lazy.flatMap { [$0.start, $0.end] }.filter { $0 > now + 1e-9 }.min() ?? .infinity
            let n = next.isFinite ? min(frames - done, max(1, Int(((next - now) * rate).rounded(.up)))) : frames - done
            set(span?.eq)
            if !passes { process(samples + done * channels, frames: n, channels: channels, rate: rate) }
            done += n
        }
    }
}
