// swiftc GhostCut/MCP/{AgentConnect,ExternalMCPSetup}.swift scripts/test-agent-connect.swift -o /tmp/test-agent-connect && /tmp/test-agent-connect
import Foundation

// Build the connection layer in isolation, without launching the editor or a real client.
enum MCPServer { static let endpoint = "http://127.0.0.1:47921/mcp" }
enum MCPTools { static let definitions = [[String: Any]]() }

@main
struct AgentConnectTest {
    @MainActor static func main() throws {
        let fm = FileManager.default
        let home = fm.temporaryDirectory.appendingPathComponent("GhostCut test's " + UUID().uuidString)
        defer { try? fm.removeItem(at: home) }
        if AgentConnect.isDev && fm.isExecutableFile(atPath: "/Applications/GhostCut Dev.app/Contents/MacOS/GhostCut") {
            precondition(AgentConnect.launcherScript().contains("app='/Applications/GhostCut Dev.app/Contents/MacOS/GhostCut'"))
        }
        let connect = AgentConnect()
        connect.home = home
        let otherName = AgentConnect.isDev ? "ghostcut" : "ghostcut-dev"
        let originalConfig = "[mcp_servers.\(otherName)]\ncommand = \"keep\"\n[mcp_servers.\(otherName).env]\nMODE = \"keep\"\n"
        try fm.createDirectory(at: connect.codexHome, withIntermediateDirectories: true)
        let config = connect.codexHome.appendingPathComponent("config.toml")
        try originalConfig.write(to: config, atomically: true, encoding: .utf8)
        precondition(!connect.codexConnected)
        try connect.connectCodex()
        let installed = try String(contentsOf: config, encoding: .utf8)
        precondition(connect.codexConnected && installed.contains(originalConfig))
        let expected = AgentConnect.isDev ? "GhostCut Dev/Agents/" : "GhostCut/Agents/"
        precondition(installed.contains(expected))
        try connect.disconnectCodex()
        let restoredConfig = try String(contentsOf: config, encoding: .utf8)
        precondition(!connect.codexConnected && restoredConfig == originalConfig)
        print("PASS Codex", AgentConnect.serverName)
        let json = #"{"other":123,"mcpServers":{"keep":{"command":"keep"}}}"#
        let yaml = "# preserved\n- id: other\n  disabled: true\n"
        for app in [AgentApp.gemini, .antigravity, .deepseek] {
            let setup = connect.externalSetup(app)
            let file = setup.file
            try setup.update(connect: true)
            precondition(setup.configured)
            try setup.update(connect: false)
            precondition(!setup.configured)
            let original = setup.harness ? yaml : json
            try original.write(to: file, atomically: true, encoding: .utf8)
            try setup.update(connect: true)
            let first = try Data(contentsOf: file)
            try setup.update(connect: true)
            let second = try Data(contentsOf: file)
            precondition(first == second && setup.configured)
            let other = ExternalMCPSetup(file: file, server: otherName, launcher: home.appendingPathComponent("dev"), harness: setup.harness)
            try other.update(connect: true)
            precondition(setup.configured && other.configured)
            try setup.update(connect: false)
            precondition(!setup.configured && other.configured)
            try other.update(connect: false)
            let after = try String(contentsOf: file, encoding: .utf8)
            if setup.harness {
                precondition(after == original)
            } else {
                let restored = try JSONSerialization.jsonObject(with: Data(after.utf8)) as! NSDictionary
                let expected = try JSONSerialization.jsonObject(with: Data(original.utf8)) as! NSDictionary
                precondition(restored == expected)
            }
            let conflicts = setup.harness ? ["not a list", "- id: mcp-server-\(AgentConnect.serverName)\n  disabled: true"] :
                ["not json", #"{"mcpServers":{"\#(AgentConnect.serverName)":{"command":"custom"}}}"#, #"{"mcpServers":[]}"#]
            for conflict in conflicts {
                try conflict.write(to: file, atomically: true, encoding: .utf8)
                do { try setup.update(connect: true); fatalError("Overwrote user settings") } catch {}
                let untouched = try String(contentsOf: file, encoding: .utf8)
                precondition(untouched == conflict)
            }
            print("PASS", app.title)
        }
    }
}
