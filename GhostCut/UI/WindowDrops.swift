import AppKit
import SwiftUI

/// Over the whole window: files dragged in from another app are caught here (over the timeline, the drag is handed to
/// the timeline, which places them where they're dropped), so the drop can tell macOS how to finish: their pictures vanish as they're let go and the files are
/// in Media at once, rather than macOS's fade where they were let go. Every click, scroll and hover passes through to what's below,
/// and so do drags that start in GhostCut.
struct WindowDropCatcher: NSViewRepresentable {
    let model: EditorModel

    func makeNSView(context: Context) -> Catcher {
        let v = Catcher()
        v.model = model
        // Files, and files another app promises (Photos, Mail).
        // Files, and files another app promises (Photos, Mail); and GhostCut's own clips from Media, but only over the
        // track headers, where they're handed to the timeline.
        v.registerForDraggedTypes([.fileURL, .string] + NSFilePromiseReceiver.readableDraggedTypes.map { NSPasteboard.PasteboardType($0) })
        return v
    }

    func updateNSView(_ v: Catcher, context: Context) { v.model = model }

    final class Catcher: NSView {
        weak var model: EditorModel?

        override func hitTest(_ point: NSPoint) -> NSView? {
            if let e = NSApp.currentEvent, e.type == .leftMouseDown {
                MainActor.assumeIsolated { model?.clearInternalDrag() }
                return nil
            }
            // Only while a drag is over the window: the mouse button is down, and the event isn't a click or scroll.
            guard NSEvent.pressedMouseButtons & 1 != 0 else { return nil }
            if let e = NSApp.currentEvent,
               [.leftMouseDown, .leftMouseUp, .rightMouseDown, .rightMouseUp, .otherMouseDown, .otherMouseUp, .scrollWheel].contains(e.type) {
                return nil
            }
            let inWindow = superview?.convert(point, to: nil) ?? point
            let dragPB = NSPasteboard(name: .drag)
            let pbString = dragPB.string(forType: .string)
            let pbIsGhostCut = pbString?.hasPrefix("ghostcut:") == true
            let pbTypes = dragPB.types ?? []
            let pbHasExternal = !pbIsGhostCut && (pbTypes.contains(.fileURL)
                || !(dragPB.readObjects(forClasses: [NSFilePromiseReceiver.self], options: nil) ?? []).isEmpty)
            if pbHasExternal {
                MainActor.assumeIsolated { model?.clearInternalDrag() }
            }
            let internalPayload: String? = pbHasExternal ? nil : MainActor.assumeIsolated { () -> String? in
                if pbIsGhostCut, let pbString { return pbString }
                guard let m = model else { return nil }
                if let bid = m.draggedBinID { return "ghostcut:bin:" + bid.uuidString }
                if !m.draggedAssetIDs.isEmpty { return "ghostcut:" + m.draggedAssetIDs.map(\.uuidString).joined(separator: ",") }
                if case .asset(let id) = m.dragPayload { return "ghostcut:" + id.uuidString }
                return nil
            }
            let overHeaders = MainActor.assumeIsolated {
                model?.dragPayload != nil && TimelineCanvas.current.map { $0.window == window && $0.headersInWindow.contains(inWindow) } == true
            }
            let overMediaFolder = MainActor.assumeIsolated { () -> Bool in
                guard let payload = internalPayload,
                      let hit = model?.mediaDropTarget(at: inWindow, in: window) else { return false }
                return model?.canAcceptMediaDrop(payload: payload, target: hit.target) == true
            }
            if overHeaders || overMediaFolder {
                return self
            }
            if internalPayload != nil { return nil }
            if let e = NSApp.currentEvent, e.window != nil,
               [.leftMouseDragged, .otherMouseDragged].contains(e.type) { return nil }
            return super.hitTest(point) == nil ? nil : self
        }

        private func fileURLs(_ info: NSDraggingInfo) -> [URL] {
            info.draggingPasteboard.readObjects(forClasses: [NSURL.self], options: [.urlReadingFileURLsOnly: true]) as? [URL] ?? []
        }

        /// Files another app will write when asked (Photos, whose library can't be read directly).
        private func promises(_ info: NSDraggingInfo) -> [NSFilePromiseReceiver] {
            info.draggingPasteboard.readObjects(forClasses: [NSFilePromiseReceiver.self], options: nil) as? [NSFilePromiseReceiver] ?? []
        }

        private func accepts(_ info: NSDraggingInfo) -> Bool { !fileURLs(info).isEmpty || !promises(info).isEmpty }

        private func internalPayload(from info: NSDraggingInfo) -> String? {
            if let s = info.draggingPasteboard.string(forType: .string), s.hasPrefix("ghostcut:") {
                return s
            }
            guard !accepts(info) else { return nil }
            return MainActor.assumeIsolated {
                guard let m = model else { return nil }
                if let bid = m.draggedBinID { return "ghostcut:bin:" + bid.uuidString }
                if !m.draggedAssetIDs.isEmpty { return "ghostcut:" + m.draggedAssetIDs.map(\.uuidString).joined(separator: ",") }
                if case .asset(let id) = m.dragPayload { return "ghostcut:" + id.uuidString }
                return nil
            }
        }

        // MARK: Over a Media folder: move items/subfolders into it (or import Finder files straight into it)

        /// SwiftUI `.onDrag` may advertise `.copy` or `.generic` rather than `.move`; pick a compatible operation so AppKit accepts the drop.
        private func preferredMoveOperation(for info: NSDraggingInfo) -> NSDragOperation {
            let allowed = info.draggingSourceOperationMask
            if allowed.contains(.move) { return .move }
            if allowed.contains(.generic) { return .generic }
            if allowed.contains(.copy) { return .copy }
            return allowed.isEmpty ? .copy : allowed
        }

        private func routeFolder(_ info: NSDraggingInfo) -> NSDragOperation? {
            let p = info.draggingLocation
            let hit = MainActor.assumeIsolated { model?.mediaDropTarget(at: p, in: window) }
            guard let hit else {
                MainActor.assumeIsolated { if model?.mediaDropHoverKey != nil { model?.mediaDropHoverKey = nil } }
                return nil
            }
            if let payload = internalPayload(from: info) {
                let ok = MainActor.assumeIsolated { model?.canAcceptMediaDrop(payload: payload, target: hit.target) == true }
                MainActor.assumeIsolated {
                    model?.importDropHover = false
                    model?.mediaDropHoverKey = ok ? hit.key : nil
                }
                if ok {
                    if onTimeline {
                        onTimeline = false
                        MainActor.assumeIsolated { TimelineCanvas.current?.draggingExited(info) }
                    }
                    return preferredMoveOperation(for: info)
                }
                return nil
            }
            if hit.key != "__back__", hit.target != nil, !fileURLs(info).isEmpty {
                if onTimeline {
                    onTimeline = false
                    MainActor.assumeIsolated { TimelineCanvas.current?.draggingExited(info) }
                }
                MainActor.assumeIsolated {
                    model?.importDropHover = false
                    model?.mediaDropHoverKey = hit.key
                }
                return .copy
            }
            MainActor.assumeIsolated { if model?.mediaDropHoverKey != nil { model?.mediaDropHoverKey = nil } }
            return nil
        }

        // MARK: Over the timeline: the drag is the timeline's

        /// Whether the drag is being handed to the timeline right now.
        private var onTimeline = false

        /// The timeline, when the drag is over it: it places what's dropped where it's dropped, as before.
        private func timeline(under info: NSDraggingInfo) -> TimelineCanvas? {
            MainActor.assumeIsolated {
                guard let t = TimelineCanvas.current, t.window == window else { return nil }
                // The timeline itself, or its track headers (a drop there lands at the start of that row).
                let p = info.draggingLocation
                return t.convert(t.bounds, to: nil).contains(p) || t.headersInWindow.contains(p) ? t : nil
            }
        }

        /// Hands the drag to the timeline (or takes it back) as it moves on or off it; returns what the timeline says.
        private func route(_ info: NSDraggingInfo) -> NSDragOperation? {
            let t = timeline(under: info)
            if let t {
                MainActor.assumeIsolated { model?.importDropHover = false }
                if !onTimeline {
                    onTimeline = true
                    return t.draggingEntered(info)
                }
                return t.draggingUpdated(info)
            }
            if onTimeline {
                onTimeline = false
                MainActor.assumeIsolated { TimelineCanvas.current?.draggingExited(info) }
            }
            return nil
        }

        override func draggingEntered(_ sender: NSDraggingInfo) -> NSDragOperation {
            onTimeline = false
            if let op = routeFolder(sender) { return op }
            if let op = route(sender) { return op }
            guard accepts(sender) else { return [] }
            MainActor.assumeIsolated { model?.importDropHover = true }
            return .copy
        }

        override func draggingUpdated(_ sender: NSDraggingInfo) -> NSDragOperation {
            if let op = routeFolder(sender) { return op }
            if let op = route(sender) { return op }
            guard accepts(sender) else { return [] }
            MainActor.assumeIsolated { model?.importDropHover = true }
            return .copy
        }

        override func draggingExited(_ sender: NSDraggingInfo?) {
            if onTimeline {
                onTimeline = false
                MainActor.assumeIsolated { TimelineCanvas.current?.draggingExited(sender) }
            }
            MainActor.assumeIsolated {
                model?.importDropHover = false
                model?.mediaDropHoverKey = nil
            }
        }

        override func prepareForDragOperation(_ sender: NSDraggingInfo) -> Bool {
            if routeFolder(sender) != nil { return true }
            if let t = timeline(under: sender) { return t.prepareForDragOperation(sender) }
            return accepts(sender)
        }

        override func performDragOperation(_ sender: NSDraggingInfo) -> Bool {
            // Dropped onto a virtual folder (or Back header) in Media: move items/folder or import directly into it.
            let p = sender.draggingLocation
            if let hit = MainActor.assumeIsolated({ model?.mediaDropTarget(at: p, in: window) }) {
                if let payload = internalPayload(from: sender),
                   MainActor.assumeIsolated({ model?.canAcceptMediaDrop(payload: payload, target: hit.target) == true }) {
                    let done = MainActor.assumeIsolated { model?.performMediaDrop(payload: payload, target: hit.target) == true }
                    if done { return true }
                }
                if hit.key != "__back__", let target = hit.target, let binID = MediaBin.id(from: target) {
                    let urls = fileURLs(sender)
                    if !urls.isEmpty {
                        sender.animatesToDestination = true
                        sender.enumerateDraggingItems(options: [], for: self, classes: [NSURL.self], searchOptions: [:]) { item, _, _ in
                            item.imageComponentsProvider = { [] }
                        }
                        MainActor.assumeIsolated {
                            model?.mediaDropHoverKey = nil
                            model?.importDropHover = false
                            model?.importFiles(urls, intoBin: binID)
                        }
                        return true
                    }
                }
            }
            MainActor.assumeIsolated { model?.mediaDropHoverKey = nil }
            // Dropped on the timeline: placed there, where it was dropped.
            if let t = timeline(under: sender) {
                onTimeline = false
                MainActor.assumeIsolated { model?.importDropHover = false }
                let done = t.performDragOperation(sender)
                t.concludeDragOperation(sender)
                return done
            }
            // A promise wins: Photos puts a ready-made preview picture of a video on the drag as a file, and the video
            // itself only as a promise. Finder never promises, so its files are taken as they are.
            let promised = promises(sender)
            let urls = promised.isEmpty ? fileURLs(sender) : []
            guard !urls.isEmpty || !promised.isEmpty else { return false }
            // No drop animation: the dragged pictures vanish the moment they're let go (they're in Media at once).
            sender.animatesToDestination = true
            sender.enumerateDraggingItems(options: [], for: self, classes: [NSURL.self, NSFilePromiseReceiver.self], searchOptions: [:]) { item, _, _ in
                item.imageComponentsProvider = { [] }
            }
            // Imported at once: the pictures jump straight into Media (the import keeps the main thread busy through
            // the animation, which reads as an instant hand-off, and was preferred over waiting for a glide).
            MainActor.assumeIsolated {
                model?.importDropHover = false
                if !promised.isEmpty { model?.importPromised(promised) } else { model?.handleOpen(urls) }
            }
            return true
        }

        override func concludeDragOperation(_ sender: NSDraggingInfo?) {
            onTimeline = false
            MainActor.assumeIsolated {
                model?.importDropHover = false
                model?.clearInternalDrag()
            }
        }
    }
}
