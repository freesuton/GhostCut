import Foundation

/// One stdio launcher per client. Dev and release can coexist in the same profile.
struct ExternalMCPSetup {
    let file: URL
    let server: String
    let launcher: URL
    let harness: Bool

    private var entry: [String: Any] { ["command": "/bin/sh", "args": [launcher.path]] }
    private var fm: FileManager { .default }

    var configured: Bool {
        guard let data = try? Data(contentsOf: file) else { return false }
        if harness {
            return String(decoding: data, as: UTF8.self).contains(harnessRow)
        }
        guard let json = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
              let servers = json["mcpServers"] as? [String: Any] else { return false }
        return owns(servers[server])
    }

    private func owns(_ value: Any?) -> Bool {
        guard let row = value as? [String: Any] else { return false }
        return row["command"] as? String == "/bin/sh" && row["args"] as? [String] == [launcher.path]
    }

    private var conflict: AgentConnect.ConnectError {
        .init(message: "Check \(file.lastPathComponent) for an existing \(server) entry or unsupported format. No changes made.")
    }

    func update(connect: Bool) throws {
        let exists = fm.fileExists(atPath: file.path)
        if !connect && !exists { return }
        if (try? fm.destinationOfSymbolicLink(atPath: file.path)) != nil { throw conflict }
        let original = exists ? try Data(contentsOf: file) : nil
        let result: Data
        if harness {
            guard let text = String(data: original ?? Data(), encoding: .utf8) else { throw conflict }
            result = Data(try patch(text, connect: connect).utf8)
        } else {
            guard var json = try JSONSerialization.jsonObject(with: original ?? Data("{}".utf8)) as? [String: Any],
                  var servers = (json["mcpServers"] ?? [:]) as? [String: Any] else { throw conflict }
            if let existing = servers[server], !owns(existing) { throw conflict }
            if connect == (servers[server] != nil) { return }
            servers[server] = connect ? entry : nil
            json["mcpServers"] = servers
            result = try JSONSerialization.data(withJSONObject: json, options: [.prettyPrinted, .sortedKeys, .withoutEscapingSlashes])
        }
        guard original != result else { return }
        try fm.createDirectory(at: file.deletingLastPathComponent(), withIntermediateDirectories: true)
        if let original {
            let backup = file.appendingPathExtension("before-\(server)")
            if !fm.fileExists(atPath: backup.path) { try fm.copyItem(at: file, to: backup) }
            guard try Data(contentsOf: file) == original else { throw conflict }
        } else if fm.fileExists(atPath: file.path) { throw conflict }
        try result.write(to: file, options: .atomic)
        if original == nil { try fm.setAttributes([.posixPermissions: 0o600], ofItemAtPath: file.path) }
    }

    // An independent server row avoids replacing the profile's inherited MCP server map.
    private var harnessRow: String {
        let path = launcher.path.replacingOccurrences(of: "'", with: "''")
        return """
        - insert:
            - id: mcp-server-\(server)
              name: '@deepseek-ai/dsh-mcp-manager/server'
              config:
                serverName: \(server)
                transport: stdio
                command: /bin/sh
                args:
                  - '\(path)'
        """
    }

    /// Only touch our complete block in the default block-list format. Never reserialize a
    /// Harness profile (it may carry custom YAML tags, comments and credential references).
    private func patch(_ text: String, connect: Bool) throws -> String {
        guard !launcher.path.contains(where: { $0.isNewline }) else { throw conflict }
        var lines = text.components(separatedBy: "\n")
        let row = harnessRow.components(separatedBy: "\n")
        if let start = lines.indices.first(where: { lines[$0...].starts(with: row) }) {
            let end = start + row.count
            let next = lines[end...].first { !$0.trimmingCharacters(in: .whitespaces).isEmpty }
            guard next == nil || next!.hasPrefix("- ") || next!.hasPrefix("#") else { throw conflict }
            if connect { return text }
            lines.removeSubrange(start..<end)
            if lines.allSatisfy({ $0.isEmpty || $0.hasPrefix("#") }) { lines.append("[]") }
            return lines.joined(separator: "\n")
        }
        let meaningful = lines.filter { !$0.trimmingCharacters(in: .whitespaces).isEmpty && !$0.hasPrefix("#") }
        guard connect, !text.contains("mcp-server-\(server)\n"),
              !text.contains("serverName: \(server)\n") else { throw conflict }
        if meaningful == ["[]"] { lines.removeAll { $0 == "[]" } }
        else if !meaningful.allSatisfy({ $0.hasPrefix("- ") || $0.hasPrefix(" ") }) ||
                (!meaningful.isEmpty && meaningful.first?.hasPrefix("- ") != true) { throw conflict }
        if lines.last == "" { lines.removeLast() }
        return (lines + [harnessRow, ""]).joined(separator: "\n")
    }
}
