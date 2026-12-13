// swiftc GhostCut/Magic/MagicHandoff.swift scripts/test-magic-handoff.swift -o /tmp/test-handoff && /tmp/test-handoff
import Foundation

@main
struct HandoffTest {
    static func main() throws {
        let prompt = "调整 @selected，保留 A+B & C #1\n强度 50% 🌙? a=b"
        let context = "Playhead 3.5s"
        let request = MagicHandoff.request(prompt, server: "ghostcut-dev", project: "旅行", context: context)
        precondition(request.contains("ghostcut-dev") && request.contains("旅行") && request.contains(context))
        precondition(request.hasSuffix(prompt))
        let link = MagicHandoff.antigravityURL(request)!
        precondition(link.scheme == "antigravity" && link.host == "open")
        let items = URLComponents(url: link, resolvingAgainstBaseURL: false)?.queryItems
        precondition(items == [URLQueryItem(name: "prompt", value: request)])
        precondition(!link.absoluteString.contains("+"))
        let stable = MagicHandoff.request(prompt, server: "ghostcut", project: "A", context: nil)
        precondition(!stable.contains("-dev") && !stable.contains(context))
        print("PASS project selection, context, Unicode and URL encoding")
    }
}
