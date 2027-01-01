import AVFoundation
import Combine

/// Always key by forward source samples. Timeline moves and switching outputs
/// must not invalidate analysis. Include the sound under adjacent transitions.
struct SeparationKey: Hashable {
    let asset: UUID
    let reversed: Bool
    let samples: Range<Int64>
    let total: Int64

    init?(_ clip: Clip, in project: Project) {
        guard clip.usesSeparation, let id = clip.assetID, let duration = project.asset(id)?.duration,
              duration.isFinite, duration > 0, duration < 1e10 else { return nil }
        asset = id
        reversed = clip.playsBackwards
        let x = project.audioCrossfade(clip)
        let first = clip.sourceTime(at: clip.start - x.leadIn)
        let last = clip.sourceTime(at: clip.end + x.tailOut)
        guard first.isFinite, last.isFinite else { return nil }
        let rate = AudioEnhancer.rate
        total = max(1, Int64((duration * rate).rounded()))
        func sample(_ t: Double) -> Int64 { Int64((min(duration, max(0, t)) * rate).rounded()) }
        let lo = min(total - 1, sample(reversed ? duration - last : first))
        samples = lo..<max(lo + 1, sample(reversed ? duration - first : last))
    }

    func contains(_ other: SeparationKey) -> Bool {
        asset == other.asset && reversed == other.reversed && total == other.total &&
            samples.lowerBound <= other.samples.lowerBound && samples.upperBound >= other.samples.upperBound
    }
}

enum SeparationLabels {
    static var chinese: Bool { Locale.preferredLanguages.first?.hasPrefix("zh") == true }
    static var title: String { chinese ? "音频分离" : "Audio Separation" }

    static func choice(_ mode: VoiceIsolation.Mode?) -> String {
        switch mode {
        case .voice: return chinese ? "只保留人声" : "Keep Voice Only"
        case .background: return chinese ? "只保留背景音" : "Keep Background Only"
        case nil: return chinese ? "还原原声" : "Restore Original Audio"
        }
    }
}

extension Clip {
    var usesSeparation: Bool {
        kind == .audio && assetID != nil && voiceIsolation?.on == true && voiceIsolation?.mode != nil
    }
    func matchesAudioSeparation(_ mode: VoiceIsolation.Mode?) -> Bool {
        guard let effect = voiceIsolation, effect.on else { return mode == nil }
        return mode != nil && effect.mode == mode
    }
}

extension Project {
    func audioSeparationClips(for ids: Set<UUID>) -> [Clip] {
        let links = Set(clips.lazy.filter { $0.kind == .video && ids.contains($0.id) }.compactMap(\.linkID))
        return clips.filter { clip in
            clip.kind == .audio && (ids.contains(clip.id) || clip.linkID.map(links.contains) == true)
        }
    }
}

@MainActor
extension EditorModel {
    func setAudioSeparation(_ mode: VoiceIsolation.Mode?, for ids: Set<UUID>) {
        mutate { project in
            for index in project.clips.indices where ids.contains(project.clips[index].id) {
                let clip = project.clips[index]
                guard clip.kind == .audio, !project.isLocked(clip.trackID) else { continue }
                project.clips[index].voiceIsolation = mode.map { VoiceIsolation(mode: $0) }
            }
        }
    }
}

@MainActor
final class AudioSeparationStore: ObservableObject {
    struct Sound {
        let file: AVURLAsset
        let track: AVAssetTrack
        let range: CMTimeRange
        /// Source time corresponding to sample zero of this local WAV.
        let origin: Double
    }
    private struct Job {
        let token: UUID
        let task: Task<Void, Never>
    }
    private var jobs: [SeparationKey: Job] = [:]
    private var ready: [SeparationKey: [VoiceIsolation.Mode: Sound]] = [:]
    private var exporting: [SeparationKey: Int] = [:]
    @Published private(set) var progress: [SeparationKey: Double] = [:]
    @Published private(set) var failures: [SeparationKey: String] = [:]

    private func pair(for key: SeparationKey) -> [VoiceIsolation.Mode: Sound]? {
        ready[key] ?? ready.first(where: { $0.key.contains(key) })?.value
    }

    func sound(_ c: Clip, in project: Project) -> Sound? {
        guard let key = SeparationKey(c, in: project), let mode = c.voiceIsolation?.mode else { return nil }
        return pair(for: key)?[mode]
    }

    func status(_ key: SeparationKey) -> String {
        if pair(for: key) != nil { return "ready" }
        if failures[key] != nil { return "failed" }
        return jobs[key] == nil ? "pending" : "processing"
    }

    func forget(_ id: UUID) {
        for key in Set(jobs.keys).union(ready.keys).union(failures.keys) where key.asset == id {
            cancel(key)
            ready[key] = nil
            failures[key] = nil
        }
    }

    func jobToken(_ key: SeparationKey) -> UUID? { jobs[key]?.token }

    func cancelAgentJob(_ key: SeparationKey, token: UUID) {
        guard jobs[key]?.token == token, exporting[key] == nil else { return }
        cancel(key)
        // Prevent a playback rebuild from immediately restarting cancelled inference.
        failures[key] = "Separation stopped. Retry or restore Original."
    }

    private func cancel(_ key: SeparationKey) {
        jobs.removeValue(forKey: key)?.task.cancel()
        progress[key] = nil
    }

    func update(_ audio: [Clip], in project: Project, media: MediaStore) {
        let keys = Set(audio.compactMap { SeparationKey($0, in: project) })
        for key in Array(jobs.keys) where !keys.contains(key) && exporting[key] == nil { cancel(key) }
        for key in keys.sorted(by: { $0.samples.count > $1.samples.count }) { start(key, media: media) }
    }

    func retry(_ keys: Set<SeparationKey>, media: MediaStore) {
        for key in keys where failures[key] != nil {
            failures[key] = nil
            start(key, media: media)
        }
    }

    func prepareForExport(_ project: Project, media: MediaStore) async throws {
        let keys = Set(project.clips.compactMap { SeparationKey($0, in: project) })
        for key in keys {
            exporting[key, default: 0] += 1
            start(key, media: media)
        }
        defer {
            for key in keys {
                if exporting[key] == 1 { exporting[key] = nil }
                else { exporting[key]? -= 1 }
            }
        }
        for key in keys {
            await jobs[key]?.task.value
            guard pair(for: key) != nil else {
                throw AudioEnhancer.Failure(message: failures[key] ?? "Separated audio unavailable. Retry or restore Original.")
            }
        }
    }

    private func start(_ key: SeparationKey, media: MediaStore) {
        guard pair(for: key) == nil, jobs[key] == nil, failures[key] == nil,
              let rt = media.runtimes[key.asset], let track = rt.audioTrack else { return }
        let token = UUID()
        let task = Task { [weak self, weak media] in
            guard let self, self.jobs[key]?.token == token else { return }
            self.progress[key] = 0
            defer {
                if self.jobs[key]?.token == token {
                    self.jobs[key] = nil
                    self.progress[key] = nil
                }
            }
            do {
                // A trim gesture can issue many consecutive edits. Avoid decoding each intermediate range.
                if self.exporting[key] == nil { try await Task.sleep(nanoseconds: 180_000_000) }
                let result = try await SeparationWorker.shared.render(rt.asset, track: track, key: key) { [weak self] value in
                    Task { @MainActor in
                        guard let self, self.jobs[key]?.token == token else { return }
                        self.progress[key] = value
                    }
                }
                var pair: [VoiceIsolation.Mode: Sound] = [:]
                for (mode, url) in result.files {
                    let file = AVURLAsset(url: url, options: [AVURLAssetPreferPreciseDurationAndTimingKey: true])
                    guard let sound = try await file.loadTracks(withMediaType: .audio).first else {
                        throw AudioEnhancer.Failure(message: "Couldn't read separated sound.")
                    }
                    pair[mode] = Sound(file: file, track: sound, range: try await sound.load(.timeRange), origin: result.origin)
                }
                guard self.jobs[key]?.token == token, media?.runtimes[key.asset] === rt else { return }
                self.ready[key] = pair
                media?.onEnhanceReady?()
            } catch {
                if !Task.isCancelled, self.jobs[key]?.token == token { self.failures[key] = error.localizedDescription }
            }
        }
        jobs[key] = Job(token: token, task: task)
    }
}

/// Serialize memory-heavy inference even when several documents are open.
private actor SeparationWorker {
    static let shared = SeparationWorker()
    typealias Failure = AudioEnhancer.Failure
    typealias Files = [VoiceIsolation.Mode: URL]

    private func files(in dir: URL) -> Files {
        [.voice: dir.appendingPathComponent("voice.wav"), .background: dir.appendingPathComponent("background.wav")]
    }

    private func valid(_ dir: URL, count: Int64? = nil) -> Bool {
        var frames = count
        for url in files(in: dir).values {
            guard let file = try? AVAudioFile(forReading: url), file.length > 0,
                  file.processingFormat.sampleRate == 48000, file.processingFormat.channelCount == 2,
                  frames == nil || file.length == frames else { return false }
            frames = file.length
        }
        return true
    }

    private func reverse(_ source: URL, to url: URL) throws {
        let input = try AVAudioFile(forReading: source)
        let output = try AVAudioFile(forWriting: url, settings: input.fileFormat.settings)
        guard let buffer = AVAudioPCMBuffer(pcmFormat: input.processingFormat, frameCapacity: 65536),
              let data = buffer.floatChannelData else { throw Failure(message: "Couldn't allocate audio buffer.") }
        var end = input.length
        while end > 0 {
            try Task.checkCancellation()
            let n = min(end, Int64(buffer.frameCapacity))
            end -= n
            input.framePosition = end
            try input.read(into: buffer, frameCount: AVAudioFrameCount(n))
            guard buffer.frameLength == n else { throw Failure(message: "Incomplete audio while reversing.") }
            for channel in 0..<2 {
                var samples = UnsafeMutableBufferPointer(start: data[channel], count: Int(n))
                samples.reverse()
            }
            try output.write(from: buffer)
        }
    }

    struct Result {
        let files: Files
        let origin: Double
    }

    func render(_ asset: AVURLAsset, track: AVAssetTrack, key: SeparationKey,
                progress: @escaping @Sendable (Double) -> Void) async throws -> Result {
        try Task.checkCancellation()
        let fm = FileManager.default
        let old = AudioEnhancer.folder.appendingPathComponent("BandIt-v2-fp32-r1", isDirectory: true)
        let name = ReverseAudio.cacheName(for: asset.url) + "-\(track.trackID)"
        let legacy = old.appendingPathComponent(name, isDirectory: true)
        let root = AudioEnhancer.folder.appendingPathComponent("BandIt-v2-fp32-r2", isDirectory: true)
            .appendingPathComponent(name, isDirectory: true)
        try fm.createDirectory(at: root, withIntermediateDirectories: true)

        // Cache the exact sample interval with a small amount of context for the model.
        // A split or shorter trim can also reuse any larger, complete pair on disk.
        let pad: Int64 = 12000
        var span = max(0, key.samples.lowerBound - pad)..<min(key.total, key.samples.upperBound + pad)
        func folder(_ range: Range<Int64>, reverse: Bool = false) -> URL {
            root.appendingPathComponent("\(range.lowerBound)-\(range.upperBound)" + (reverse ? "-reverse" : ""))
        }
        var forward = folder(span)
        if valid(legacy, count: key.total) {
            span = 0..<key.total
            forward = legacy
        } else if !valid(forward, count: Int64(span.count)) {
            let names = try fm.contentsOfDirectory(atPath: root.path)
            let candidates = names.compactMap { item -> Range<Int64>? in
                let parts = item.split(separator: "-")
                guard parts.count == 2, let a = Int64(parts[0]), let b = Int64(parts[1]),
                      a >= 0, b <= key.total, a <= key.samples.lowerBound, b >= key.samples.upperBound else { return nil }
                return a..<b
            }
            if let cached = candidates.sorted(by: { $0.count < $1.count }).first(where: { valid(folder($0), count: Int64($0.count)) }) {
                span = cached
                forward = folder(span)
            }
        }
        let destination = key.reversed ? folder(span, reverse: true) : forward
        let origin = Double(key.reversed ? key.total - span.upperBound : span.lowerBound) / AudioEnhancer.rate
        let result = Result(files: files(in: destination), origin: origin)
        let expected = Int64(span.count)
        if valid(destination, count: expected) { return result }
        let scratch = root.appendingPathComponent(UUID().uuidString, isDirectory: true)
        try fm.createDirectory(at: scratch, withIntermediateDirectories: false)
        defer { try? fm.removeItem(at: scratch) }

        func publish(_ temp: URL, to final: URL, count: Int64) throws {
            try Task.checkCancellation()
            guard valid(temp, count: count) else { throw Failure(message: "Incomplete separated audio. Check free disk space.") }
            if fm.fileExists(atPath: final.path) { try fm.removeItem(at: final) }
            try fm.moveItem(at: temp, to: final)
        }
        if !valid(forward, count: expected) {
            guard expected <= (Int64(UInt32.max) - 128) / 8 else {
                throw Failure(message: "The audio exceeds the WAV size limit. Split it into shorter clips.")
            }
            guard let worker = Bundle.main.url(forAuxiliaryExecutable: "gc-separate"),
                  let model = Bundle.main.url(forResource: "BandIt-v2-mac", withExtension: "onnx")
                    ?? Bundle.main.url(forResource: "BandIt-v2", withExtension: "onnx") else {
                throw Failure(message: "The offline audio model or worker is missing. Reinstall GhostCut.")
            }
            let input = scratch.appendingPathComponent("input.wav")
            try AudioEnhancer.decode(asset: asset, track: track, to: input, samples: span)
            guard try AVAudioFile(forReading: input).length == expected else { throw Failure(message: "Incomplete source audio.") }
            progress(0.05)
            let temp = scratch.appendingPathComponent("forward")
            try fm.createDirectory(at: temp, withIntermediateDirectories: false)
            let outputs = files(in: temp)
            let process = Process(), pipe = Pipe()
            process.executableURL = worker
            process.arguments = [model.path, input.path, outputs[.voice]!.path, outputs[.background]!.path]
            process.standardOutput = pipe
            process.qualityOfService = .utility
            try Task.checkCancellation()
            try process.run()
            // The worker may spend several seconds on the first block without
            // writing to stdout. Stop it even if the reader is still waiting.
            await withTaskCancellationHandler {
                var line = ""
                while !Task.isCancelled {
                    let data = pipe.fileHandleForReading.availableData
                    if data.isEmpty { break }
                    for byte in data {
                        if byte == 10 {
                            if let p = Double(line) { progress(0.05 + 0.93 * p) }
                            line = ""
                        } else { line.append(Character(UnicodeScalar(byte))) }
                    }
                }
                process.waitUntilExit()
            } onCancel: {
                if process.isRunning { process.terminate() }
            }
            try Task.checkCancellation()
            guard process.terminationStatus == 0 else { throw Failure(message: "Audio separation failed. Check disk space and retry.") }
            try publish(temp, to: forward, count: expected)
        }
        if key.reversed {
            let temp = scratch.appendingPathComponent("reverse")
            try fm.createDirectory(at: temp, withIntermediateDirectories: false)
            let outputs = files(in: temp)
            for (mode, source) in files(in: forward) { try reverse(source, to: outputs[mode]!) }
            try publish(temp, to: destination, count: expected)
        }
        return result
    }
}
