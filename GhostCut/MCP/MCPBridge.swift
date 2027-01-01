import AppKit
import Foundation

/// `GhostCut --mcp`: for agents that start their tools as a program and talk over stdin and stdout
/// (Claude Desktop, Codex). Each line in is passed to the running app's MCP server and its reply is
/// written back. While GhostCut is closed, everything but using a tool is answered here, so an agent
/// starting up or idling (a new chat, the app opening, its checks now and then) doesn't open GhostCut;
/// the first tool it uses opens it. Nothing else is ever written to stdout.
enum MCPBridge {
    static func runIfRequested() {
        guard CommandLine.arguments.contains("--mcp") else { return }
        setvbuf(stdout, nil, _IOLBF, 0)
        let endpoint = URL(string: MCPServer.endpoint)!
        var session: String?
        var hello: Data?
        var bound = false
        var needsRebind = false
        // After a restart, reading one explicit project must not authorize an
        // unrelated target on the same stdio connection. Empty key = implicit target.
        var verified: Set<String>?
        var clientName: String?
        // Which app started this (from its launcher), so GhostCut can turn away a disconnected one.
        let args = CommandLine.arguments
        let from = args.firstIndex(of: "--from").flatMap { $0 + 1 < args.count ? args[$0 + 1] : nil }

        func post(_ line: Data) -> (Data?, Int) {
            var req = URLRequest(url: endpoint)
            req.httpMethod = "POST"
            req.httpBody = line
            req.timeoutInterval = 600
            req.setValue("application/json", forHTTPHeaderField: "Content-Type")
            req.setValue("application/json, text/event-stream", forHTTPHeaderField: "Accept")
            if let session { req.setValue(session, forHTTPHeaderField: "Mcp-Session-Id") }
            if let from { req.setValue(from, forHTTPHeaderField: "X-GhostCut-From") }
            if let clientName { req.setValue(clientName, forHTTPHeaderField: "X-GhostCut-Client-Name") }
            let done = DispatchSemaphore(value: 0)
            var body: Data?, status = 0
            URLSession.shared.dataTask(with: req) { data, response, error in
                if let http = response as? HTTPURLResponse {
                    status = http.statusCode
                    if status == 200, let s = http.value(forHTTPHeaderField: "Mcp-Session-Id") { session = s }
                } else if (error as? URLError)?.code != .cannotConnectToHost {
                    // A dropped response may have followed a committed edit. Never replay it.
                    status = -1
                }
                body = data
                done.signal()
            }.resume()
            done.wait()
            return (body, status)
        }

        func releaseSession() {
            guard let previous = session else { return }
            session = nil
            var req = URLRequest(url: endpoint)
            req.httpMethod = "DELETE"
            req.timeoutInterval = 2
            req.setValue(previous, forHTTPHeaderField: "Mcp-Session-Id")
            let done = DispatchSemaphore(value: 0)
            URLSession.shared.dataTask(with: req) { _, _, _ in done.signal() }.resume()
            _ = done.wait(timeout: .now() + 2)
        }

        func launchApp() {
            // The .app this program lives in; opened without taking focus.
            let bundle = Bundle.main.bundleURL
            let config = NSWorkspace.OpenConfiguration()
            config.activates = false
            let opened = DispatchSemaphore(value: 0)
            NSWorkspace.shared.openApplication(at: bundle, configuration: config) { _, _ in opened.signal() }
            _ = opened.wait(timeout: .now() + 10)
        }

        while let line = readLine(strippingNewline: true) {
            guard !line.trimmingCharacters(in: .whitespaces).isEmpty else { continue }
            let data = Data(line.utf8)
            let json = try? JSONSerialization.jsonObject(with: data) as? [String: Any]
            let id = json?["id"]
            let method = json?["method"] as? String ?? ""
            let params = json?["params"] as? [String: Any]
            let tool = method == "tools/call" ? params?["name"] as? String : nil
            let arguments = params?["arguments"] as? [String: Any]
            let explicit = arguments?["project_id"] as? String
            let opens = MCPHandler.opensGhostCut(method)
            if method == "initialize" {
                releaseSession()
                hello = data
                bound = false
                needsRebind = false
                verified = nil
                let info = params?["clientInfo"] as? [String: Any]
                clientName = (info?["name"] as? String).flatMap {
                    String($0.prefix(100)).addingPercentEncoding(withAllowedCharacters: .alphanumerics)
                }
            }
            func errorReply(_ message: String) -> Data? {
                let err: [String: Any] = ["jsonrpc": "2.0", "id": id ?? NSNull(),
                                          "error": ["code": -32000, "message": message]]
                return try? JSONSerialization.data(withJSONObject: err)
            }
            func failure(_ message: String) -> Data? {
                let result: [String: Any] = ["isError": true, "content": [["type": "text", "text": message]]]
                return try? JSONSerialization.data(withJSONObject: ["jsonrpc": "2.0", "id": id ?? NSNull(), "result": result])
            }
            var reply: Data?
            var retried = false
            var launched = false
            for _ in 0..<80 {
                // A long-lived stdio bridge can outlive the app. Keep the original hello
                // even when the first handshake succeeded. Its reply belongs to the bridge.
                let handshake = method != "initialize" && session == nil ? hello : nil
                if handshake == nil, let tool {
                    let management = ["list_projects", "open_project", "bind_project", "unbind_project"].contains(tool)
                    if needsRebind && explicit == nil && !management {
                        reply = failure("GhostCut reconnected. The previous project binding was lost. Use list_projects and bind_project, or supply project_id. No edit was made.")
                        break
                    }
                    if let verified, !verified.contains(explicit ?? ""), !management,
                       !["get_project", "get_project_status"].contains(tool) {
                        reply = failure("GhostCut reconnected. Call get_project to verify the target before continuing. No edit was made.")
                        break
                    }
                }

                let (body, status) = post(handshake ?? data)
                if status == 0 {
                    if !opens, let json {
                        // Client discovery must still work while the desktop app is closed.
                        if !method.isEmpty, id != nil {
                            let answer = MainActor.assumeIsolated { MCPHandler.handshake(json) }
                                ?? ["jsonrpc": "2.0", "id": id ?? NSNull(), "error": ["code": -32601, "message": "Method not found: \(method)"]]
                            reply = try? JSONSerialization.data(withJSONObject: answer)
                        }
                        break
                    }
                    if !launched { launched = true; launchApp() }
                    Thread.sleep(forTimeInterval: 0.25)
                    continue
                }
                if handshake != nil {
                    guard status == 200, session != nil else {
                        let response = body.flatMap { try? JSONSerialization.jsonObject(with: $0) as? [String: Any] }
                        let error = response?["error"] as? [String: Any]
                        reply = errorReply(error?["message"] as? String ?? "GhostCut could not reconnect. Check Settings > Magic.")
                        break
                    }
                    continue
                }
                if status == 404, session != nil, hello != nil, !retried,
                   let body, let response = try? JSONSerialization.jsonObject(with: body) as? [String: Any],
                   let error = response["error"] as? [String: Any], error["code"] as? Int == -32002 {
                    // Only this specific error is guaranteed to precede tool dispatch.
                    session = nil
                    retried = true
                    needsRebind = needsRebind || bound
                    verified = []
                    bound = false
                    continue
                }
                if status == 202 { break }
                if status == -1 {
                    reply = errorReply("GhostCut lost the connection. The request may have completed. Check the project before retrying.")
                    break
                }
                reply = body
                if status == 200, let tool, let body,
                   ["open_project", "bind_project", "unbind_project"].contains(tool) || (tool == "get_project" && verified != nil),
                   let response = try? JSONSerialization.jsonObject(with: body) as? [String: Any],
                   let result = response["result"] as? [String: Any], result["isError"] as? Bool == false {
                    if tool == "get_project" {
                        verified?.insert(explicit ?? "")
                        // A client can start with get_project() and then use the ID it returned.
                        if explicit == nil, let content = result["content"] as? [[String: Any]],
                           let text = content.first?["text"] as? String,
                           let project = try? JSONSerialization.jsonObject(with: Data(text.utf8)) as? [String: Any],
                           let projectID = project["project_id"] as? String {
                            verified?.insert(projectID)
                        }
                    } else if tool == "unbind_project" {
                        verified?.remove("")
                        bound = false
                        needsRebind = false
                    } else if tool == "bind_project" || arguments?["bind"] as? Bool != false {
                        verified?.remove("")
                        bound = true
                        needsRebind = false
                    }
                }
                break
            }
            if reply == nil, id != nil {
                reply = errorReply("GhostCut isn't answering. Open GhostCut and check Settings > Magic.")
            }
            if let reply, id != nil, var out = String(data: reply, encoding: .utf8) {
                out = out.replacingOccurrences(of: "\n", with: " ")
                FileHandle.standardOutput.write(Data((out + "\n").utf8))
            }
        }
        releaseSession()
        exit(0)
    }
}
