import SwiftUI
import AppKit
import AVFoundation

/// Displays decoded frames straight from the player's video output. The last frame stays up while
/// a new composition is swapped in, so edits never flash black.
final class PreviewSurface: NSView {
    private let model: EditorModel
    private var link: CADisplayLink?
    private var current: CVPixelBuffer?

    init(model: EditorModel) {
        self.model = model
        super.init(frame: .zero)
        wantsLayer = true
        layer?.backgroundColor = NSColor.black.cgColor
        layer?.contentsGravity = .resize
        layer?.minificationFilter = .trilinear
    }

    required init?(coder: NSCoder) { fatalError() }

    override func viewDidMoveToWindow() {
        super.viewDidMoveToWindow()
        link?.invalidate()
        link = nil
        guard window != nil else { return }
        // A viewer that has just appeared (full screen, say) starts on the frame already showing.
        if current == nil, let last = model.engine.lastFrame {
            current = last
            show(last)
        }
        let l = displayLink(target: self, selector: #selector(step(_:)))
        l.add(to: .main, forMode: .common)
        link = l
    }

    /// Whether a frame has the viewer's shape. A frame made for the sequence's old shape (it went from vertical to
    /// wide, say) would be stretched to fill: it isn't shown, so the viewer is black for that moment instead.
    private func fits(_ buffer: CVPixelBuffer) -> Bool {
        let w = CGFloat(CVPixelBufferGetWidth(buffer)), h = CGFloat(CVPixelBufferGetHeight(buffer))
        guard w > 0, h > 0, bounds.width > 0, bounds.height > 0 else { return true }
        return abs((w / h) / (bounds.width / bounds.height) - 1) < 0.02
    }

    private func show(_ buffer: CVPixelBuffer?) {
        CATransaction.begin()
        CATransaction.setDisableActions(true)
        let surface = buffer.flatMap { fits($0) ? CVPixelBufferGetIOSurface($0)?.takeUnretainedValue() : nil }
        if let buffer, let surface { prepareHDR(buffer, surface) }
        layer?.contents = surface
        CATransaction.commit()
    }

    private static let hlgSpace = CGColorSpace(name: CGColorSpace.itur_2100_HLG)!.copyPropertyList()

    /// An HDR project's frame (HLG): shown with the screen's extra brightness above white (EDR), as Photos and
    /// QuickTime show HDR, on any Mac that has some. SDR frames are shown as they always were.
    private func prepareHDR(_ buffer: CVPixelBuffer, _ surface: IOSurface) {
        let hlg = (CVBufferCopyAttachment(buffer, kCVImageBufferTransferFunctionKey, nil) as? String)
            == (kCVImageBufferTransferFunction_ITU_R_2100_HLG as String)
        if layer?.wantsExtendedDynamicRangeContent != hlg { layer?.wantsExtendedDynamicRangeContent = hlg }
        guard hlg, let space = Self.hlgSpace else { return }
        // What the frame's values mean, on the surface the layer shows.
        IOSurfaceSetValue(surface, kIOSurfaceColorSpace, space)
    }

    override func layout() {
        super.layout()
        // Restore the paused frame as soon as a resize gives it matching bounds again.
        if let current { show(current) }
    }

    @objc private func step(_ sender: CADisplayLink) {
        if model.engine.isEmpty {
            if current != nil {
                current = nil
                show(nil)
            }
        } else if let buffer = model.engine.pullFrame() {
            current = buffer
            show(buffer)
        }
        model.tick()
    }
}

struct PreviewSurfaceView: NSViewRepresentable {
    let model: EditorModel
    func makeNSView(context: Context) -> PreviewSurface { PreviewSurface(model: model) }
    func updateNSView(_ nsView: PreviewSurface, context: Context) {}
}

private enum ViewerZoom {
    static let range = 1...400
    static let fit = 100

    static func percent(_ value: Double) -> Int {
        Int(clamp(value).rounded())
    }

    static func clamp(_ value: Double) -> Double {
        min(max(Double(range.lowerBound), value), Double(range.upperBound))
    }

    static func width(in viewport: CGSize, aspect: CGFloat, percent: Int) -> CGFloat {
        min(viewport.width, viewport.height * aspect) * (CGFloat(percent) / CGFloat(fit))
    }
}

/// Observes native trackpad magnification over the viewer, including its video surface and editing overlays.
private struct ViewerPinchArea: NSViewRepresentable {
    var onMagnify: (Double) -> Void

    func makeNSView(context: Context) -> Monitor { Monitor() }
    func updateNSView(_ view: Monitor, context: Context) { view.onMagnify = onMagnify }

    final class Monitor: NSView {
        var onMagnify: ((Double) -> Void)?
        nonisolated(unsafe) private var monitor: Any?

        override func hitTest(_ point: NSPoint) -> NSView? { nil }

        override func viewDidMoveToWindow() {
            super.viewDidMoveToWindow()
            if let monitor { NSEvent.removeMonitor(monitor) }
            monitor = nil
            guard window != nil else { return }
            monitor = NSEvent.addLocalMonitorForEvents(matching: .magnify) { [weak self] event in
                MainActor.assumeIsolated {
                    guard let self, let window = self.window, event.window === window, !self.isHiddenOrHasHiddenAncestor,
                          self.bounds.contains(self.convert(event.locationInWindow, from: nil)),
                          let onMagnify = self.onMagnify else { return event }
                    onMagnify(Double(event.magnification))
                    return nil
                }
            }
        }

        deinit {
            if let monitor { NSEvent.removeMonitor(monitor) }
        }
    }
}

struct PreviewView: View {
    @ObservedObject var model: EditorModel
    @ObservedObject var source: SourcePreviewState
    @ObservedObject private var media: MediaStore
    @State private var moveStart: (x: Double, y: Double)?
    @State private var moveEditStart: (x: Bool, y: Bool) = (false, false)
    /// Magnification relative to the fitted picture. Keeping the fractional value retains small trackpad deltas.
    @State private var zoom = Double(ViewerZoom.fit)

    private static let inset: CGFloat = 16

    init(model: EditorModel) {
        self.model = model
        self.source = model.sourcePreview
        self.media = model.media
    }

    private var displayedSource: SourcePreviewState.Current? {
        if var current = source.current {
            if current.asset.kind != .image { return current }
            if let photo = media.still(current.asset.id) {
                current.image = photo
                return current
            }
        }
        if let video = source.selectedVideo { return video }
        guard let id = source.selectedPhotoID, let asset = model.project.asset(id),
              let photo = media.still(id) else { return nil }
        return SourcePreviewState.Current(asset: asset, time: 0, image: photo)
    }

    private var visualSelection: [Clip] {
        model.selection.compactMap { model.project.clip($0) }.filter { $0.kind != .audio }
    }

    /// The one visual clip in the selection, which dragging in the viewer moves.
    private var target: Clip? {
        let clips = visualSelection
        return clips.count == 1 ? clips[0] : nil
    }

    private func setTransform(_ id: UUID, _ body: @escaping (inout ClipTransform) -> Void) {
        model.live(autoCommit: false) { p in
            guard let i = p.index(of: id) else { return }
            var t = p.clips[i].transform ?? ClipTransform()
            body(&t)
            p.clips[i].transform = t.isIdentity ? nil : t
        }
    }

    var body: some View {
        GeometryReader { geo in
            let sourceVideo = source.selectedVideo
            let sourceTimelineHeight = sourceVideo == nil ? 0 : SourceVideoTimeline.height
            let viewport = CGSize(width: max(0, geo.size.width - 2 * Self.inset),
                                  height: max(0, geo.size.height - Self.inset - TransportBar.height - sourceTimelineHeight))
            let aspect = model.project.aspect
            let percent = ViewerZoom.percent(zoom)
            let w = ViewerZoom.width(in: viewport, aspect: aspect, percent: percent)
            let h = w / aspect
            let overflows = w > viewport.width + 0.5 || h > viewport.height + 0.5
            let sourceFrame = displayedSource

            VStack(spacing: 0) {
                ScrollView([.horizontal, .vertical]) {
                    picture(w: w, h: h, sourceFrame: sourceFrame)
                        .background { if !overflows { MagicAnchor(key: "viewer") } }
                        .frame(minWidth: viewport.width, minHeight: viewport.height)
                        .overlay {
                            selectionOutline(pictureSize: CGSize(width: w, height: h), sourceFrame: sourceFrame)
                        }
                }
                .defaultScrollAnchor(.center)
                .scrollIndicators(.visible)
                .scrollDisabled(!overflows)
                .frame(width: viewport.width, height: viewport.height)
                .background { if overflows { MagicAnchor(key: "viewer") } }
                .background {
                    ViewerPinchArea { delta in
                        zoom = ViewerZoom.clamp(zoom * (1 + delta))
                    }
                }
                .padding(.horizontal, Self.inset)
                .padding(.top, Self.inset)

                if let sourceVideo {
                    SourceVideoTimeline(video: sourceVideo) { time, dragging in
                        source.seekSelectedVideo(to: time, media: media, dragging: dragging)
                    }
                    .id(sourceVideo.asset.id)
                    .padding(.horizontal, Self.inset)
                }
                TransportBar(model: model, clock: model.clock, meters: model.meters, zoom: $zoom)
            }
        }
        .background(model.viewerOnly ? Color.black : Theme.bg)
    }

    @ViewBuilder private func selectionOutline(pictureSize: CGSize, sourceFrame: SourcePreviewState.Current?) -> some View {
        let selected = sourceFrame == nil ? visualSelection : []
        let selectedSource = sourceFrame.flatMap { current -> CGSize? in
            guard model.mediaSelection.contains(current.asset.id), let image = current.image else { return nil }
            return CGSize(width: image.width, height: image.height)
        }
        if !model.viewerOnly, !selected.isEmpty || selectedSource != nil {
            ViewerSelectionOutline(project: model.project, clock: model.clock, clips: selected,
                                   sourceSize: selectedSource, pictureSize: pictureSize)
                .allowsHitTesting(false)
                .accessibilityHidden(true)
        }
    }

    @ViewBuilder private func picture(w: CGFloat, h: CGFloat, sourceFrame: SourcePreviewState.Current?) -> some View {
                let clip = target
                ZStack(alignment: .topLeading) {
                    PreviewSurfaceView(model: model)
                        .frame(width: w, height: h)
                    // Nothing on the timeline or in the source viewer: show the import prompt.
                    if model.project.clips.isEmpty, sourceFrame == nil {
                        EmptyViewerPrompt(hasMedia: !model.project.assets.isEmpty) { model.showImportPanel() }
                            .frame(width: w, height: h)
                    }
                    if let s = sourceFrame {
                        SourceFrame(current: s).frame(width: w, height: h)
                    }
                    // The picked clip's mask, to size, move and turn, while it's stopped.
                    if let c = clip, c.isTransformable, let m = c.mask, m.on, !model.isPlaying, sourceFrame == nil {
                        MaskHandles(model: model, clip: c, mask: m, w: w, h: h)
                    }
                }
                .frame(width: w, height: h, alignment: .topLeading)
                .overlay {
                    ZStack {
                        // Draw inside the canvas so the viewport cannot clip the border at Fit.
                        Rectangle().strokeBorder(Color.black.opacity(0.7), lineWidth: 2.5)
                        Rectangle().strokeBorder(Color.white.opacity(0.52), lineWidth: 1)
                    }
                    .allowsHitTesting(false)
                    .accessibilityHidden(true)
                }
                .coordinateSpace(name: "viewer")
                .contentShape(Rectangle())
                .gesture(
                    DragGesture(minimumDistance: 2, coordinateSpace: .named("viewer"))
                        .onChanged { v in
                            guard sourceFrame == nil else { return }
                            // Picked captions: all of them move together, as they share one place.
                            if target == nil, model.captionsFocused || !model.captionSelection.isEmpty, let style = model.project.captions?.style {
                                if moveStart == nil { moveStart = (style.across, style.y) }
                                guard let s = moveStart else { return }
                                let width = Double(model.project.width), height = Double(model.project.height)
                                let nx = (min(1, max(0, s.x + Double(v.translation.width / w))) * width).rounded() / width
                                let ny = (min(0.95, max(0.1, s.y + Double(v.translation.height / h))) * height).rounded() / height
                                model.setCaptionStyle(live: true) {
                                    $0.x = abs(nx - CaptionStyle.restingAcross($0.alignment)) * width < 0.5 ? nil : nx
                                    $0.y = ny
                                }
                                return
                            }
                            guard let c = target else { return }
                            if c.kind == .text {
                                if moveStart == nil { moveStart = (c.text.x, c.text.y) }
                                guard let s = moveStart else { return }
                                let nx = min(1, max(0, s.x + Double(v.translation.width / w)))
                                let ny = min(1, max(0, s.y + Double(v.translation.height / h)))
                                model.live(autoCommit: false) { p in
                                    if let i = p.index(of: c.id) {
                                        p.clips[i].text.x = nx
                                        p.clips[i].text.y = ny
                                    }
                                }
                            } else if c.isTransformable {
                                let tf = c.transform ?? ClipTransform()
                                if moveStart == nil {
                                    let u = model.playhead - c.start
                                    let atStartX = tf.xMove.map { u >= -1e-3 && u <= c.duration + 1e-3 && $0.amount(at: u) <= 0.001 } ?? false
                                    let atStartY = tf.yMove.map { u >= -1e-3 && u <= c.duration + 1e-3 && $0.amount(at: u) <= 0.001 } ?? false
                                    moveEditStart = (atStartX, atStartY)
                                    // Keep the viewer on the current frame while editing the start or target offset.
                                    let sx = atStartX ? (tf.xMove?.from ?? tf.zoomedOffset.x) : tf.zoomedOffset.x
                                    let sy = atStartY ? (tf.yMove?.from ?? tf.zoomedOffset.y) : tf.zoomedOffset.y
                                    moveStart = (sx, sy)
                                }
                                guard let s = moveStart else { return }
                                var nx = s.x + Double(v.translation.width / w)
                                var ny = s.y + Double(v.translation.height / h)
                                // Snap back to centre within a few points.
                                if abs(nx) * Double(w) < 5 { nx = 0 }
                                if abs(ny) * Double(h) < 5 { ny = 0 }
                                // Zoomed in, the picture can't be pulled past the frame's edge.
                                if tf.fills {
                                    let m = (tf.scale - 1) / 2
                                    nx = min(max(nx, -m), m); ny = min(max(ny, -m), m)
                                }
                                let width = Double(model.project.width), height = Double(model.project.height)
                                let rx = (nx * width).rounded() / width
                                let ry = (ny * height).rounded() / height
                                let editStart = moveEditStart
                                setTransform(c.id) {
                                    if editStart.x, $0.xMove != nil { $0.xMove?.from = rx } else { $0.x = rx }
                                    if editStart.y, $0.yMove != nil { $0.yMove?.from = ry } else { $0.y = ry }
                                }
                            }
                        }
                        .onEnded { _ in
                            moveStart = nil
                            moveEditStart = (false, false)
                            model.commitLive()
                        }
                )
    }
}

/// Draws the full selection in the scroll view's content, including the area around the picture.
private struct ViewerSelectionOutline: View {
    let project: Project
    @ObservedObject var clock: Clock
    let clips: [Clip]
    let sourceSize: CGSize?
    let pictureSize: CGSize

    var body: some View {
        let canvas = CGRect(origin: .zero, size: pictureSize)
        let time = Double(clock.frame) / max(project.fps, 1)
        let boxes = sourceSize.map { [AVMakeRect(aspectRatio: $0, insideRect: canvas)] }
            ?? clips.compactMap { bounds(of: $0, at: time, in: canvas) }

        Canvas { context, size in
            let dx = (size.width - pictureSize.width) / 2
            let dy = (size.height - pictureSize.height) / 2
            for region in boxes where !region.isEmpty {
                let inset = min(2.5, region.width / 4, region.height / 4)
                let edge = Path(region.offsetBy(dx: dx, dy: dy).insetBy(dx: inset, dy: inset))
                context.stroke(edge, with: .color(.black.opacity(0.85)), lineWidth: 3.5)
                context.stroke(edge, with: .color(Color(hex: 0x62DDF5)), lineWidth: 1.5)
            }
        }
    }

    @MainActor
    private func bounds(of clip: Clip, at time: Double, in canvas: CGRect) -> CGRect? {
        guard time >= clip.start, time < clip.end, project.track(clip.trackID)?.hidden != true,
              canvas.width > 0, canvas.height > 0 else { return nil }
        if clip.kind == .text {
            let output = CGSize(width: project.width, height: project.height)
            guard output.width > 0, output.height > 0,
                  let bounds = TextRenderer.image(clip.text, renderSize: output)?.extent else { return nil }
            return CGRect(x: bounds.minX / output.width * canvas.width,
                          y: (output.height - bounds.maxY) / output.height * canvas.height,
                          width: bounds.width / output.width * canvas.width,
                          height: bounds.height / output.height * canvas.height)
        }
        let asset = project.asset(clip.assetID)
        let base: CGRect
        if let asset, asset.width > 0, asset.height > 0 {
            base = AVMakeRect(aspectRatio: CGSize(width: asset.width, height: asset.height), insideRect: canvas)
        } else {
            base = canvas
        }
        let transform = clip.transform?.at(time - clip.start)
        let scale = CGFloat(transform?.scale ?? 1)
        let centerX = canvas.midX + CGFloat(transform?.x ?? 0) * canvas.width
        let centerY = canvas.midY + CGFloat(transform?.y ?? 0) * canvas.height
        let width = base.width * scale, height = base.height * scale
        return CGRect(x: centerX - width / 2, y: centerY - height / 2, width: width, height: height)
    }
}

/// A clip's mask in the viewer: its outline, a dot on each edge to size it (from its middle, snapping to a square),
/// and a dot in the middle to move it over the picture. They follow the clip as Transform places it.
private struct MaskHandles: View {
    let model: EditorModel
    let clip: Clip
    let mask: ClipMask
    let w: CGFloat
    let h: CGFloat
    @State private var start: ClipMask?

    /// Where the clip's picture is placed now: its scale, and its offset as a fraction of the frame.
    private var placed: (scale: CGFloat, dx: CGFloat, dy: CGFloat) {
        guard let t = clip.transform?.at(model.playhead - clip.start) else { return (1, 0, 0) }
        return (CGFloat(t.scale), CGFloat(t.x) * w, CGFloat(t.y) * h)
    }

    /// A point on the clip's picture (fractions of the frame) where it shows in the viewer.
    private func view(_ px: Double, _ py: Double) -> CGPoint {
        let p = placed
        return CGPoint(x: w / 2 + (CGFloat(px) * w - w / 2) * p.scale + p.dx,
                       y: h / 2 + (CGFloat(py) * h - h / 2) * p.scale + p.dy)
    }

    /// A point in the mask's own frame (unturned, from its centre, in viewer points at the picture's size) where it shows.
    private func local(_ lx: CGFloat, _ ly: CGFloat) -> CGPoint {
        let a = CGFloat(mask.rotation) * .pi / 180
        let rx = lx * cos(a) - ly * sin(a), ry = lx * sin(a) + ly * cos(a)
        let c = view(mask.x, mask.y), s = placed.scale
        return CGPoint(x: c.x + rx * s, y: c.y + ry * s)
    }

    var body: some View {
        let hw = CGFloat(mask.width) * w / 2, hh = CGFloat(mask.height) * h / 2
        let square = abs(hw - hh) < 0.25
        let corners = [local(-hw, -hh), local(hw, -hh), local(hw, hh), local(-hw, hh)]
        ZStack(alignment: .topLeading) {
            // A perfect square: solid, in the timeline's snapping yellow.
            Path { p in p.addLines(corners); p.closeSubpath() }
                .stroke(square ? snap : Color.white.opacity(0.9), style: StrokeStyle(lineWidth: square ? 1.5 : 1, dash: square ? [] : [4, 3]))
                .allowsHitTesting(false)
            // Sizing: each edge from the middle, the opposite edge moving with it.
            dot(local(hw, 0)) { d in resize(d, dx: 1, dy: 0) }
            dot(local(-hw, 0)) { d in resize(d, dx: -1, dy: 0) }
            dot(local(0, hh)) { d in resize(d, dx: 0, dy: 1) }
            dot(local(0, -hh)) { d in resize(d, dx: 0, dy: -1) }
            // Moving it over the picture.
            dot(local(0, 0), ring: true) { d in
                guard let s = start else { return }
                let k = placed.scale
                set { $0.x = s.x + Double(d.width / k / w); $0.y = s.y + Double(d.height / k / h) }
            }
        }
        .frame(width: w, height: h, alignment: .topLeading)
    }

    /// An edge dragged: the mask grows or shrinks across that way (both edges, from its middle).
    private func resize(_ d: CGSize, dx: CGFloat, dy: CGFloat) {
        guard let s = start else { return }
        let a = CGFloat(s.rotation) * .pi / 180, k = placed.scale
        // The drag in the mask's own (unturned) frame.
        let lx = (d.width * cos(a) + d.height * sin(a)) / k
        let ly = (-d.width * sin(a) + d.height * cos(a)) / k
        // Within 6 points on screen of a square, it's a square (so 100% corners makes a circle).
        set {
            if dx != 0 {
                var nw = min(2, max(0.02, s.width + Double(2 * lx * dx / w)))
                let square = s.height * Double(h / w)
                if abs(nw - square) * Double(w * k) < 6 { nw = square }
                $0.width = nw
            }
            if dy != 0 {
                var nh = min(2, max(0.02, s.height + Double(2 * ly * dy / h)))
                let square = s.width * Double(w / h)
                if abs(nh - square) * Double(h * k) < 6 { nh = square }
                $0.height = nh
            }
        }
    }

    private func set(_ body: @escaping (inout ClipMask) -> Void) {
        model.live(autoCommit: false) { p in
            guard let i = p.index(of: clip.id), var m = p.clips[i].mask else { return }
            body(&m)
            p.clips[i].mask = m
        }
    }

    private let snap = Color(nsColor: Theme.NS.snap)

    private func dot(_ at: CGPoint, ring: Bool = false, drag: @escaping (CGSize) -> Void) -> some View {
        let square = abs(CGFloat(mask.width) * w - CGFloat(mask.height) * h) < 0.5
        return ZStack {
            if ring {
                Circle().stroke(Color.white, lineWidth: 2).frame(width: 11, height: 11)
                    .shadow(color: .black.opacity(0.5), radius: 2)
            } else {
                RoundedRectangle(cornerRadius: 2).fill(square ? snap : Color.white).frame(width: 9, height: 9)
                    .shadow(color: .black.opacity(0.5), radius: 2)
            }
        }
        .frame(width: 22, height: 22)
        .contentShape(Rectangle())
        .position(at)
        .highPriorityGesture(
            DragGesture(minimumDistance: 1, coordinateSpace: .named("viewer"))
                .onChanged { v in
                    if start == nil { start = mask }
                    drag(v.translation)
                }
                .onEnded { _ in
                    start = nil
                    model.commitLive()
                })
    }
}

private struct SourceVideoTimeline: View {
    static let height: CGFloat = 34

    let video: SourcePreviewState.Current
    let seek: (Double, Bool) -> Void
    @ObservedObject private var themes = ThemeStore.shared

    var body: some View {
        let fps = video.frameRate
        let position = Timecode.string(video.time, fps: fps)
        let duration = Timecode.string(video.asset.duration, fps: fps)

        HStack(spacing: 8) {
            Text("Source")
                .font(.system(size: 11, weight: .medium))
                .foregroundStyle(Theme.textDim)
            track
                .accessibilityRepresentation {
                    Slider(value: Binding(get: { video.time }, set: { seek($0, false) }),
                           in: 0...max(1 / fps, video.lastFrameTime))
                        .disabled(video.lastFrameTime == 0)
                        .accessibilityLabel("Source video position")
                        .accessibilityValue("\(position) / \(duration)")
                }
                .help("Move through the selected video")
            Text("\(position) / \(duration)")
                .font(Theme.mono(10, .regular))
                .foregroundStyle(Theme.textDim)
                .lineLimit(1)
                .fixedSize()
                .accessibilityHidden(true)
        }
        .frame(height: Self.height)
    }

    private var track: some View {
        GeometryReader { geo in
            let inset: CGFloat = 5
            let width = max(1, geo.size.width - 2 * inset)
            let last = video.lastFrameTime
            let fraction = last > 0 ? video.time / last : 0
            let cursor = inset + width * fraction

            ZStack(alignment: .leading) {
                Capsule().fill(Theme.control).frame(height: 4)
                Capsule().fill(Theme.textDim).frame(width: cursor, height: 4)
                RoundedRectangle(cornerRadius: 2).fill(Theme.text)
                    .frame(width: 4, height: 14)
                    .position(x: cursor, y: geo.size.height / 2)
            }
            .frame(maxWidth: .infinity, maxHeight: .infinity)
            .contentShape(Rectangle())
            .gesture(
                DragGesture(minimumDistance: 0)
                    .onChanged { seek(last * min(1, max(0, ($0.location.x - inset) / width)), true) }
                    .onEnded { seek(last * min(1, max(0, ($0.location.x - inset) / width)), false) }
            )
            .allowsHitTesting(last > 0)
        }
    }
}

struct TransportBar: View {
    static let height: CGFloat = 76

    @ObservedObject var model: EditorModel
    let clock: Clock
    /// Redraws the times when Show time as changes.
    @ObservedObject private var themes = ThemeStore.shared
    let meters: MeterState
    @Binding var zoom: Double

    var body: some View {
        let fps = model.project.fps
        ZStack {
            HStack(alignment: .center, spacing: 10) {
                HStack(alignment: .firstTextBaseline, spacing: 10) {
                    LiveTimecodeField(clock: clock, fps: fps) { model.seek(to: $0) }
                    Text("/ " + Timecode.string(model.project.duration, fps: fps))
                        .font(Theme.mono(11.5, .regular))
                        .foregroundStyle(Theme.textFaint)
                }
                Spacer()
                IconButton(symbol: "repeat", active: model.loop, size: 28, help: "Loop Playback (L)") { model.loop.toggle() }
                // Output level, left and right.
                HStack(spacing: 2) {
                    LevelMeter(meters: meters, side: .left).frame(width: 4)
                    LevelMeter(meters: meters, side: .right).frame(width: 4)
                }
                .frame(height: 24)
                .padding(.horizontal, 4)
                .help("Output level, left and right")
                ViewerZoomControl(zoom: $zoom)
                IconButton(symbol: model.viewerOnly ? "arrow.down.right.and.arrow.up.left" : "arrow.up.left.and.arrow.down.right",
                           size: 28, help: model.viewerOnly ? "Exit Full Screen (F or Esc)" : "Full Screen Viewer (F)") {
                    model.toggleViewerFullScreen()
                }
            }
            HStack(alignment: .center, spacing: 4) {
                IconButton(symbol: "backward.end.fill", size: 32, help: "Previous Edit (↑ or ⇧←)") { model.jumpToEdit(forward: false) }
                IconButton(symbol: "backward.frame.fill", size: 32, help: "Back One Frame (←)") { model.step(frames: -1) }
                PlayButton(playing: model.isPlaying) { model.togglePlay() }
                    .padding(.horizontal, 10)
                IconButton(symbol: "forward.frame.fill", size: 32, help: "Forward One Frame (→)") { model.step(frames: 1) }
                IconButton(symbol: "forward.end.fill", size: 32, help: "Next Edit (↓ or ⇧→)") { model.jumpToEdit(forward: true) }
            }
        }
        .padding(.horizontal, 16)
        .frame(height: Self.height)
    }
}

private struct ViewerZoomControl: View {
    @Binding var zoom: Double
    @State private var showingControls = false
    @State private var draft = ""
    @FocusState private var editing: Bool

    private var percent: Int { ViewerZoom.percent(zoom) }

    var body: some View {
        Button {
            draft = String(percent)
            showingControls.toggle()
        } label: {
            HStack(spacing: 4) {
                Text("\(percent)%")
                    .font(.system(size: 11.5, weight: .medium))
                Image(systemName: "chevron.down").font(.system(size: 7.5, weight: .bold))
            }
            .foregroundStyle(Theme.textDim)
            .padding(.horizontal, 8)
            .frame(height: 24)
            .background(RoundedRectangle(cornerRadius: 6, style: .continuous).fill(Theme.field))
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .fixedSize()
        .accessibilityLabel("Viewer zoom")
        .accessibilityValue("\(percent) percent")
        .help("Viewer zoom (pinch in the viewer to zoom)")
        .popover(isPresented: $showingControls, arrowEdge: .top) {
            VStack(spacing: 10) {
                HStack(spacing: 6) {
                    Slider(value: $zoom, in: Double(ViewerZoom.range.lowerBound)...Double(ViewerZoom.range.upperBound)) { changing in
                        if changing { editing = false }
                    }
                        .accessibilityLabel("Zoom")
                    TextField("Zoom percentage", text: Binding(get: { draft }, set: { value in
                        draft = value
                        if let number = Int(value.trimmingCharacters(in: .whitespaces)) {
                            zoom = ViewerZoom.clamp(Double(number))
                        }
                    }))
                        .labelsHidden()
                        .multilineTextAlignment(.trailing)
                        .frame(width: 48)
                        .focused($editing)
                        .onSubmit { editing = false }
                    Text("%")
                }
                HStack {
                    Button("Fit") { select(ViewerZoom.fit) }
                    ForEach([25, 50, 200], id: \.self) { preset in
                        Button("\(preset)%") { select(preset) }
                    }
                }
                .controlSize(.small)
            }
            .frame(width: 248)
            .padding(12)
            .onChange(of: percent) { _, value in if !editing { draft = String(value) } }
            .onChange(of: editing) { _, focused in if !focused { draft = String(percent) } }
        }
    }

    private func select(_ percent: Int) {
        zoom = Double(percent)
        draft = String(percent)
        editing = false
    }
}

/// A library item's frame filling the viewer, with its name and source time in the corner.
private struct SourceFrame: View {
    let current: SourcePreviewState.Current
    @ObservedObject private var themes = ThemeStore.shared

    var body: some View {
        let a = current.asset
        let fps = current.frameRate
        ZStack(alignment: .topLeading) {
            // Until its first frame is decoded, the viewer's own picture stays showing underneath
            // rather than going black.
            if let img = current.image {
                Color.black
                Image(decorative: img, scale: 1)
                    .resizable()
                    .aspectRatio(contentMode: .fit)
                    .frame(maxWidth: .infinity, maxHeight: .infinity)
            }
            HStack(spacing: 6) {
                // Trimming a clip's edge: just the time (the clip is the one being dragged).
                if current.note == nil { Text(a.name).font(.system(size: 11.5, weight: .semibold)) }
                if a.kind != .image {
                    Text(Timecode.string(current.time, fps: fps)).font(Theme.mono(11.5, .regular))
                        .foregroundStyle(Color(hex: current.note == nil ? 0x9A9A96 : 0xF2F2F0))
                }
            }
            // On the picture, so light type in every theme.
            .foregroundStyle(Color(hex: 0xF2F2F0))
            .padding(.horizontal, 8)
            .frame(height: 24)
            .background(RoundedRectangle(cornerRadius: 6, style: .continuous).fill(Color.black.opacity(0.65)))
            .padding(10)
        }
        // The whole viewer, label in its top-left corner, also when the picture is drawn underneath by the
        // player (scrub frames) rather than here.
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
        .clipped()
        .allowsHitTesting(false)
    }
}

/// What the viewer shows on an empty timeline: a dashed drop area with a film frame and an arrow.
private struct EmptyViewerPrompt: View {
    let hasMedia: Bool
    let onImport: () -> Void
    @State private var hovering = false

    /// The viewer is black in every theme, so on Light this uses Dark's colours, not Light's dark ones.
    private var p: Palette { Theme.current.isLight ? AppTheme.dark.palette : Theme.p }

    var body: some View {
        let text = Color(hex: p.text), faint = Color(hex: p.textFaint)
        GeometryReader { g in
            VStack(spacing: 16) {
                Canvas { ctx, size in
                    let s = size.width / 74
                    func r(_ x: CGFloat, _ y: CGFloat, _ w: CGFloat, _ h: CGFloat) -> CGRect { CGRect(x: x * s, y: y * s, width: w * s, height: h * s) }
                    var frame = Path(roundedRect: r(1, 9, 58, 40), cornerRadius: 5 * s)
                    for y: CGFloat in [17, 41] { frame.move(to: CGPoint(x: 1 * s, y: y * s)); frame.addLine(to: CGPoint(x: 59 * s, y: y * s)) }
                    for x: CGFloat in [9, 19, 29, 39, 49] {
                        frame.move(to: CGPoint(x: x * s, y: 9 * s)); frame.addLine(to: CGPoint(x: x * s, y: 17 * s))
                        frame.move(to: CGPoint(x: x * s, y: 41 * s)); frame.addLine(to: CGPoint(x: x * s, y: 49 * s))
                    }
                    let style = StrokeStyle(lineWidth: 1.3, lineCap: .round, lineJoin: .round)
                    ctx.stroke(frame, with: .color(faint), style: style)
                    var arrow = Path()
                    arrow.move(to: CGPoint(x: 66 * s, y: 4 * s)); arrow.addLine(to: CGPoint(x: 66 * s, y: 24 * s))
                    arrow.move(to: CGPoint(x: 59 * s, y: 17 * s)); arrow.addLine(to: CGPoint(x: 66 * s, y: 24 * s)); arrow.addLine(to: CGPoint(x: 73 * s, y: 17 * s))
                    ctx.stroke(arrow, with: .color(text), style: style)
                }
                .frame(width: 96, height: 70)
                // Centred when they wrap (a vertical frame is narrow), and kept off the dashed edge.
                Text(hasMedia ? "Drag media from the library to the timeline" : "Drop video, audio or images anywhere")
                    .font(.system(size: 13, weight: .semibold))
                    .foregroundStyle(text)
                    .multilineTextAlignment(.center)
                    .fixedSize(horizontal: false, vertical: true)
                Text(hasMedia ? "or double-click it to add it at the playhead"
                              : "or press ⌘I to import  ·  MP4, MOV, MKV, WebM, WAV, MP3, JPG, PNG")
                    .font(.system(size: 11.5))
                    .foregroundStyle(faint)
                    .multilineTextAlignment(.center)
                    .fixedSize(horizontal: false, vertical: true)
            }
            .padding(.horizontal, 22)
            .frame(width: g.size.width * 0.62, height: g.size.height * 0.58)
            .background(
                RoundedRectangle(cornerRadius: 16, style: .continuous)
                    .strokeBorder(style: StrokeStyle(lineWidth: 1.5, dash: [5, 4]))
                    .foregroundStyle(hovering ? Color(hex: p.ink).opacity(0.3) : Color(hex: p.outline))
            )
            .contentShape(Rectangle())
            .onHover { hovering = $0 }
            .animation(.easeOut(duration: 0.12), value: hovering)
            .onTapGesture { if !hasMedia { onImport() } }
            .frame(width: g.size.width, height: g.size.height)
        }
    }
}

/// Isolates per-frame `Clock` observation so playback only re-evaluates the timecode text, not `PreviewView` or `TransportBar`.
private struct LiveTimecodeField: View {
    @ObservedObject var clock: Clock
    let fps: Double
    let onJump: (Double) -> Void

    var body: some View {
        TimecodeField(time: Double(clock.frame) / fps, fps: fps, onJump: onJump)
    }
}

/// The current time. Click it to type a time to jump to: Return or clicking away goes there, Esc cancels.
private struct TimecodeField: View {
    let time: Double
    let fps: Double
    let onJump: (Double) -> Void
    @ObservedObject private var themes = ThemeStore.shared
    @State private var editing = false
    @State private var text = ""
    @State private var hovering = false
    @FocusState private var focused: Bool

    var body: some View {
        Group {
            if editing {
                TextField("", text: $text)
                    .textFieldStyle(.plain)
                    .focused($focused)
                    .onSubmit(commit)
                    .onExitCommand { editing = false }
                    .onChange(of: focused) { _, isFocused in
                        if !isFocused, editing { commit() }
                    }
            } else {
                Text(Timecode.string(time, fps: fps))
            }
        }
        .font(Theme.mono(20, .medium))
        .kerning(0.4)
        .foregroundStyle(Theme.text)
        .fixedSize()
        .padding(.horizontal, 7)
        .frame(height: 26)
        .background(RoundedRectangle(cornerRadius: 6, style: .continuous).fill(editing || hovering ? Theme.field : .clear))
        .overlay(RoundedRectangle(cornerRadius: 6, style: .continuous).strokeBorder(Theme.text.opacity(editing ? 0.85 : 0)))
        .contentShape(Rectangle())
        .onHover { hovering = $0 }
        .animation(.easeOut(duration: 0.12), value: hovering)
        .onTapGesture {
            guard !editing else { return }
            text = Timecode.string(time, fps: fps)
            editing = true
            focused = true
        }
        .padding(.leading, -7)
        .help("Click to type a time")
    }

    private func commit() {
        if let t = Timecode.parse(text, fps: fps) { onJump(t) }
        editing = false
    }
}

private struct PlayButton: View {
    let playing: Bool
    let action: () -> Void
    @State private var hovering = false

    var body: some View {
        Button(action: action) {
            Image(systemName: playing ? "pause.fill" : "play.fill")
                .font(.system(size: 17, weight: .bold))
                .foregroundStyle(Theme.onText)
                .offset(x: playing ? 0 : 1.5)
                .frame(width: 46, height: 46)
                .background(Circle().fill(hovering ? Theme.ink : Theme.text))
                // A dark ring sets it off from the bar.
                .padding(5)
                .background(Circle().fill(Theme.transport).overlay(Circle().strokeBorder(Theme.ink.opacity(0.05))))
                .scaleEffect(hovering ? 1.05 : 1)
                .animation(.easeOut(duration: 0.12), value: hovering)
                .contentShape(Circle())
        }
        .buttonStyle(.plain)
        .onHover { hovering = $0 }
        .animation(.easeOut(duration: 0.12), value: hovering)
        .help("Play / Pause (Space)")
    }
}
