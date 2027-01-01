import Foundation
import Combine

/// One serial worker per document. A batch commits as one undo step.
@MainActor
final class StabilizationJob: ObservableObject {
    @Published private(set) var active: UUID?
    @Published private(set) var fraction = 0.0
    @Published private(set) var total = 0
    @Published private(set) var processed = 0
    @Published private(set) var applied = 0
    @Published private(set) var cacheHits = 0
    @Published private(set) var failures = [UUID:String]()
    @Published private(set) var state = "idle"
    let smart = SmartStabilizer()
    private var smartSink: AnyCancellable?
    private var task: Task<Void, Never>?
    private(set) var generation = UUID()
    private var pendingTrims = [Clip]()

    init() {
        smartSink = smart.objectWillChange.sink { [weak self] _ in
            self?.objectWillChange.send()
        }
    }

    deinit { task?.cancel() }

    func cancel() {
        generation = UUID()
        pendingTrims.removeAll()
        task?.cancel()
        task = nil
        if active != nil { state = "cancelled" }
        active = nil
        if smart.running { smart.cancel() }
    }

    func reset() {
        cancel()
        smart.clear()
        failures = [:]
        state = "idle"
        total = 0; processed = 0; applied = 0; fraction = 0; cacheHits = 0
    }

    func enqueue(_ clips: [Clip], in model: EditorModel) {
        if active != nil {
            let ids = Set(clips.map(\.id))
            pendingTrims.removeAll { ids.contains($0.id) }
            pendingTrims += clips
        } else {
            batch(clips, in: model, force: true)
        }
    }

    func adjust(_ clip: Clip, options: StabilizationSettings, in model: EditorModel) {
        guard let motion = clip.stabilization?.motion else { return }
        if options.mode == .perspective && motion.steps.first?.homography == nil { return }
        // Cancel any in-flight adjustment on the same clip so rapid slider changes never drop.
        if active == clip.id { cancel() }
        batch([clip], in: model, options: [clip.id: options])
    }

    func start(_ clip: Clip, in model: EditorModel, options: StabilizationSettings? = nil) {
        batch([clip], in: model, options: options.map { [clip.id:$0] } ?? [:], force: clip.stabilization != nil)
    }

    private struct Work: Sendable {
        let url: URL
        let id: UUID
        let span: Range<Double>
        let settings: StabilizationSettings
        let previous: TranslationStabilization?
        let force: Bool

        nonisolated func compute(progress: @Sendable (Double) -> Void) async throws -> (TranslationStabilization,Bool) {
            try Task.checkCancellation()
            let start = span.lowerBound, end = span.upperBound
            if !force, let old = previous, let motion = old.motion,
               old.sourceStamp == nil || old.sourceStamp == StabilizationCache.key(url:url, start:old.start, end:old.end),
               settings.mode != .perspective || motion.steps.first?.homography != nil {
                var path = try motion.solve(settings, asset: id, start: old.start, end: old.end)
                path.sourceStamp = old.sourceStamp
                return (path,true)
            }
            let key = StabilizationCache.key(url: url, start: start, end: end)
            if !force, let key, let motion = StabilizationCache.read(key) {
                var path = try motion.solve(settings, asset: id, start: start, end: end)
                path.sourceStamp = key
                return (path,true)
            }
            var path = try await TranslationStabilizer.analyze(url: url, assetID: id, start: start,
                                                               end: end, settings: settings, progress: progress)
            try Task.checkCancellation()
            if let key, let motion = path.motion {
                guard key == StabilizationCache.key(url: url, start: start, end: end) else {
                    throw TranslationStabilizer.Failure.decode
                }
                path.sourceStamp = key
                StabilizationCache.store(motion, key: key)
            }
            return (path,false)
        }
    }

    func batch(_ clips: [Clip], in model: EditorModel, options: [UUID:StabilizationSettings] = [:],
               force: Bool = false, preserveBypass: Bool = false) {
        guard active == nil, let first = clips.first else { return }
        let token = UUID()
        generation = token
        state = "running"; total = clips.count; processed = 0; fraction = 0
        failures = [:]; applied = 0; cacheHits = 0
        active = first.id
        task = Task { [weak self, weak model] in
            guard let self, let model else { return }
            var ready: [UUID:(Clip,TranslationStabilization,MediaRuntime)] = [:]
            for clip in clips {
                guard self.generation == token else { return }
                self.active = clip.id
                self.fraction = 0
                defer { if self.generation == token { self.processed += 1 } }
                guard let id = clip.assetID, let runtime = model.media.runtimes[id], runtime.videoTrack != nil,
                      let length = model.project.asset(id)?.duration, let span = clip.stabilizationRange(length: length),
                      !model.project.isLocked(clip.trackID), model.project.clip(clip.id) == clip else {
                    self.failures[clip.id] = "Clip changed, locked or offline."
                    continue
                }
                let old = clip.stabilization
                let work = Work(url:runtime.asset.url, id:id, span:span,
                                settings:options[clip.id] ?? old?.settings ?? .init(),
                                previous:old?.covers(clip, length:length) == true ? old : nil, force:force)
                do {
                    var (path, hit) = try await work.compute { [weak self] value in
                        Task { @MainActor in
                            if self?.generation == token && self?.active == clip.id { self?.fraction = value }
                        }
                    }
                    guard self.generation == token else { return }
                    if hit { self.cacheHits += 1 }
                    if preserveBypass { path.enabled = old?.enabled ?? true }
                    path.revision = UUID()
                    ready[clip.id] = (clip,path,runtime)
                } catch {
                    guard self.generation == token else { return }
                    self.failures[clip.id] = error.localizedDescription
                }
            }
            guard self.generation == token else { return }
            if !ready.isEmpty {
                model.mutate { p in
                    for (id, (original,path,runtime)) in ready {
                        guard let i = p.index(of:id), p.clips[i] == original,
                              !p.isLocked(original.trackID), model.media.runtimes[path.asset] === runtime else {
                            self.failures[id] = "Clip changed. Analyze again."
                            continue
                        }
                        p.clips[i].stabilization = path
                        self.applied += 1
                    }
                }
            }
            self.task = nil
            self.fraction = 1
            self.active = nil
            self.state = self.failures.isEmpty ? "completed" : (self.applied > 0 ? "partial" : "failed")
            let next = self.pendingTrims
            self.pendingTrims = []
            if !next.isEmpty { self.enqueue(next, in:model) }
        }
    }
}
