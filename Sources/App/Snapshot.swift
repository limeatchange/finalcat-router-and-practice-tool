import AppKit
import SwiftUI

/// Draws the windows without opening the audio, and checks that the meters keep moving while the main thread is busy.
@MainActor
enum Snapshot {
    static func run(_ folder: URL) {
        _ = NSApplication.shared
        NSApp.setActivationPolicy(.accessory)
        let suite = "com.finalcat.router.snapshot"
        let store = UserDefaults(suiteName: suite)!
        store.removePersistentDomain(forName: suite)
        defer { store.removePersistentDomain(forName: suite) }
        let model = Model(store: store)

        var f = MeterFrame()
        f.levels = [0.3, 0.22, 0.6, 0.97]
        f.now = FCReadings(momentary: -17.2, momentaryMax: -12.1, shortTerm: -19.4, integrated: -21.3, lra: 6.4, vu: (-18, -21),
                           ppm: (-9, -12.5), ppmMax: (-3, -4.2), truePeak: (-6.1, -8), truePeakMax: (-1.2, 0.8))
        f.held = f.now
        f.held.momentary = -14
        f.held.vu = (-15, -17)
        f.held.ppm = (-6, -8)
        f.beat = 0
        for l in Language.allCases {
            model.setLanguage(l)
            save(ContentView(model: model), nil, model, f, folder, "main-\(l.rawValue)")
            save(MeterView(model: model), CGSize(width: 560, height: 520), model, f, folder, "meter-\(l.rawValue)")
            save(SettingsView(model: model), nil, model, f, folder, "settings-\(l.rawValue)")
            save(AboutView(model: model), nil, model, f, folder, "about-\(l.rawValue)")
        }

        model.hub.start()
        Thread.sleep(forTimeInterval: 0.2)
        let before = model.hub.countTicks()
        Thread.sleep(forTimeInterval: 1)        // the main thread is blocked on purpose
        print("meter updates in 1 s with the main thread blocked: \(model.hub.countTicks() - before)")
        model.hub.stop()
    }

    private static func save<V: View>(_ view: V, _ size: CGSize?, _ model: Model, _ frame: MeterFrame, _ folder: URL, _ name: String) {
        let host = NSHostingView(rootView: view)
        let window = NSWindow(contentRect: CGRect(origin: CGPoint(x: -5000, y: -5000), size: size ?? host.fittingSize),
                              styleMask: [.borderless], backing: .buffered, defer: false)
        window.isReleasedWhenClosed = false
        window.appearance = NSAppearance(named: .darkAqua)
        window.contentView = host
        window.orderFrontRegardless()
        RunLoop.current.run(until: Date().addingTimeInterval(0.3))
        model.hub.display(frame)
        RunLoop.current.run(until: Date().addingTimeInterval(0.3))
        host.layoutSubtreeIfNeeded()
        if let rep = host.bitmapImageRepForCachingDisplay(in: host.bounds) {
            host.cacheDisplay(in: host.bounds, to: rep)
            try? rep.representation(using: .png, properties: [:])?.write(to: folder.appendingPathComponent("\(name).png"))
        }
        window.close()
    }
}
