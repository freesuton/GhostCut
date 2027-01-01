import Foundation

extension SelfTest {
    /// Exercise the same stop control as the panel, without adding a privileged MCP test tool.
    static func workspaceCheck() async throws {
        let ws = Workspace.shared
        let router = MCPWorkspace.shared
        let front = ws.active
        let folder = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: folder) }
        var project = Project()
        project.width = 640
        project.height = 360
        let data = try JSONEncoder().encode(SavedDocument(project: project))
        let models = try ["A", "B"].map { name in
            let file = folder.appendingPathComponent(name + ".ghostcut")
            try data.write(to: file)
            return try ws.openInBackground(file.path)
        }
        let a = models[0], b = models[1]
        let client = MCPServer.Client(id: UUID().uuidString, name: "Codex", lastSeen: Date())
        func title(_ model: EditorModel) async throws {
            _ = try await router.call("add_title", ["project_id": model.mcpID, "text": model.title,
                                                      "start": 0, "duration": 30], client: client)
        }
        try await title(a)
        try await title(b)
        guard a.project.clips.count == 1, b.project.clips.count == 1,
              !MagicShow.animated || (a.agents.cursor?.clip == a.project.clips[0].id &&
                                      b.agents.cursor?.clip == b.project.clips[0].id)
        else { throw MCPToolError("Missing or incorrect project cursor") }
        let export = Task { @MainActor in
            try await router.call("export", ["project_id": a.mcpID, "wait": true], client: client)
        }
        for _ in 0..<100 where a.agents.jobs.isEmpty { try await Task.sleep(for: .milliseconds(10)) }
        guard a.exports.isBusy, router.summary(a)?.tool == "export", b.agents.jobs.isEmpty
        else { throw MCPToolError("Missing export activity") }
        router.toggleStop(a)
        guard case .failure = await export.result, a.agents.cursor == nil, !b.agents.stopped
        else { throw MCPToolError("Stop failed") }
        do {
            try await title(a)
            throw MCPToolError("Stopped project accepted an edit")
        } catch let error as MCPToolError where error.message.contains("edits stopped") {}
        _ = try await router.call("get_project", ["project_id": a.mcpID], client: client)
        _ = try await router.call("set_marker", ["project_id": b.mcpID, "time": 1], client: client)
        for _ in 0..<200 where a.exports.isBusy { try await Task.sleep(for: .milliseconds(10)) }
        guard !a.exports.isBusy, a.project.clips.count == 1, b.project.markers?.count == 1,
              ws.active === front, front.project.clips.isEmpty else { throw MCPToolError("Isolation failed") }
        router.toggleStop(a)
        _ = try await router.call("set_marker", ["project_id": a.mcpID, "time": 2], client: client)
        guard a.project.markers?.count == 1 else { throw MCPToolError("Resume failed") }
    }
}
