import Foundation

@MainActor
enum StabilizationTools {
    private static let actions = [
        ("analyze_stabilization","Analyze video clips in the background. Reuses cached motion unless force is true. Poll get_stabilization_status before exporting."),
        ("set_stabilization","Change settings on analyzed videos. Use enabled alone for instant bypass. To replace animated strength with a constant, include keyframes: []. Poll get_stabilization_status after parameter changes."),
        ("get_stabilization","Read stabilization, zoom and keyframes in source seconds."),
        ("get_stabilization_status","Read progress, cache hits and errors for the last batch in this document."),
        ("cancel_stabilization","Cancel the current batch before applying its results."),
        ("reset_stabilization","Remove stabilization from the specified clips in a single undo step.")
    ]
    static var definitions: [[String:Any]] {
        actions.map { name, description in
            var props = [String:Any]()
            var required = [String]()
            if name != "get_stabilization_status" && name != "cancel_stabilization" {
                props["clip_ids"] = ["type":"array", "items":["type":"string"], "minItems":1, "uniqueItems":true,
                                     "description":"Video clip UUIDs from get_project."] as [String:Any]
                required = ["clip_ids"]
            }
            if name == "set_stabilization" || name == "analyze_stabilization" {
                props["mode"] = ["type":"string","enum":["Translation","Similarity","Perspective"]] as [String:Any]
                for k in ["camera_lock","zoom","optimize_path",name == "set_stabilization" ? "enabled" : "force"] {
                    props[k] = ["type":"boolean"]
                }
                let unit: [String:Any] = ["type":"number","minimum":0,"maximum":1]
                for k in ["smooth","strength","cropping_ratio"] { props[k] = unit }
                let item: [String:Any] = ["type":"object","properties":["time":["type":"number"],"value":unit],
                                          "required":["time","value"]]
                props["keyframes"] = ["type":"array","items":item,"description":"Strength keys in original source seconds. Empty clears keys."] as [String:Any]
            }
            let schema: [String:Any] = ["type":"object","properties":props,"required":required,"additionalProperties":false]
            return ["name":name,"title":name.replacingOccurrences(of:"_",with:" ").capitalized,
                    "description":description,"inputSchema":schema,
                    "annotations":["readOnlyHint":name.hasPrefix("get_"),"destructiveHint":false,"openWorldHint":false]]
        }
    }

    static func summary(_ c: Clip, project: Project) -> [String:Any] {
        guard let s = c.stabilization else { return ["analyzed":false] }
        let options = s.settings ?? .init(mode:.translation)
        var out: [String:Any] = [
            "analyzed":true, "enabled":s.enabled, "covered":s.covers(c,length:project.asset(c.assetID)?.duration),
            "source_start":s.start, "source_end":s.end, "zoom_factor":s.zoom, "mode":options.mode.rawValue,
            "camera_lock":options.cameraLock, "zoom":options.autoZoom, "smooth":options.smooth,
            "strength":options.strength,"cropping_ratio":options.croppingRatio,"optimize_path":options.optimizePath ?? true
        ]
        if let motion = s.motion {
            out["motion_profile"] = motion.profile().dictionary
        }
        return out
    }

    static func call(_ name:String, _ args:[String:Any], model:EditorModel) throws -> [String:Any] {
        let job = model.stabilizationJob
        func status() -> [String:Any] {
            ["state":job.state, "active_clip":job.active?.uuidString ?? "", "fraction":job.fraction,
             "processed":job.processed, "total":job.total, "applied":job.applied, "cache_hits":job.cacheHits,
             "errors":Dictionary(uniqueKeysWithValues:job.failures.map { ($0.key.uuidString,$0.value) })]
        }
        if name == "get_stabilization_status" { return status() }
        if name == "cancel_stabilization" { if job.active != nil { job.cancel() }; return status() }
        let project = model.project
        guard let ids = args["clip_ids"] as? [String], !ids.isEmpty else { throw MCPToolError("Supply video clip_ids.") }
        let clips: [Clip] = try ids.map { id in
            guard let uuid = UUID(uuidString:id), let c = project.clip(uuid), c.kind == .video, !c.isFreeze else {
                throw MCPToolError("Expected a timeline video clip: \(id)")
            }
            return c
        }
        let selected = Set(clips.map(\.id))
        guard selected.count == clips.count else { throw MCPToolError("Duplicate clip IDs.") }
        func read() -> [String:Any] {
            var result = [String:Any]()
            for c in clips {
                guard let current = model.project.clip(c.id) else { continue }
                var info = summary(current,project:model.project)
                info["keyframes"] = (current.stabilization?.settings?.keys ?? []).map { ["time":$0.time,"value":$0.value] }
                result[c.id.uuidString] = info
            }
            return result
        }
        if name == "get_stabilization" { return read() }
        guard job.active == nil else { throw MCPToolError("Stabilization is busy. Wait or cancel it first.") }
        guard !clips.contains(where:{ project.isLocked($0.trackID) }) else { throw MCPToolError("Unlock the video tracks first.") }
        if name == "reset_stabilization" {
            model.mutate { p in
                for i in p.clips.indices where selected.contains(p.clips[i].id) { p.clips[i].stabilization = nil }
            }
            return read()
        }
        if name == "set_stabilization", clips.contains(where: { $0.stabilization == nil }) {
            throw MCPToolError("Run analyze_stabilization first.")
        }
        func flag(_ key: String) throws -> Bool? {
            guard let raw = args[key] else { return nil }
            guard let n = raw as? NSNumber, CFGetTypeID(n) == CFBooleanGetTypeID() else { throw MCPToolError("Expected Boolean: \(key)") }
            return n.boolValue
        }
        if let enabled = try flag("enabled") {
            guard name == "set_stabilization", args.count == 2 else { throw MCPToolError("Set enabled separately.") }
            model.mutate { p in
                for i in p.clips.indices where selected.contains(p.clips[i].id) { p.clips[i].stabilization?.enabled = enabled }
            }
            return read()
        }
        func number(_ raw:Any?, _ key:String, max:Double = 1) throws -> Double {
            guard let n = raw as? NSNumber, CFGetTypeID(n) != CFBooleanGetTypeID(), n.doubleValue.isFinite,
                  n.doubleValue >= 0, n.doubleValue <= max else { throw MCPToolError("Invalid \(key).") }
            return n.doubleValue
        }
        var options = [UUID:StabilizationSettings]()
        for c in clips {
            var s = c.stabilization?.settings ?? .init()
            if let raw = args["mode"] {
                guard let mode = StabilizationSettings.Mode(rawValue: raw as? String ?? "") else { throw MCPToolError("Invalid mode.") }
                s.mode = mode
            }
            if let v = args["smooth"] { s.smooth = try number(v,"smooth") }
            if let v = args["strength"] {
                if s.keys?.isEmpty == false && args["keyframes"] == nil {
                    throw MCPToolError("Strength is animated. Supply keyframes or clear with keyframes: [].")
                }
                s.strength = try number(v,"strength")
            }
            if let v = args["cropping_ratio"] { s.croppingRatio = try number(v,"cropping_ratio") }
            if let v = try flag("optimize_path") { s.optimizePath = v }
            if let v = try flag("camera_lock") { s.cameraLock = v }
            if let v = try flag("zoom") { s.autoZoom = v }
            if let raw = args["keyframes"] {
                guard let keys = raw as? [[String:Any]], let span = c.stabilizationRange(length:project.asset(c.assetID)?.duration)
                else { throw MCPToolError("Invalid keyframes.") }
                var points = [StabilizationSettings.Key]()
                for k in keys {
                    let time = try number(k["time"],"time",max:span.upperBound)
                    guard time >= span.lowerBound else { throw MCPToolError("Key outside source range.") }
                    points.append(.init(time:time,value:try number(k["value"],"value")))
                }
                guard Set(points.map(\.time)).count == points.count else { throw MCPToolError("Duplicate key times.") }
                s.keys = points.isEmpty ? nil : points.sorted { $0.time < $1.time }
            }
            options[c.id] = s
        }
        job.batch(clips,in:model,options:options,force:try flag("force") ?? false, preserveBypass:name == "set_stabilization")
        return status()
    }
}
