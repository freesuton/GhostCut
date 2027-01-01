import Foundation
import Combine

/// Live MCP work belongs to a single open document. No session state is saved in project files.
@MainActor
final class ProjectAgents: ObservableObject {
    struct Activity: Equatable {
        let agent: String
        let tool: String
        var state: String
        var progress: Double? = nil

        var label: String {
            let action = tool.replacingOccurrences(of: "_", with: " ").capitalized
            let percent = progress.map { " · \(Int(min(1, max(0, $0)) * 100))%" } ?? ""
            return [agent, action, state.capitalized].filter { !$0.isEmpty }.joined(separator: " · ") + percent
        }
    }

    struct Cursor {
        let agent: String
        let clip: UUID
    }

    @Published private(set) var stopped = false
    @Published private(set) var last: Activity?
    @Published private(set) var jobs = [UUID: Activity]()
    @Published private(set) var cursor: Cursor?
    private var cancellations = [UUID: () -> Void]()
    private var expiry: Task<Void, Never>?

    func point(at clip: UUID, agent: String) {
        expiry?.cancel()
        cursor = Cursor(agent: agent, clip: clip)
        expiry = Task { [weak self] in
            do { try await Task.sleep(for: .seconds(AgentPresence.linger)) } catch { return }
            self?.cursor = nil
        }
    }

    func finished(_ activity: Activity) {
        guard !stopped else { return }
        last = activity
    }

    func stop() {
        stopped = true
        cursor = nil
        last = nil
        for cancel in cancellations.values { cancel() }
        cancellations.removeAll()
        jobs.removeAll()
    }

    func resume() { stopped = false }

    // A request can return before its media job finishes. Poll only while that exact
    // job exists. Never cancel a later job started manually on the same clip.
    private func watch(agent: String, tool: String, cancel: @escaping () -> Void,
                       sample: @escaping () -> (String, Double?)) {
        let id = UUID()
        cancellations[id] = cancel
        Task { [weak self] in
            while self?.cancellations[id] != nil {
                let (state, fraction) = sample()
                let value = Activity(agent: agent, tool: tool, state: state, progress: fraction)
                if state != "running" && state != "waiting" {
                    self?.jobs[id] = nil
                    self?.cancellations[id] = nil
                    self?.finished(value)
                    return
                }
                if self?.jobs[id] != value { self?.jobs[id] = value }
                try await Task.sleep(for: .milliseconds(200))
            }
        }
    }

    func trackExport(_ queue: ExportQueue, id: UUID, agent: String) {
        watch(agent: agent, tool: "export", cancel: { [weak queue] in queue?.cancel(id) }) { [weak queue] in
            guard let queue, let item = queue.items.first(where: { $0.id == id }) else { return ("cancelled", nil) }
            switch item.status {
            case .waiting: return ("waiting", nil)
            case .running: return ("running", queue.progress)
            case .done: return ("completed", nil)
            case .failed: return ("failed", nil)
            case .cancelled: return ("cancelled", nil)
            }
        }
    }

    func trackStabilization(_ job: StabilizationJob, agent: String) {
        let token = job.generation
        watch(agent: agent, tool: "stabilization", cancel: { [weak job] in
            if job?.generation == token, job?.active != nil { job?.cancel() }
        }) { [weak job] in
            guard let job, job.generation == token else { return ("cancelled", nil) }
            guard job.active != nil else { return (job.state, nil) }
            return ("running", (Double(job.processed) + job.fraction) / Double(max(1, job.total)))
        }
    }

    func trackSeparation(_ store: AudioSeparationStore, key: SeparationKey, token: UUID, agent: String) {
        watch(agent: agent, tool: "audio_separation", cancel: { [weak store] in
            store?.cancelAgentJob(key, token: token)
        }) { [weak store] in
            guard let store else { return ("cancelled", nil) }
            if store.jobToken(key) == token { return ("running", store.progress[key]) }
            switch store.status(key) {
            case "ready": return ("completed", nil)
            case "failed": return ("failed", nil)
            default: return ("cancelled", nil)
            }
        }
    }
}
