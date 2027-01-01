// swiftc GhostCut/App/WindowLayout.swift scripts/test-window-layout.swift -o /tmp/test-window-layout && /tmp/test-window-layout
import AppKit

@MainActor enum ViewerScreen { static var active = false }

@main
struct TestWindowLayout {
    @MainActor static func main() {
        let suite = "GhostCut.WindowTest." + UUID().uuidString
        let prefs = UserDefaults(suiteName: suite)!
        defer { prefs.removePersistentDomain(forName: suite) }
        let above = NSRect(x: -100, y: 1107, width: 1920, height: 1055)
        let below = NSRect(x: 0, y: 0, width: 1710, height: 1068)
        let rect = NSRect(x: 221, y: 1152, width: 1454, height: 942)
        let position = WindowPlacement(display: "external", frame: rect, area: above)
        precondition(position.fitted(to: above, minimum: .zero) == rect)
        precondition(position.fitted(to: below, minimum: .zero) == NSRect(x: 256, y: 58, width: 1454, height: 942))
        precondition(WindowPlacement(display: "primary", frame: below, area: below).fitted(to: above, minimum: .zero) == above)
        print("PASS relative placement, visible bounds and maximized frame")

        _ = NSApplication.shared
        let screen = NSScreen.screens.last!
        let area = screen.visibleFrame
        func window() -> NSWindow {
            let w = NSWindow(contentRect: NSRect(x: 10, y: 20, width: 630, height: 380),
                             styleMask: [.titled, .resizable], backing: .buffered, defer: false)
            w.isReleasedWhenClosed = false
            w.identifier = NSUserInterfaceItemIdentifier("main")
            return w
        }
        let first = window()
        let layout = WindowLayout(defaults: prefs)
        layout.start()
        NotificationCenter.default.post(name: NSWindow.didBecomeMainNotification, object: first)
        let target = area.insetBy(dx: 100, dy: 80)
        first.setFrame(target, display: false)
        RunLoop.main.run(until: Date(timeIntervalSinceNow: 0.32))
        let record = try! JSONDecoder().decode(WindowPlacement.self, from: prefs.data(forKey: "editor.window.last")!)
        precondition(record.fitted(to: area, minimum: .zero) == target)
        first.close()
        let second = window()
        layout.attach(second)
        precondition(second.frame == target, "restored \(second.frame) vs expected \(target)")
        // The OS can move the window during a display change before the screens settle.
        NotificationCenter.default.post(name: NSApplication.didChangeScreenParametersNotification, object: NSApp)
        second.setFrame(area, display: false)
        RunLoop.main.run(until: Date(timeIntervalSinceNow: 0.6))
        precondition(second.frame == target)
        print("PASS display change with transient resize")
        ViewerScreen.active = true
        second.setFrame(area, display: false)
        layout.save()
        second.close()
        ViewerScreen.active = false
        let third = window()
        WindowLayout(defaults: prefs).attach(third)
        precondition(third.frame == target)
        third.close()
        print("PASS closing, opening, new instance and full-screen viewer isolation")
    }
}
