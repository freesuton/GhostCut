import Foundation
import Combine

/// Live MCP sessions address documents, never tab indices. Magic drafts bypass this router.
@MainActor
final class MCPWorkspace: ObservableObject {
    static let shared = MCPWorkspace()
    private let workspace = Workspace.shared
    private struct Binding {
        let project: String
        let name: String
        var touched: Date
    }
    private struct Call {
        let project: String
        let session: String
        let agent: String
        let tool: String
        let holdsBinding: Bool
        let writing: Bool
        let direct: Bool
    }
    private var bindings: [String: Binding] = [:] {
        didSet { objectWillChange.send() }
    }
    @Published private var calls: [UUID: Call] = [:]
    private var writers: [UUID: Task<[[String: Any]], Error>] = [:]

    func inProgress(_ model: EditorModel) -> [ProjectAgents.Activity] {
        let jobs = model.agents.jobs.values.sorted { $0.tool < $1.tool }
        let tools = calls.values.filter { call in
            call.project == model.mcpID && !jobs.contains { $0.agent == call.agent && $0.tool == call.tool }
        }.sorted { $0.writing && !$1.writing }
        return jobs + tools.map { .init(agent: $0.agent, tool: $0.tool, state: "running") }
    }

    func summary(_ model: EditorModel) -> ProjectAgents.Activity? {
        let name = owner(of: model.mcpID).flatMap { bindings[$0]?.name }
        if model.agents.stopped {
            return .init(agent: name ?? "", tool: "", state: "stopped")
        }
        if let busy = inProgress(model).first { return busy }
        if let last = model.agents.last, name == nil || last.agent == name { return last }
        return name.map { .init(agent: $0, tool: "", state: "bound") }
    }

    func stopping(_ model: EditorModel) -> Bool {
        model.agents.stopped && calls.values.contains { $0.project == model.mcpID && $0.writing }
    }

    func toggleStop(_ model: EditorModel) {
        guard workspace.tabs.contains(where: { $0 === model }), !stopping(model) else { return }
        if model.agents.stopped { model.agents.resume(); return }
        model.agents.stop()
        for (id, call) in calls where call.project == model.mcpID && call.writing {
            writers[id]?.cancel()
            if call.tool == "auto_edit" && !model.isBackground && !call.direct {
                MagicShow.stopAll()
            }
            MagicShow.stopPerformer(in: model)
        }
    }

    func disconnect(_ session: String) { bindings[session] = nil }
    func reset() { bindings.removeAll() }

    // A crashed HTTP client cannot hold a write reservation forever. Keep its stale
    // target until it explicitly rebinds, so a later edit never falls through to the UI.
    private func owns(_ session: String, _ binding: Binding) -> Bool {
        Date().timeIntervalSince(binding.touched) < 900 ||
            calls.values.contains { $0.holdsBinding && $0.session == session && $0.project == binding.project }
    }

    private func owner(of id: String) -> String? {
        bindings.first { $0.value.project == id && owns($0.key, $0.value) }?.key
    }

    func reserved(_ model: EditorModel) -> Bool {
        owner(of: model.mcpID) != nil || calls.values.contains { $0.project == model.mcpID }
    }

    func confirmClose(_ model: EditorModel) -> Bool {
        let active = calls.values.contains { $0.project == model.mcpID }
        let session = owner(of: model.mcpID)
        let processing = model.exports.isBusy || model.stabilizationJob.active != nil || !model.media.separation.progress.isEmpty
        guard active || session != nil || processing else { return true }
        let alert = GhostCutAlert()
        if active {
            alert.messageText = "An agent is working on “\(model.title)”"
            alert.informativeText = "Wait for the current tool call to finish before closing this project."
            alert.addButton(withTitle: "OK")
            alert.runModal()
            return false
        }
        alert.messageText = "Close “\(model.title)”?"
        alert.informativeText = processing
            ? "Background processing may be interrupted. Any agents bound to this project will lose access."
            : "This will disconnect \(session.flatMap { bindings[$0]?.name } ?? "the agent") from this project."
        alert.addButton(withTitle: "Cancel")
        alert.addButton(withTitle: "Close Project")
        return alert.runModal() == .alertSecondButtonReturn
    }

    private func status(_ model: EditorModel, _ session: String) -> [String: Any] {
        let id = model.mcpID
        let owner = owner(of: id)
        var out: [String: Any] = [
            "project_id": id, "title": model.title, "active": model === workspace.active,
            "dirty": model.showsUnsaved, "bound": owner == session, "loading": model.loadingProject,
            "agents": calls.values.filter { $0.project == id }.map { ["agent": $0.agent, "tool": $0.tool] },
            "exporting": model.exports.isBusy, "stabilization": model.stabilizationJob.state,
            "separating": model.media.separation.progress.count
        ]
        out["agent_writes_stopped"] = model.agents.stopped
        if let activity = summary(model) {
            out["agent_state"] = activity.state
            out["agent_name"] = activity.agent
            out["agent_tool"] = activity.tool
            out["agent_progress"] = activity.progress
        }
        out["path"] = model.openPath
        out["bound_agent"] = owner.flatMap { bindings[$0]?.name }
        if model.exports.current != nil { out["export_progress"] = model.exports.progress }
        if model.stabilizationJob.active != nil { out["stabilization_progress"] = model.stabilizationJob.fraction }
        return out
    }

    private func find(_ id: String) throws -> EditorModel {
        guard let model = workspace.tabs.first(where: { $0.mcpID == id }) else {
            throw MCPToolError("Project is closed or unknown. Call list_projects and bind_project again.")
        }
        return model
    }

    private func checkWriter(_ id: String, _ session: String) throws {
        guard try !find(id).agents.stopped else {
            throw MCPToolError("Agent edits stopped for this project. Resume in GhostCut’s Agents panel.")
        }
        if let other = owner(of: id), other != session {
            throw MCPToolError("Another agent is bound to this project. Request a different project or wait for unbind_project.")
        }
        if calls.values.contains(where: { $0.project == id && $0.writing }) {
            throw MCPToolError("This project already has a write in progress. Wait and refresh get_project.")
        }
    }

    func call(_ name: String, _ input: [String: Any], client: MCPServer.Client) async throws -> [[String: Any]] {
        func json(_ value: [String: Any]) throws -> [[String: Any]] {
            let data = try JSONSerialization.data(withJSONObject: value, options: [.sortedKeys])
            return [["type": "text", "text": String(decoding: data, as: UTF8.self)]]
        }
        let session = client.id
        var args = input
        let requested = args.removeValue(forKey: "project_id")
        let explicit = requested as? String
        if requested != nil && explicit == nil { throw MCPToolError("Invalid project_id.") }

        switch name {
        case "list_projects":
            return try json(["projects": workspace.tabs.map { status($0, session) }])
        case "unbind_project":
            if let explicit, bindings[session]?.project != explicit { throw MCPToolError("That project is not bound to this session.") }
            disconnect(session)
            return try json(["bound": false])
        case "open_project", "bind_project":
            let bind = name == "bind_project" || (args["bind"] as? Bool ?? client.persistent)
            guard !bind || client.persistent else { throw MCPToolError("Initialize an MCP session before binding, or pass project_id on each call.") }
            let model: EditorModel
            if name == "open_project" {
                guard explicit == nil, let path = args["path"] as? String else { throw MCPToolError("Supply an absolute project path.") }
                model = try workspace.openInBackground(path)
            } else {
                guard let explicit else { throw MCPToolError("Supply project_id from list_projects.") }
                model = try find(explicit)
            }
            try model.restoreForAgent()
            if bind {
                try checkWriter(model.mcpID, session)
                bindings[session] = Binding(project: model.mcpID, name: client.name, touched: Date())
            }
            return try json(status(model, session))
        case "activate_project":
            guard let explicit else { throw MCPToolError("Supply project_id from list_projects.") }
            let model = try find(explicit)
            try model.restoreForAgent()
            workspace.select(model)
            guard workspace.active === model else { throw MCPToolError("The editor is busy. Cannot switch tabs now.") }
            return try json(status(model, session))
        default: break
        }

        let binding = bindings[session]
        if let binding, explicit == nil, !owns(session, binding) {
            throw MCPToolError("Project binding expired. Use bind_project again.")
        }
        let target = explicit ?? binding?.project
        let model = try target.map(find) ?? workspace.active
        try model.restoreForAgent()
        let id = model.mcpID
        let holdsBinding = binding?.project == id && owner(of: id) == session
        if holdsBinding { bindings[session]?.touched = Date() }
        if name == "get_project_status" { return try json(status(model, session)) }

        let writing = !MCPTools.readOnlyNames.contains(name)
        if writing { try checkWriter(id, session) }
        let callID = UUID()
        let direct = target != nil || workspace.tabs.count > 1
        calls[callID] = Call(project: id, session: session, agent: client.name, tool: name,
                             holdsBinding: holdsBinding, writing: writing, direct: direct)
        defer {
            writers[callID] = nil
            calls[callID] = nil
            if holdsBinding, bindings[session]?.project == id { bindings[session]?.touched = Date() }
        }
        if model.loadingProject { await model.waitForProjectMedia() }
        guard try find(id) === model else { throw MCPToolError("The project changed while loading.") }
        if client.persistent && MCPServer.shared.clients[session] == nil {
            throw MCPToolError("The session ended while the project was loading.")
        }
        if writing { try ensureRunning(model) }
        if writing && !model.isBackground && (MagicShow.isRunning || MagicState.shared.busy || model.hasLiveEdit) {
            throw MCPToolError("The project is being edited. Refresh get_project and retry.")
        }
        var routed = client
        routed.directEdits = direct
        guard writing else { return try await MCPTools.call(name, args, model: model, client: routed) }
        let activity = model.agents
        let task = Task { @MainActor in
            try Task.checkCancellation()
            guard model.mcpID == id else { throw MCPToolError("The project changed.") }
            return try await MCPTools.call(name, args, model: model, client: routed)
        }
        writers[callID] = task
        do {
            let result = try await task.value
            try ensureRunning(model)
            activity.finished(.init(agent: client.name, tool: name, state: "completed"))
            return result
        } catch {
            try ensureRunning(model)
            activity.finished(.init(agent: client.name, tool: name, state: "failed"))
            throw error
        }
    }

    private func ensureRunning(_ model: EditorModel) throws {
        if model.agents.stopped { throw MCPToolError("Agent edits stopped for this project.") }
    }
}
