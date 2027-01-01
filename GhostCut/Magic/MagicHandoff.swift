import Foundation

/// External clients edit via their registered MCP server. Avoid the draft-only instructions
/// and private draft URL used by GhostCut’s background runners.
enum MagicHandoff {
    static func request(_ text: String, server: String, project: String, projectID: String, context: String?) -> String {
        let check = "Use only the \(server) MCP tools. First call get_project with project_id “\(projectID)” and verify the project is “\(project)”. Pass this project_id on every project tool call. If the ID is unavailable or the name differs, stop and ask me."
        return [check, context, text].compactMap { $0 }.joined(separator: "\n\n")
    }

    static func antigravityURL(_ message: String) -> URL? {
        // Encode '+' too, as some URL handlers decode it as a space.
        guard let encoded = message.addingPercentEncoding(withAllowedCharacters: .alphanumerics) else { return nil }
        return URL(string: "antigravity://open?prompt=" + encoded)
    }
}
