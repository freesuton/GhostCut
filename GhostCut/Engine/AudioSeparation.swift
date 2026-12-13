import AVFoundation
import Combine

/// One source analysis serves every edit of that file, including the opposite output.
/// Reverse playback needs separate files but reuses the forward analysis.
struct SeparationKey: Hashable {
    let asset: UUID
    let reversed: Bool

    init?(_ clip: Clip) {
        guard clip.kind == .audio, let id = clip.assetID, clip.voiceIsolation?.on == true,
              clip.voiceIsolation?.mode != nil else { return nil }
        asset = id
        reversed = clip.playsBackwards
    }
}

@MainActor
final class AudioSeparationStore: ObservableObject {
    struct Sound {
        let file: AVURLAsset
        let track: AVAssetTrack
        let range: CMTimeRange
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

    func sound(_ c: Clip) -> Sound? {
        guard let key = SeparationKey(c), let mode = c.voiceIsolation?.mode else { return nil }
        return ready[key]?[mode]
    }

    func status(_ c: Clip) -> String {
        guard let key = SeparationKey(c) else { return "original" }
        if ready[key] != nil { return "ready" }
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

    private func cancel(_ key: SeparationKey) {
        jobs.removeValue(forKey: key)?.task.cancel()
        progress[key] = nil
    }

    func update(_ audio: [Clip], media: MediaStore) {
        let keys = Set(audio.compactMap(SeparationKey.init))
        for key in Array(jobs.keys) where !keys.contains(key) && exporting[key] == nil { cancel(key) }
        for key in keys { start(key, media: media) }
    }

    func retry(_ keys: Set<SeparationKey>, media: MediaStore) {
        for key in keys where failures[key] != nil {
            failures[key] = nil
            start(key, media: media)
        }
    }

    func prepareForExport(_ project: Project, media: MediaStore) async throws {
        let keys = Set(project.clips.compactMap(SeparationKey.init))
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
            guard ready[key] != nil else {
                throw AudioEnhancer.Failure(message: failures[key] ?? "Separated audio unavailable. Retry or restore Original.")
            }
        }
    }

    private func start(_ key: SeparationKey, media: MediaStore) {
        guard ready[key] == nil, jobs[key] == nil, failures[key] == nil,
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
                let files = try await SeparationWorker.shared.render(rt.asset, track: track, reversed: key.reversed) { [weak self] value in
                    Task { @MainActor in
                        guard let self, self.jobs[key]?.token == token else { return }
                        self.progress[key] = value
                    }
                }
                var pair: [VoiceIsolation.Mode: Sound] = [:]
                for (mode, url) in files {
                    let file = AVURLAsset(url: url, options: [AVURLAssetPreferPreciseDurationAndTimingKey: true])
                    guard let sound = try await file.loadTracks(withMediaType: .audio).first else {
                        throw AudioEnhancer.Failure(message: "Couldn't read separated sound.")
                    }
                    pair[mode] = Sound(file: file, track: sound, range: try await sound.load(.timeRange))
                }
                guard self.jobs[key]?.token == token, media?.runtimes[key.asset] === rt else { return }
                self.ready[key] = pair
                media?.onEnhanceReady?()
            } catch {
                if !Task.isCancelled { self.failures[key] = error.localizedDescription }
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

    func render(_ asset: AVURLAsset, track: AVAssetTrack, reversed: Bool,
                progress: @escaping @Sendable (Double) -> Void) async throws -> Files {
        try Task.checkCancellation()
        let fm = FileManager.default
        let root = AudioEnhancer.folder.appendingPathComponent("BandIt-v2-fp32-r1", isDirectory: true)
        try fm.createDirectory(at: root, withIntermediateDirectories: true)
        let name = ReverseAudio.cacheName(for: asset.url) + "-\(track.trackID)"
        let forward = root.appendingPathComponent(name, isDirectory: true)
        let destination = reversed ? root.appendingPathComponent(name + "-reverse", isDirectory: true) : forward
        if valid(destination) { return files(in: destination) }
        let scratch = root.appendingPathComponent(UUID().uuidString, isDirectory: true)
        try fm.createDirectory(at: scratch, withIntermediateDirectories: false)
        defer { try? fm.removeItem(at: scratch) }

        func publish(_ temp: URL, to final: URL, count: Int64) throws {
            try Task.checkCancellation()
            guard valid(temp, count: count) else { throw Failure(message: "Incomplete separated audio. Check free disk space.") }
            if fm.fileExists(atPath: final.path) { try fm.removeItem(at: final) }
            try fm.moveItem(at: temp, to: final)
        }
        if !valid(forward) {
            guard let worker = Bundle.main.url(forAuxiliaryExecutable: "gc-separate"),
                  let model = Bundle.main.url(forResource: "BandIt-v2", withExtension: "onnx") else {
                throw Failure(message: "The offline audio model or worker is missing. Reinstall GhostCut.")
            }
            let input = scratch.appendingPathComponent("input.wav")
            try AudioEnhancer.decode(asset: asset, track: track, to: input)
            let count = try AVAudioFile(forReading: input).length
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
            try publish(temp, to: forward, count: count)
        }
        if reversed {
            let temp = scratch.appendingPathComponent("reverse")
            try fm.createDirectory(at: temp, withIntermediateDirectories: false)
            let outputs = files(in: temp)
            for (mode, source) in files(in: forward) { try reverse(source, to: outputs[mode]!) }
            try publish(temp, to: destination, count: try AVAudioFile(forReading: files(in: forward)[.voice]!).length)
        }
        return files(in: destination)
    }
}
