import AppKit

/// Coordinates are relative to the top left of the *usable* display, in points.
/// A different combination of displays gets its own last placement.
struct WindowPlacement: Codable {
    let display: String
    let x, y, width, height: CGFloat
    let maximized: Bool

    init(display: String, frame: NSRect, area: NSRect) {
        self.display = display
        x = frame.minX - area.minX
        y = area.maxY - frame.maxY
        width = frame.width
        height = frame.height
        maximized = abs(x) <= 2 && abs(y) <= 2 &&
            abs(area.width - width) <= 2 && abs(area.height - height) <= 2
    }

    func fitted(to area: NSRect, minimum: NSSize) -> NSRect {
        if maximized { return area }
        let w = min(area.width, max(minimum.width, width))
        let h = min(area.height, max(minimum.height, height))
        return NSRect(x: area.minX + min(max(0, x), area.width - w),
                      y: area.maxY - min(max(0, y), area.height - h) - h,
                      width: w, height: h)
    }
}

@MainActor
final class WindowLayout: NSObject {
    private weak var window: NSWindow?
    private let defaults: UserDefaults
    private var configuration = ""
    private var changingScreens = false
    private var inFullScreen = false
    private var applying = false

    init(defaults: UserDefaults = .standard) { self.defaults = defaults }

    private static func id(_ screen: NSScreen) -> String {
        if let number = screen.deviceDescription[NSDeviceDescriptionKey("NSScreenNumber")] as? NSNumber,
           let uuid = CGDisplayCreateUUIDFromDisplayID(number.uint32Value)?.takeRetainedValue() {
            return CFUUIDCreateString(nil, uuid) as String
        }
        return screen.localizedName
    }

    private var key: String {
        "editor.window.v1." + NSScreen.screens.map(Self.id).sorted().joined(separator: ".")
    }

    func start() {
        let center = NotificationCenter.default
        center.addObserver(self, selector: #selector(becameMain), name: NSWindow.didBecomeMainNotification, object: nil)
        center.addObserver(self, selector: #selector(displaysChanged), name: NSApplication.didChangeScreenParametersNotification, object: nil)
        DispatchQueue.main.async { [weak self] in
            for w in NSApp.windows { self?.attach(w) }
        }
    }

    @objc private func becameMain(_ note: Notification) {
        if let w = note.object as? NSWindow { attach(w) }
    }

    func attach(_ w: NSWindow) {
        guard w !== window, w.identifier?.rawValue.hasPrefix("main") == true else { return }
        window = w
        inFullScreen = w.styleMask.contains(.fullScreen)
        configuration = key
        restore(initial: true)
        let center = NotificationCenter.default
        for name in [NSWindow.didMoveNotification, NSWindow.didResizeNotification] {
            center.addObserver(self, selector: #selector(moved), name: name, object: w)
        }
        center.addObserver(self, selector: #selector(closed), name: NSWindow.willCloseNotification, object: w)
        center.addObserver(self, selector: #selector(enteringFullScreen), name: NSWindow.willEnterFullScreenNotification, object: w)
        center.addObserver(self, selector: #selector(leftFullScreen), name: NSWindow.didExitFullScreenNotification, object: w)
    }

    @objc private func closed(_ note: Notification) {
        guard let w = window else { return }
        save()
        NotificationCenter.default.removeObserver(self, name: nil, object: w)
        window = nil
    }

    @objc private func enteringFullScreen() { inFullScreen = true }
    @objc private func leftFullScreen() {
        inFullScreen = false
        if changingScreens { displaysChanged() }
    }

    @objc private func moved() {
        guard !applying, !changingScreens, !inFullScreen, !ViewerScreen.active else { return }
        NSObject.cancelPreviousPerformRequests(withTarget: self, selector: #selector(save), object: nil)
        perform(#selector(save), with: nil, afterDelay: 0.2)
    }

    @objc func save() {
        guard let w = window, !changingScreens, !inFullScreen, !ViewerScreen.active,
              !w.isMiniaturized, !w.styleMask.contains(.fullScreen), configuration == key,
              let screen = w.screen, !w.frame.isEmpty else { return }
        let placement = WindowPlacement(display: Self.id(screen), frame: w.frame, area: screen.visibleFrame)
        if let data = try? JSONEncoder().encode(placement) {
            defaults.set(data, forKey: configuration)
            defaults.set(data, forKey: "editor.window.last")
        }
    }

    @objc private func displaysChanged() {
        guard window != nil else { return }
        changingScreens = true
        NSObject.cancelPreviousPerformRequests(withTarget: self, selector: #selector(settled), object: nil)
        perform(#selector(settled), with: nil, afterDelay: 0.4)
    }

    @objc private func settled() {
        guard !inFullScreen, !ViewerScreen.active else { return }
        changingScreens = false
        configuration = key
        restore(initial: false)
    }

    func viewerExited() {
        if changingScreens { displaysChanged() }
    }

    private func restore(initial: Bool) {
        guard let w = window, !inFullScreen, !ViewerScreen.active,
              let current = w.screen ?? NSScreen.main else { return }
        applying = true
        defer { applying = false }
        let data = defaults.data(forKey: configuration) ?? defaults.data(forKey: "editor.window.last")
        let frame: NSRect
        if let data, let saved = try? JSONDecoder().decode(WindowPlacement.self, from: data) {
            let screen = NSScreen.screens.first { Self.id($0) == saved.display } ?? NSScreen.screens.first ?? current
            frame = saved.fitted(to: screen.visibleFrame, minimum: w.minSize)
        } else if initial && !defaults.bool(forKey: "filledScreenOnFirstLaunch") {
            frame = current.visibleFrame
        } else {
            frame = WindowPlacement(display: "", frame: w.frame, area: current.visibleFrame)
                .fitted(to: current.visibleFrame, minimum: w.minSize)
        }
        if frame != w.frame { w.setFrame(frame, display: true, animate: false) }
        defaults.set(true, forKey: "filledScreenOnFirstLaunch")
        save()
    }
}
