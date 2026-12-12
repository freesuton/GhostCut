import Foundation

struct StabilizationPrompt {
    let clips: [Clip]
    let message: String

    init?(before: Project, after: Project) {
        let original = Dictionary(uniqueKeysWithValues: before.clips.map { ($0.id, $0) })
        clips = after.clips.filter { clip in
            guard clip.kind == .video, !clip.isFreeze,
                  let path = clip.stabilization, path.enabled, path.asset == clip.assetID,
                  !after.isLocked(clip.trackID) else { return false }
            // Ripple trimming the head keeps the right-hand piece under a new ID.
            guard let old = original[clip.id] else { return true }
            return abs(old.sourceLength - clip.sourceLength) > 0.0001
        }
        guard let first = clips.first else { return nil }
        let summary: String
        if clips.count == 1 {
            let name = after.asset(first.assetID)?.name ?? "Video"
            summary = "“\(name)” was trimmed to \(Timecode.string(first.duration, fps: after.fps))."
        } else {
            summary = "\(clips.count) stabilized clips changed length."
        }
        let outside = clips.filter { $0.stabilization?.covers($0, length: after.asset($0.assetID)?.duration) == false }.count
        let fallback: String
        if outside == 0 {
            fallback = "Not Now keeps the existing stabilization."
        } else if clips.count == 1 {
            fallback = "The new range exceeds the previous analysis. Stabilization is paused until you reanalyze."
        } else {
            fallback = "Stabilization is paused for clips outside their analyzed range. Other clips keep their current stabilization."
        }
        message = summary + " Analyze the new range?\n\n" + fallback
    }
}
