import AppKit
import Combine
import Foundation

/// AI Smart Stabilization with 3 unified Zoom tiers (108% / 116% / 128%):
/// The user first selects a target unified Zoom tier; the connected AI visually inspects frames
/// across the trimmed shot via `look_at_media` together with `CameraMotion.MotionProfile` telemetry,
/// chooses the optimal parameters (including segmented strength keyframes) within that Zoom ceiling,
/// and aligns all selected clips to the exact unified Zoom% in a single undo step.
@MainActor
final class SmartStabilizer: ObservableObject {
    enum ZoomTier: Int, CaseIterable, Identifiable, Sendable {
        case light = 108
        case balanced = 116
        case strong = 128

        var id: Int { rawValue }
        var zoomFactor: Double { Double(rawValue) / 100.0 }
        var maxCroppingRatio: Double { 1.0 - 1.0 / zoomFactor }
        var label: String {
            switch self {
            case .light: "Light"
            case .balanced: "Balanced"
            case .strong: "Strong"
            }
        }
        var zoomLabel: String { "\(rawValue)%" }
        var helpText: String {
            switch self {
            case .light: "Light — minimal cropping to protect portraits & edge captions"
            case .balanced: "Balanced — recommended blend of smoothness & framing"
            case .strong: "Strong — maximum stabilization for heavy handheld shake"
            }
        }

        static func fromStored(_ raw: Int) -> ZoomTier {
            switch raw {
            case 105, 108: .light
            case 120, 128: .strong
            default: .balanced
            }
        }
    }

    enum Provider: Equatable {
        case runner(MagicAgent.Kind)
        case external(AgentApp)

        var name: String {
            switch self {
            case .runner(let kind): kind.name
            case .external(let app): app.cursorName
            }
        }
    }

    private static let tierDefaultsKey = "smartStabilizeZoomTier"

    @Published var zoomTier: ZoomTier = ZoomTier.fromStored(UserDefaults.standard.integer(forKey: tierDefaultsKey)) {
        didSet { UserDefaults.standard.set(zoomTier.rawValue, forKey: Self.tierDefaultsKey) }
    }
    @Published private(set) var running = false
    @Published private(set) var status = ""
    @Published private(set) var activeClips: Set<UUID> = []
    @Published private(set) var notes: [UUID: String] = [:]
    @Published private(set) var errors: [UUID: String] = [:]

    private var task: Task<Void, Never>?
    private var process: Process?
    private var draft: MCPDraft?
    private var startedServer = false
    private var generation = UUID()

    deinit {
        process?.terminate()
        task?.cancel()
    }

    /// Returns the active connected AI provider without disk churn, preferring the user's selected Magic tab.
    func activeProvider(refresh: Bool = false) -> Provider? {
        let magic = MagicAgent.shared
        let connect = AgentConnect.shared
        if refresh { connect.refresh() }
        if let kind = magic.tab.kind, magic.available.contains(kind) {
            return .runner(kind)
        }
        if let app = magic.tab.client, MCPServer.shared.enabled, connect.states[app] == .connected {
            return .external(app)
        }
        if let firstRunner = magic.available.first {
            return .runner(firstRunner)
        }
        if MCPServer.shared.enabled {
            for app in [AgentApp.antigravity, .gemini, .deepseek] where connect.states[app] == .connected {
                return .external(app)
            }
        }
        return nil
    }

    func cancel() {
        generation = UUID()
        task?.cancel()
        task = nil
        process?.terminate()
        process = nil
        cleanupServerAndDraft()
        running = false
        status = ""
        activeClips = []
    }

    func clear() {
        cancel()
        notes = [:]
        errors = [:]
    }

    private func cleanupServerAndDraft() {
        draft?.close()
        draft = nil
        if startedServer, !MCPServer.shared.enabled {
            MCPServer.shared.stop()
        }
        startedServer = false
    }

    private struct PreparedClip: Sendable {
        let clip: Clip
        let assetID: UUID
        let clipName: String
        let url: URL
        let span: Range<Double>
        let motion: CameraMotion
        let stamp: String?
        let previous: TranslationStabilization?
        let sampleTimes: [Double]
        let profile: CameraMotion.MotionProfile
    }

    struct Recommendation: Sendable {
        let settings: StabilizationSettings
        let reason: String
    }

    func analyze(_ clips: [Clip], in model: EditorModel, job: StabilizationJob) {
        guard !running, job.active == nil else { return }
        let targets = clips.filter { $0.kind == .video && !$0.isFreeze }
        guard !targets.isEmpty else { return }
        guard let provider = activeProvider(refresh: true) else {
            model.showAgents = true
            return
        }

        let tier = zoomTier
        let token = UUID()
        generation = token
        running = true
        activeClips = Set(targets.map(\.id))
        for c in targets {
            errors[c.id] = nil
            notes[c.id] = nil
        }
        status = "Preparing motion data…"

        task = Task { [weak self, weak model, weak job] in
            guard let self, let model, let job else { return }
            defer {
                if self.generation == token {
                    self.cleanupServerAndDraft()
                    self.process = nil
                    self.task = nil
                    self.running = false
                    self.status = ""
                    self.activeClips = []
                }
            }

            var prepared = [PreparedClip]()
            var runtimeMap = [UUID: MediaRuntime]()
            var newlyTracked = [UUID: (Clip, TranslationStabilization, MediaRuntime)]()

            for (index, clip) in targets.enumerated() {
                guard self.generation == token, !Task.isCancelled else { return }
                guard let assetID = clip.assetID,
                      let runtime = model.media.runtimes[assetID], runtime.videoTrack != nil,
                      let asset = model.project.asset(assetID),
                      let span = clip.stabilizationRange(length: asset.duration),
                      !model.project.isLocked(clip.trackID),
                      model.project.clip(clip.id) == clip else {
                    self.errors[clip.id] = "Clip changed, locked or offline."
                    continue
                }
                runtimeMap[clip.id] = runtime
                let url = runtime.asset.url
                let old = clip.stabilization
                let key = StabilizationCache.key(url: url, start: span.lowerBound, end: span.upperBound)

                do {
                    let motion: CameraMotion
                    let usedSpan: Range<Double>
                    let stamp: String?

                    if let old, old.covers(clip, length: asset.duration), let m = old.motion,
                       old.sourceStamp == nil || old.sourceStamp == StabilizationCache.key(url: url, start: old.start, end: old.end) {
                        motion = m
                        usedSpan = old.start..<old.end
                        stamp = old.sourceStamp
                    } else if let key, let cached = StabilizationCache.read(key) {
                        motion = cached
                        usedSpan = span
                        stamp = key
                        if case .external = provider {
                            var settings = old?.settings ?? .init()
                            settings.croppingRatio = tier.maxCroppingRatio
                            settings.autoZoom = true
                            let s0 = span.lowerBound, s1 = span.upperBound
                            var path = try await Task.detached {
                                try cached.solve(settings, asset: assetID, start: s0, end: s1, lockedZoom: tier.zoomFactor)
                            }.value
                            path.sourceStamp = key
                            path.revision = UUID()
                            newlyTracked[clip.id] = (clip, path, runtime)
                        }
                    } else {
                        let prefix = targets.count > 1 ? "Tracking motion (\(index + 1)/\(targets.count))" : "Tracking motion"
                        self.status = "\(prefix) · 0%"
                        var baseSettings = old?.settings ?? .init()
                        baseSettings.croppingRatio = tier.maxCroppingRatio
                        baseSettings.autoZoom = true
                        var tracked = try await TranslationStabilizer.analyze(
                            url: url, assetID: assetID, start: span.lowerBound, end: span.upperBound,
                            settings: baseSettings
                        ) { [weak self] pct in
                            Task { @MainActor in
                                guard let self, self.generation == token else { return }
                                self.status = "\(prefix) · \(Int((pct * 100).rounded()))%"
                            }
                        }
                        guard self.generation == token, !Task.isCancelled else { return }
                        guard let m = tracked.motion else {
                            self.errors[clip.id] = "Motion data unavailable for this clip."
                            continue
                        }
                        if let key {
                            tracked.sourceStamp = key
                            StabilizationCache.store(m, key: key)
                        }
                        tracked.revision = UUID()
                        motion = m
                        usedSpan = span
                        stamp = tracked.sourceStamp
                        if case .external = provider {
                            let s0 = span.lowerBound, s1 = span.upperBound
                            var lockedPath = try await Task.detached {
                                try m.solve(baseSettings, asset: assetID, start: s0, end: s1, lockedZoom: tier.zoomFactor)
                            }.value
                            lockedPath.sourceStamp = tracked.sourceStamp
                            lockedPath.revision = UUID()
                            newlyTracked[clip.id] = (clip, lockedPath, runtime)
                        }
                    }

                    prepared.append(PreparedClip(
                        clip: clip,
                        assetID: assetID,
                        clipName: model.project.name(of: clip),
                        url: url,
                        span: usedSpan,
                        motion: motion,
                        stamp: stamp,
                        previous: old,
                        sampleTimes: Self.sampleTimes(in: usedSpan),
                        profile: motion.profile()
                    ))
                } catch {
                    guard self.generation == token else { return }
                    self.errors[clip.id] = error.localizedDescription
                }
            }

            guard self.generation == token, !Task.isCancelled, !prepared.isEmpty else { return }
            let _ = job

            switch provider {
            case .external(let app):
                if !newlyTracked.isEmpty {
                    model.mutate { p in
                        for (_, (orig, path, rt)) in newlyTracked {
                            if let i = p.index(of: orig.id), p.clips[i] == orig,
                               !p.isLocked(orig.trackID), model.media.runtimes[path.asset] === rt {
                                p.clips[i].stabilization = path
                            }
                        }
                    }
                }
                self.dispatchExternal(app: app, tier: tier, prepared: prepared, model: model)

            case .runner(let kind):
                await self.runHeadless(kind: kind, tier: tier, prepared: prepared, runtimes: runtimeMap, model: model, token: token)
            }
        }
    }

    // MARK: - External MCP Desktop Client Handoff

    private func dispatchExternal(app: AgentApp, tier: ZoomTier, prepared: [PreparedClip], model: EditorModel) {
        let server = MCPServer.shared
        guard server.enabled, server.listeningPort == MCPServer.port else {
            let msg = server.problem ?? "Wait for GhostCut’s MCP server to start, then try again."
            for item in prepared { errors[item.clip.id] = msg }
            return
        }
        let serverName = AgentConnect.shared.externalSetup(app).server
        let prompt = Self.externalPrompt(prepared: prepared, tier: tier)
        let message = MagicHandoff.request(prompt, server: serverName, project: model.title, projectID: model.mcpID, context: nil)
        let prefill = app == .antigravity && AgentConnect.appURL(AgentConnect.antigravityIDs[0]) != nil

        if prefill, let link = MagicHandoff.antigravityURL(message), let url = app.desktopURL {
            NSWorkspace.shared.open([link], withApplicationAt: url, configuration: .init()) { [weak self] _, error in
                if let error {
                    Task { @MainActor in
                        for item in prepared { self?.errors[item.clip.id] = error.localizedDescription }
                    }
                }
            }
            for item in prepared {
                notes[item.clip.id] = "Sent to \(app.cursorName) (\(tier.label)) — review and send there to apply AI parameters."
            }
        } else {
            NSPasteboard.general.clearContents()
            guard NSPasteboard.general.setString(message, forType: .string) else {
                for item in prepared { errors[item.clip.id] = "Couldn’t copy the AI stabilization request." }
                return
            }
            if let url = app.desktopURL {
                _ = NSWorkspace.shared.open(url)
            }
            for item in prepared {
                notes[item.clip.id] = "Copied request for \(app.cursorName) (\(tier.label)) — paste and send there to apply AI parameters."
            }
        }
    }

    // MARK: - Headless CLI Runner (Claude / ChatGPT Codex)

    private func runHeadless(kind: MagicAgent.Kind, tier: ZoomTier, prepared: [PreparedClip],
                             runtimes: [UUID: MediaRuntime], model: EditorModel, token: UUID) async {
        let cli = kind == .claude ? AgentConnect.shared.claudeCLI : AgentConnect.shared.codexCLI
        guard let cli else {
            for item in prepared { errors[item.clip.id] = "\(kind.name) CLI is not available on this Mac." }
            return
        }
        guard await ensureServerReady() else {
            for item in prepared { errors[item.clip.id] = "Couldn’t open local MCP endpoint for \(kind.name)." }
            return
        }
        guard generation == token, !Task.isCancelled else { return }

        status = "Checking \(kind.name) sign-in…"
        guard await ensureSignedIn(kind: kind, cli: cli, token: token) else {
            for item in prepared where errors[item.clip.id] == nil {
                errors[item.clip.id] = "Sign in to \(kind.name) in Magic first."
            }
            return
        }
        guard generation == token, !Task.isCancelled, let endpoint = MCPServer.shared.localEndpoint else { return }

        let d = MCPDraft.open(model.project, model: model)
        d.playhead = model.playhead
        draft = d
        let url = "\(endpoint)?draft=\(d.token)"
        let prompt = Self.runnerPrompt(prepared: prepared, tier: tier)

        status = "\(kind.name) is inspecting frames (\(tier.label))…"
        let outcome = await executeRunner(kind: kind, cli: cli, url: url, prompt: prompt, token: token)
        guard generation == token, !Task.isCancelled else { return }

        if let failure = outcome.failure {
            for item in prepared { errors[item.clip.id] = String(failure.prefix(240)) }
            return
        }

        let parsed = Self.parseRecommendations(from: outcome.message, prepared: prepared, tier: tier)
        guard !parsed.isEmpty else {
            let fallback = outcome.message.trimmingCharacters(in: .whitespacesAndNewlines)
            let msg = fallback.isEmpty ? "\(kind.name) didn’t return valid stabilization JSON." : String(fallback.prefix(240))
            for item in prepared { errors[item.clip.id] = msg }
            return
        }

        status = "Solving \(tier.label.lowercased()) stabilization…"
        var solved = [UUID: (Clip, TranslationStabilization, MediaRuntime, String)]()
        for item in prepared {
            guard generation == token, !Task.isCancelled else { return }
            guard let rec = parsed[item.clip.id] ?? (prepared.count == 1 ? parsed.values.first : nil),
                  let rt = runtimes[item.clip.id] else {
                errors[item.clip.id] = "\(kind.name) skipped parameters for this clip."
                continue
            }
            do {
                var settings = rec.settings
                if settings.mode == .perspective && item.motion.steps.first(where: { $0.homography != nil }) == nil {
                    settings.mode = .similarity
                }
                // Enforce the exact unified Zoom tier ceiling across all selected clips so adjacent cuts match seamlessly.
                settings.autoZoom = true
                settings.croppingRatio = tier.maxCroppingRatio
                let motion = item.motion
                let assetID = item.assetID
                let s0 = item.span.lowerBound, s1 = item.span.upperBound
                let locked = tier.zoomFactor
                var path = try await Task.detached {
                    try motion.solve(settings, asset: assetID, start: s0, end: s1, lockedZoom: locked)
                }.value
                path.sourceStamp = item.stamp
                path.enabled = true
                path.revision = UUID()
                solved[item.clip.id] = (item.clip, path, rt, rec.reason)
            } catch {
                errors[item.clip.id] = error.localizedDescription
            }
        }

        guard generation == token, !Task.isCancelled, !solved.isEmpty else { return }
        model.mutate { p in
            for (id, (_, path, rt, reason)) in solved {
                guard let i = p.index(of: id), !p.isLocked(p.clips[i].trackID),
                      p.clips[i].assetID == path.asset,
                      model.media.runtimes[path.asset] === rt else {
                    self.errors[id] = "Clip changed while AI was analyzing. Try again."
                    continue
                }
                p.clips[i].stabilization = path
                let summary = reason.isEmpty ? "Parameters tuned for \(tier.label.lowercased()) stabilization." : reason
                self.notes[id] = "\(kind.name) (\(tier.label)): \(summary)"
            }
        }
    }

    private func ensureServerReady() async -> Bool {
        let server = MCPServer.shared
        if !server.running {
            server.start()
            startedServer = true
        }
        for _ in 0..<40 where server.localEndpoint == nil {
            try? await Task.sleep(nanoseconds: 50_000_000)
        }
        return server.localEndpoint != nil
    }

    private func ensureSignedIn(kind: MagicAgent.Kind, cli: URL, token: UUID) async -> Bool {
        if await checkSignedIn(kind: kind, cli: cli) { return true }
        guard generation == token else { return false }
        let ask = GhostCutAlert()
        ask.messageText = "Sign in to \(kind.name)"
        ask.informativeText = kind == .claude
            ? "AI Stabilize uses Claude through Claude Code on this Mac. Sign in once in your browser to continue."
            : "AI Stabilize uses ChatGPT through Codex on this Mac. Sign in once in your browser to continue."
        ask.addButton(withTitle: "Sign In")
        ask.addButton(withTitle: "Cancel")
        guard ask.runModal() == .alertFirstButtonReturn else { return false }
        status = "Signing in to \(kind.name)…"
        _ = await runSimple(cli: cli, args: kind == .claude ? ["auth", "login", "--claudeai"] : ["login"])
        guard generation == token else { return false }
        return await checkSignedIn(kind: kind, cli: cli)
    }

    private func checkSignedIn(kind: MagicAgent.Kind, cli: URL) async -> Bool {
        switch kind {
        case .claude:
            let out = await runSimple(cli: cli, args: ["auth", "status", "--json"])
            guard let data = out.data(using: .utf8),
                  let json = try? JSONSerialization.jsonObject(with: data) as? [String: Any] else { return false }
            return json["loggedIn"] as? Bool ?? false
        case .chatgpt:
            let out = await runSimple(cli: cli, args: ["login", "status"])
            return out.localizedCaseInsensitiveContains("logged in") && !out.localizedCaseInsensitiveContains("not logged in")
        }
    }

    private static var runnerEnvironment: [String: String] {
        var env = ProcessInfo.processInfo.environment
        env["PATH"] = "/usr/bin:/bin:/usr/sbin:/sbin:/opt/homebrew/bin:/usr/local/bin:" + (env["PATH"] ?? "")
        return env
    }

    private func runSimple(cli: URL, args: [String]) async -> String {
        let p = Process()
        p.executableURL = cli
        p.arguments = args
        p.environment = Self.runnerEnvironment
        let pipe = Pipe()
        p.standardOutput = pipe
        p.standardError = pipe
        do { try p.run() } catch { return error.localizedDescription }
        process = p
        let data = await Task.detached { () -> Data in
            let d = pipe.fileHandleForReading.readDataToEndOfFile()
            p.waitUntilExit()
            return d
        }.value
        if process === p { process = nil }
        return String(data: data, encoding: .utf8) ?? ""
    }

    private func executeRunner(kind: MagicAgent.Kind, cli: URL, url: String,
                               prompt: String, token: UUID) async -> (message: String, failure: String?) {
        let fm = FileManager.default
        let folder = fm.homeDirectoryForCurrentUser.appendingPathComponent("Library/Application Support/GhostCut/Magic", isDirectory: true)
        try? fm.createDirectory(at: folder, withIntermediateDirectories: true)

        let p = Process()
        p.executableURL = cli
        p.currentDirectoryURL = folder
        let magic = MagicAgent.shared
        let chosenModel = magic.model(for: kind)
        let options = magic.models(for: kind).first { $0.id == chosenModel }
        let fastEffort = options?.efforts.contains("low") == true ? "low" : magic.effort(for: kind)

        switch kind {
        case .claude:
            let config = #"{"mcpServers":{"ghostcut":{"type":"http","url":"\#(url)"}}}"#
            var args = [
                "-p", "--output-format", "stream-json", "--verbose", "--no-session-persistence",
                "--mcp-config", config, "--strict-mcp-config",
                "--permission-mode", "dontAsk",
                "--tools", "",
                "--allowedTools", "mcp__ghostcut__look_at_media", "mcp__ghostcut__get_frame",
            ]
            if !chosenModel.isEmpty { args += ["--model", chosenModel] }
            if !fastEffort.isEmpty { args += ["--effort", fastEffort] }
            p.arguments = args
        case .chatgpt:
            var args = [
                "exec", "--json", "--ephemeral", "--skip-git-repo-check", "--ignore-user-config",
                "-s", "read-only", "-C", folder.path,
                "-c", "mcp_servers.ghostcut.url=\"\(url)\"",
                "-c", "mcp_servers.ghostcut.tool_timeout_sec=120",
                "-c", "mcp_servers.ghostcut.startup_timeout_sec=30",
                "-c", "approval_policy=\"never\"",
            ]
            if !chosenModel.isEmpty { args += ["-m", chosenModel] }
            if !fastEffort.isEmpty { args += ["-c", "model_reasoning_effort=\"\(fastEffort)\""] }
            args += ["-"]
            p.arguments = args
        }

        p.environment = Self.runnerEnvironment
        let input = Pipe(), output = Pipe(), errPipe = Pipe()
        p.standardInput = input
        p.standardOutput = output
        p.standardError = errPipe

        var pending = Data()
        var errData = Data()
        var lastMessage = ""
        var failure: String?

        func parseLine(_ json: [String: Any]) {
            switch kind {
            case .claude:
                switch json["type"] as? String {
                case "result":
                    lastMessage = json["result"] as? String ?? lastMessage
                    if (json["is_error"] as? Bool ?? false) || json["subtype"] as? String != "success" {
                        failure = lastMessage.isEmpty ? "\(kind.name) stopped." : lastMessage
                    }
                case "assistant":
                    guard let content = (json["message"] as? [String: Any])?["content"] as? [[String: Any]] else { return }
                    if content.contains(where: { $0["type"] as? String == "tool_use" }) {
                        self.status = "\(kind.name) is watching frames…"
                    }
                    if let text = content.last(where: { $0["type"] as? String == "text" })?["text"] as? String, !text.isEmpty {
                        lastMessage = text
                    }
                default: break
                }
            case .chatgpt:
                let type = json["type"] as? String ?? ""
                let item = json["item"] as? [String: Any] ?? [:]
                switch (type, item["type"] as? String) {
                case ("item.started", "mcp_tool_call"):
                    self.status = "\(kind.name) is watching frames…"
                case ("item.completed", "agent_message"):
                    if let text = item["text"] as? String, !text.isEmpty { lastMessage = text }
                case ("turn.failed", _):
                    failure = ((json["error"] as? [String: Any])?["message"] as? String) ?? "\(kind.name) stopped."
                case ("error", _):
                    failure = json["message"] as? String ?? failure
                default: break
                }
            }
        }

        func drain(_ chunk: Data) {
            pending.append(chunk)
            while let nl = pending.firstIndex(of: 0x0A) {
                let line = pending[pending.startIndex..<nl]
                pending.removeSubrange(pending.startIndex...nl)
                if let json = try? JSONSerialization.jsonObject(with: line) as? [String: Any] {
                    parseLine(json)
                }
            }
        }

        return await withCheckedContinuation { continuation in
            output.fileHandleForReading.readabilityHandler = { handle in
                let data = handle.availableData
                if data.isEmpty { handle.readabilityHandler = nil; return }
                Task { @MainActor in
                    guard self.generation == token else { return }
                    drain(data)
                }
            }
            errPipe.fileHandleForReading.readabilityHandler = { handle in
                let data = handle.availableData
                if data.isEmpty { handle.readabilityHandler = nil; return }
                Task { @MainActor in errData.append(data.prefix(16_000)) }
            }
            p.terminationHandler = { proc in
                Task { @MainActor in
                    try? await Task.sleep(nanoseconds: 200_000_000)
                    output.fileHandleForReading.readabilityHandler = nil
                    errPipe.fileHandleForReading.readabilityHandler = nil
                    if !pending.isEmpty {
                        drain(Data([0x0A]))
                    }
                    if self.process === proc { self.process = nil }
                    let code = proc.terminationStatus
                    if failure == nil && code != 0 && lastMessage.isEmpty {
                        let stderr = String(data: errData, encoding: .utf8)?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
                        failure = stderr.isEmpty ? "\(kind.name) exited (code \(code))." : stderr
                    }
                    continuation.resume(returning: (lastMessage, failure))
                }
            }
            do {
                try p.run()
                self.process = p
                input.fileHandleForWriting.write(Data(prompt.utf8))
                try? input.fileHandleForWriting.close()
            } catch {
                continuation.resume(returning: ("", error.localizedDescription))
            }
        }
    }

    // MARK: - Prompts & JSON Parsing

    static func sampleTimes(in span: Range<Double>, count: Int = 6) -> [Double] {
        let lo = span.lowerBound, hi = max(lo, span.upperBound)
        let dur = hi - lo
        guard dur > 0.08, count > 1 else {
            return [((lo + hi) * 0.5 * 100).rounded() / 100]
        }
        return (0..<count).map { i in
            let f = (Double(i) + 0.5) / Double(count)
            return ((lo + dur * f) * 100).rounded() / 100
        }
    }

    private static func parameterRules(for tier: ZoomTier) -> String {
        let cropPct = (tier.maxCroppingRatio * 100)
        let exCap = (tier.zoomFactor - 1.0) * 0.85
        return String(
            format: """
            Target Unified Zoom Tier: %@ (fixed constant zoom = %.2fx, maximum crop ceiling = %.1f%%, cropping_ratio = %.4f).
            All selected clips will be locked to this exact %@ Zoom so cuts connect seamlessly without zoom jumps.
            Choose optimal stabilization parameters within this %@ Zoom ceiling:
            - mode: "Translation" (X/Y shift only; minimal warp when roll_peak < 0.25° and no 3D tilt), "Similarity" (default; X/Y + roll + scale, safest for handheld shots, pans, telephoto, talking heads, or burned-in captions/watermarks), or "Perspective" (8-DOF 3D warp; use only when perspective_coverage >= 75%% and wide-angle 3D walking/parallax clearly benefits).
            - camera_lock: true ONLY when the visual frames show an intended static tripod shot AND excursion_x < %.3f AND excursion_y < %.3f AND scale_net < 6%% AND subjects/text have safe margin inside the %.1f%% crop. Otherwise false.
            - zoom: true (always true).
            - optimize_path: true for smooth L1 camera velocity (false only when camera_lock is true).
            - cropping_ratio: %.4f (fixed to match the %@ unified Zoom tier).
            - smooth (0.0 to 1.0): temporal smoothing strength for the ADMM L1 corridor solver (0.35–0.55 for light micro-shake or snappy handheld feel; 0.60–0.80 for standard handheld/walking/panning; 0.80–0.95 for heavy shake or slow cinematic/aerial glide to extract maximum smoothness inside the %@ corridor).
            - strength (0.0 to 1.0): overall correction blend (0.85–1.00 normally; 0.55–0.82 if subjects/subtitles sit very close to frame edges or shake exceeds the %@ budget).
            - keyframes: [] when shake and framing are uniform across the clip; OR 2–4 {"time": <source_seconds_within_range>, "value": <0..1>} points sorted by time to adapt stabilization strength across different phases of the shot (e.g. lower strength where a face/caption nears the edge, full strength during shaky movement) while keeping the unified %@ Zoom.
            """,
            tier.zoomLabel, tier.zoomFactor, cropPct, tier.maxCroppingRatio,
            tier.zoomLabel, tier.zoomLabel, exCap, exCap, cropPct,
            tier.maxCroppingRatio, tier.zoomLabel, tier.zoomLabel, tier.zoomLabel, tier.zoomLabel
        )
    }

    private static func clipLines(_ prepared: [PreparedClip]) -> String {
        prepared.map { item in
            let times = item.sampleTimes.map { String(format: "%.2f", $0) }.joined(separator: ", ")
            return String(
                format: "- clip_id: \"%@\", name: \"%@\", asset_id: \"%@\", source_range: [%.3f, %.3f], sample_times: [%@]\n  motion_profile: %@",
                item.clip.id.uuidString, item.clipName, item.assetID.uuidString,
                item.span.lowerBound, item.span.upperBound, times, item.profile.promptSummary
            )
        }.joined(separator: "\n")
    }

    private static func runnerPrompt(prepared: [PreparedClip], tier: ZoomTier) -> String {
        let ratioStr = String(format: "%.4f", tier.maxCroppingRatio)
        return """
        You are GhostCut's Smart Stabilization cinematographer.
        Inspect the video frames for each clip below by calling `look_at_media` with its `asset_id` and `times` = `sample_times`.
        Evaluate both the visual composition (subject type, proximity of faces/heads/subtitles/UI to frame borders, intentional camera movement vs unwanted shake) and the quantitative `motion_profile`.

        Clips to analyze:
        \(clipLines(prepared))

        \(parameterRules(for: tier))

        Do not ask questions and do not modify the project. After calling `look_at_media`, output ONLY raw valid JSON (no markdown fences, no extra prose) in this exact format:
        {"clips":[{"clip_id":"<UUID>","mode":"Similarity","camera_lock":false,"zoom":true,"optimize_path":true,"cropping_ratio":\(ratioStr),"smooth":0.48,"strength":0.95,"keyframes":[],"reason":"One concise sentence explaining what you saw in the frames and how you tuned parameters for \(tier.label) stabilization."}]}
        """
    }

    private static func externalPrompt(prepared: [PreparedClip], tier: ZoomTier) -> String {
        """
        Smart-stabilize the following timeline video clip(s) at the unified \(tier.label) (\(tier.zoomLabel)) Zoom tier by combining visual frame inspection with optical-flow motion telemetry:
        \(clipLines(prepared))

        Steps:
        1. Call `look_at_media` for each clip's `asset_id` with `times` set to `sample_times` (and optionally `get_stabilization` to inspect `motion_profile`).
        2. Choose optimal parameters for each clip using these GhostCut rules:
        \(parameterRules(for: tier))
        3. Call `set_stabilization` for each clip with `cropping_ratio` set to \(String(format: "%.4f", tier.maxCroppingRatio)) and your chosen parameters, poll `get_stabilization_status` until state is "completed", and briefly explain your choices.
        """
    }

    private static func parseRecommendations(from raw: String, prepared: [PreparedClip], tier: ZoomTier) -> [UUID: Recommendation] {
        guard let root = extractJSONObject(from: raw) else { return [:] }
        let items: [[String: Any]]
        if let list = root["clips"] as? [[String: Any]] {
            items = list
        } else if root["mode"] != nil || root["cropping_ratio"] != nil || root["smooth"] != nil {
            items = [root]
        } else {
            return [:]
        }

        let byID = Dictionary(uniqueKeysWithValues: prepared.map { ($0.clip.id, $0) })
        let exCap = (tier.zoomFactor - 1.0) * 1.15
        var out = [UUID: Recommendation]()

        for (idx, obj) in items.enumerated() {
            let targetID: UUID?
            if let idStr = obj["clip_id"] as? String, let uuid = UUID(uuidString: idStr), byID[uuid] != nil {
                targetID = uuid
            } else if idx < prepared.count && items.count == prepared.count {
                targetID = prepared[idx].clip.id
            } else if prepared.count == 1 {
                targetID = prepared[0].clip.id
            } else {
                targetID = nil
            }
            guard let id = targetID, let prep = byID[id] else { continue }

            var s = prep.previous?.settings ?? StabilizationSettings()
            if let m = obj["mode"] as? String,
               let mode = StabilizationSettings.Mode.allCases.first(where: { $0.rawValue.caseInsensitiveCompare(m) == .orderedSame }) {
                s.mode = mode
            }
            if let lock = boolValue(obj["camera_lock"] ?? obj["cameraLock"]) { s.cameraLock = lock }
            s.autoZoom = true
            if let opt = boolValue(obj["optimize_path"] ?? obj["optimizePath"]) { s.optimizePath = opt }
            s.croppingRatio = tier.maxCroppingRatio
            if let sm = doubleValue(obj["smooth"]) {
                s.smooth = min(1, max(0, sm))
            }
            if let st = doubleValue(obj["strength"]) {
                s.strength = min(1, max(0, st))
            }
            if s.cameraLock {
                if prep.profile.excursionX > exCap || prep.profile.excursionY > exCap || prep.profile.scaleNet > 0.08 {
                    s.cameraLock = false
                }
            }
            if let rawKeys = obj["keyframes"] as? [[String: Any]] {
                let validKeys = rawKeys.compactMap { k -> StabilizationSettings.Key? in
                    guard let t = doubleValue(k["time"]), let v = doubleValue(k["value"]),
                          t >= prep.span.lowerBound - 1e-4, t <= prep.span.upperBound + 1e-4 else { return nil }
                    let clampedT = min(prep.span.upperBound, max(prep.span.lowerBound, t))
                    return .init(time: clampedT, value: min(1, max(0, v)))
                }.sorted { $0.time < $1.time }
                var dedup = [StabilizationSettings.Key]()
                for k in validKeys where dedup.last.map({ abs($0.time - k.time) > 1e-4 }) ?? true {
                    dedup.append(k)
                }
                s.keys = dedup.count >= 2 ? dedup : nil
            } else {
                s.keys = nil
            }
            let reason = (obj["reason"] as? String ?? "").trimmingCharacters(in: .whitespacesAndNewlines)
            out[id] = Recommendation(settings: s, reason: reason)
        }
        return out
    }

    private static func boolValue(_ any: Any?) -> Bool? {
        if let b = any as? Bool { return b }
        if let n = any as? NSNumber { return n.boolValue }
        if let s = (any as? String)?.lowercased() {
            if s == "true" { return true }
            if s == "false" { return false }
        }
        return nil
    }

    private static func doubleValue(_ any: Any?) -> Double? {
        if let n = any as? NSNumber, CFGetTypeID(n) != CFBooleanGetTypeID(), n.doubleValue.isFinite {
            return n.doubleValue
        }
        if let s = any as? String, let d = Double(s), d.isFinite { return d }
        return nil
    }

    private static func extractJSONObject(from text: String) -> [String: Any]? {
        let trimmed = text.trimmingCharacters(in: .whitespacesAndNewlines)
        if let data = trimmed.data(using: .utf8),
           let obj = try? JSONSerialization.jsonObject(with: data) as? [String: Any] {
            return obj
        }
        let chars = Array(trimmed.utf8)
        var starts = [Int]()
        for i in chars.indices where chars[i] == UInt8(ascii: "{") { starts.append(i) }
        for start in starts {
            var depth = 0
            var inString = false
            var escape = false
            for j in start..<chars.count {
                let c = chars[j]
                if inString {
                    if escape { escape = false }
                    else if c == UInt8(ascii: "\\") { escape = true }
                    else if c == UInt8(ascii: "\"") { inString = false }
                } else {
                    if c == UInt8(ascii: "\"") { inString = true }
                    else if c == UInt8(ascii: "{") { depth += 1 }
                    else if c == UInt8(ascii: "}") {
                        depth -= 1
                        if depth == 0 {
                            let slice = Data(chars[start...j])
                            if let obj = try? JSONSerialization.jsonObject(with: slice) as? [String: Any],
                               obj["clips"] != nil || obj["mode"] != nil || obj["cropping_ratio"] != nil {
                                return obj
                            }
                            break
                        }
                    }
                }
            }
        }
        return nil
    }
}
