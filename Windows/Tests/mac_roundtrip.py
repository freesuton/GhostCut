"""Exercise the original Swift Codable model and the actual C++ project I/O both ways."""
from pathlib import Path
import subprocess
import sys
import tempfile

base = Path(__file__).resolve().parents[2] / "GhostCut" / "Model"
project = (base / "Project.swift").read_text()
editor = (base / "EditorModel.swift").read_text()
folders = (base / "MediaFolders.swift").read_text()
# Only use the declarations / synthesized coders. Leave out UI, tracking and
# unrelated rendering methods. Unused optional effect types are nil in this fixture.
swift = project[:project.index("extension Project {")]
swift = swift[:swift.index("    mutating func trimHead")] + "}\n" + swift[swift.index("extension Comparable"):]
swift += project[project.index("struct Project: Codable"):project.index("extension Project {",project.index("struct Marker:"))]
swift += editor[editor.index("struct SavedDocument:"):editor.index("@MainActor",editor.index("struct SavedDocument:"))]
swift += folders[folders.index("struct MediaFolder:"):folders.index("    var name: String")]+"}\n"
swift += (base / "ZoomMove.swift").read_text()
swift += (base / "Captions.swift").read_text().split("struct CaptionBlock:")[0]
swift += (base / "SpeedRamp.swift").read_text().split("struct SourceClock:")[0]
swift += (base / "Equalizer.swift").read_text().split("struct EqualizerSpan:")[0]
swift += (base / "ColorGrade.swift").read_text().split("final class CubeLUT")[0]
tracking = base.parent / "Engine" / "Stabilization"
camera = (tracking / "CameraPath.swift").read_text()
perspective = (tracking / "Perspective.swift").read_text()
translation = (tracking / "TranslationStabilizer.swift").read_text()
swift += camera[:camera.index("    // Inverse poses")] + "}\n"
swift += perspective[perspective.index("struct WarpQuad"):perspective.index("    func projected")] + "}\n"
swift += translation[translation.index("struct TranslationStabilization"):translation.index("    func covers")] + "}\n"
swift += """
struct MagicEntry: Codable, Hashable {
    var text: String
    var tab: String
    var date: Date
}
enum MagicHistory { typealias Entry = MagicEntry }

var project = Project()
let original = URL(fileURLWithPath: CommandLine.arguments[1])
let result = URL(fileURLWithPath: CommandLine.arguments[2])
if !FileManager.default.fileExists(atPath: result.path) {
    project.fps = 25
    project.inPoint = 0.4
    project.outPoint = 1.6
    project.videoTracks[0].name = "主画面"
    project.audioTracks[1].duckUnder = project.audioTracks[0].id
    project.audioTracks[1].duckDB = -14
    project.magicHistory = [MagicEntry(text: "Make a highlight cut", tab: "claude", date: Date(timeIntervalSinceReferenceDate: 700000000))]
    let bRoll = MediaBin(name: "B-Roll", parentID: nil)
    let drone = MediaBin(name: "Drone", parentID: bRoll.id)
    project.bins = [bRoll, drone]
    var asset = MediaAsset(path: "/missing/旅行.mp4", name: "旅行.mp4", kind: .video,
                           duration: 2, width: 320, height: 180, fps: 25, hasAudio: true)
    asset.binID = drone.id
    let originalAsset = MediaAsset(path: "/missing/原片.mp4", name: "原片.mp4", kind: .video,
                                   duration: 2, width: 320, height: 180, fps: 25, hasAudio: true)
    project.assets = [asset, originalAsset]
    let link = UUID()
    for track in [project.videoTracks[0],project.audioTracks[0]] {
        project.clips.append(Clip(trackID: track.id, kind: track.kind == .audio ? .audio : .video,
                                  assetID: asset.id, start: 0, duration: 2, linkID: link))
    }
    project.clips[0].reversedFrom = ReverseSource(assetID: originalAsset.id, sourceStart: 0.2)
    project.clips[0].transform = ClipTransform(scale: 2, x: 0.125, y: 0,
        zoom: .starter(.inOut, length: 2), xMove: .starter(.zoomIn, from: -0.2, length: 2))
    project.hdr = true
    project.clips[0].grade = ColorGrade()
    project.clips[0].grade?.look = "Mono"
    project.clips[0].mask = ClipMask()
    project.clips[0].greenScreen = ChromaKey()
    project.clips[0].levels = LevelsAdjust()
    project.clips[0].dropShadow = TextShadow()
    project.clips[0].hueSaturation = HueSaturation()
    project.clips[0].hueSaturation?.shifts[.greens] = HueSaturation.Shift(hue: 7, saturation: 18)
    project.clips[0].ramp = SpeedRamp(inFrom: 0, inTo: 0.3, outFrom: 1.7, outTo: 2, startSpeed: 1, endSpeed: 1)
    let step = CameraMotion.Step(time: 0, segment: 1, dx: 0, dy: 0, x: 0, y: 0, angle: 0, logScale: 0, homography: [])
    let point = TranslationStabilization.Sample(time: 0, x: 0, y: 0, a: 1, b: 0, quad: WarpQuad())
    project.clips[0].stabilization = TranslationStabilization(asset: asset.id, start: 0, end: 2,
        samples: [point], zoom: 1.04, motion: CameraMotion(aspect: 16.0/9, steps: [step]),
        settings: StabilizationSettings(mode: .perspective, keys: [.init(time: 0, value: 0.75)]))
    project.clips[1].voiceIsolation = VoiceIsolation(mode: .background)
    project.clips[1].eq = Equalizer()
    project.clips[1].eq?.bass = 2
    project.clips[1].fadeOutCurve = .smooth
    project.captions = CaptionTrack()
    project.clips[1].captioned = true
    project.captionFixes = [asset.id: [CaptionFix(start: 0.2, text: "测试")]]
    project.markers = [Marker(time: 1, name: "标记", tint: .yellow)]
    try JSONEncoder().encode(SavedDocument(project: project)).write(to: original)
} else {
    let empty = try JSONDecoder().decode(SavedDocument.self, from: Data(contentsOf: URL(fileURLWithPath: result.path + ".empty.ghostcut"))).project
    precondition(empty.markers?.first?.time == 0.5 && empty.videoTracks.count == 2)
    precondition(empty.isHDR && empty.videoTracks[0].name == "主轨")
    precondition(empty.audioTracks[1].duckUnder == empty.audioTracks[0].id && empty.audioTracks[1].duckDB == -15)
    precondition(empty.clips.first?.kind == .text && empty.clips.first?.text.string == "中文标题" && empty.clips.first?.text.outline?.on == true && empty.clips.first?.text.tracking == 8)
    let solid = empty.clips.first { $0.kind == .solid }!
    precondition(solid.mask?.width == 0.5 && solid.dropShadow?.blur == 12 && solid.transform?.scale == 1.5)
    let winEdited = try JSONDecoder().decode(SavedDocument.self, from: Data(contentsOf: URL(fileURLWithPath: result.path + ".win-edited.ghostcut"))).project
    precondition(winEdited.clips[0].hueSaturation?.shifts[.master]?.saturation == 15 && winEdited.clips[0].hueSaturation?.shifts[.reds]?.hue == -12)
    precondition(winEdited.clips[0].grade?.look == nil && winEdited.clips[0].grade?.exposure == 0.4)
    precondition(winEdited.clips[1].eq?.cutRumble == true && winEdited.clips[1].eq?.bass == 3)
    precondition(winEdited.magicHistory?.first?.text == "Make a highlight cut")
    // Re-encode both Windows-authored documents with Swift JSONEncoder so Windows can verify reopening them.
    try JSONEncoder().encode(SavedDocument(project: empty)).write(to: URL(fileURLWithPath: result.path + ".mac-rich.ghostcut"))
    try JSONEncoder().encode(SavedDocument(project: winEdited)).write(to: URL(fileURLWithPath: result.path + ".mac-edited.ghostcut"))
    let before = try JSONDecoder().decode(SavedDocument.self, from: Data(contentsOf: original)).project
    let after = try JSONDecoder().decode(SavedDocument.self, from: Data(contentsOf: result)).project
    precondition(after.captions == before.captions && after.captionFixes == before.captionFixes && after.clips[3].captioned == true)
    precondition(after.magicHistory == before.magicHistory)
    precondition(after.audioTracks[1].duckUnder == before.audioTracks[1].duckUnder && after.audioTracks[1].duckDB == -14)
    precondition(after.inPoint == 0.4 && after.outPoint == 1.6)
    precondition(after.hdr == true && after.clips[2].grade == before.clips[0].grade)
    precondition(after.clips[2].mask == before.clips[0].mask && after.clips[2].greenScreen == before.clips[0].greenScreen)
    precondition(after.clips[2].levels == before.clips[0].levels && after.clips[2].dropShadow == before.clips[0].dropShadow)
    precondition(after.clips[2].hueSaturation == before.clips[0].hueSaturation && after.clips[2].ramp == before.clips[0].ramp)
    precondition(after.clips[2].stabilization == before.clips[0].stabilization)
    precondition(after.clips[0].reversedFrom == before.clips[0].reversedFrom && after.clips[2].reversedFrom == before.clips[0].reversedFrom)
    precondition(after.clips[3].voiceIsolation == before.clips[1].voiceIsolation)
    precondition(after.clips[3].eq == before.clips[1].eq && after.clips[3].fadeOutCurve == .smooth)
    precondition(after.fps == 25 && after.clips.count == 4)
    precondition(before.markers == after.markers && before.assets == after.assets)
    precondition(before.bins == after.bins && after.bins?.count == 2 && after.assets[0].binID == after.bins?[1].id && after.assets[1].binID == nil)
    precondition(before.videoTracks == after.videoTracks && before.audioTracks == after.audioTracks)
    precondition(after.clips[0].id == before.clips[0].id && after.clips[0].linkID == before.clips[0].linkID)
    precondition(after.clips[2].linkID == after.clips[3].linkID && after.clips[2].linkID != after.clips[0].linkID)
    precondition(after.clips[2].start == 1 && after.clips[2].sourceStart == 1 && after.clips[2].duration == 1)
    precondition(after.clips[0].transform?.zoom?.p4 == 1)
    precondition(after.clips[2].transform?.zoom?.p3 == 0.5)
    precondition(after.clips[2].transform?.xMove?.from == -0.2)
    precondition(after.clips[0].transform?.at(0)?.x == -0.2)
    precondition(after.clips[0].transform?.at(0.25)?.scale == 1.5)
    print("Swift -> Qt split -> Swift OK")
}
"""
with tempfile.TemporaryDirectory() as directory:
    d = Path(directory)
    source = d / "main.swift"
    source.write_text(swift)
    harness = d / "roundtrip"
    files = [d / "original.room", d / "result.ghostcut"]
    subprocess.run(["swiftc", source, "-o", harness], check=True)
    for program in [harness, sys.argv[1], harness]:
        subprocess.run([program, *files], check=True)
    subprocess.run([sys.argv[1], "--reopen", str(files[1]) + ".mac-rich.ghostcut", str(files[1]) + ".mac-edited.ghostcut"], check=True)
