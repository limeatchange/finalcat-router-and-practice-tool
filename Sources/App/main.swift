import AppKit
import SwiftUI

// `--devices` prints what CoreAudio sees and exits; it needs no permission.
if CommandLine.arguments.contains("--devices") {
    for d in FCEngine.devices() {
        print("\(d.name)\tin=\(d.inputs)\tout=\(d.outputs)\t\(Int(d.sampleRate)) Hz\t\(d.uid)")
    }
    exit(0)
}

// `--snapshot <folder>` draws every window to PNG in both languages with throwaway settings, for checking the layout.
if let i = CommandLine.arguments.firstIndex(of: "--snapshot"), i + 1 < CommandLine.arguments.count {
    let folder = URL(fileURLWithPath: CommandLine.arguments[i + 1])
    MainActor.assumeIsolated { Snapshot.run(folder) }
    exit(0)
}

@MainActor
final class AppDelegate: NSObject, NSApplicationDelegate {
    let model = Model()

    func applicationDidFinishLaunching(_ n: Notification) { NSWindow.allowsAutomaticWindowTabbing = false }
    func applicationDidResignActive(_ n: Notification) { model.savePluginState() }
    func applicationWillTerminate(_ n: Notification) { model.shutDown() }
    func applicationShouldTerminateAfterLastWindowClosed(_ a: NSApplication) -> Bool { true }
}

struct RouterApp: App {
    @NSApplicationDelegateAdaptor(AppDelegate.self) private var delegate

    var body: some Scene {
        Window("Finalcat Router", id: "main") { ContentView(model: delegate.model) }
            .windowStyle(.hiddenTitleBar)
            .windowResizability(.contentSize)
            .commands { RouterCommands(model: delegate.model) }
        Window("Finalcat Router Meter", id: "meter") { MeterView(model: delegate.model) }
            .windowResizability(.contentMinSize)
            .defaultSize(width: 560, height: 520)
        Window("Finalcat Router Settings", id: "settings") { SettingsView(model: delegate.model) }
            .windowResizability(.contentSize)
        Window("Finalcat Router", id: "about") { AboutView(model: delegate.model) }
            .windowStyle(.hiddenTitleBar)
            .windowResizability(.contentSize)
    }
}

struct RouterCommands: Commands {
    @ObservedObject var model: Model
    @Environment(\.openWindow) private var openWindow

    var body: some Commands {
        CommandGroup(replacing: .appInfo) {
            Button(model.t("A Finalcat Router névjegye", "About Finalcat Router")) { openWindow(id: "about") }
            Divider()
            Button(model.t("Finalcat Router eltávolítása…", "Uninstall Finalcat Router…")) { openUninstaller() }
        }
        CommandGroup(replacing: .appSettings) {
            Button(model.t("Beállítások…", "Settings…")) { openWindow(id: "settings") }.keyboardShortcut(",")
        }
        CommandGroup(before: .windowList) {
            Button(model.t("Jelszintmérő", "Level Meter")) { openWindow(id: "meter") }.keyboardShortcut("l")
        }
    }

    private func openUninstaller() {
        let url = Bundle.main.bundleURL.deletingLastPathComponent().appendingPathComponent("Uninstall Finalcat Router.app")
        NSWorkspace.shared.openApplication(at: url, configuration: .init()) { _, error in
            guard error != nil else { return }
            DispatchQueue.main.async {
                let a = NSAlert()
                a.messageText = model.t("Az eltávolító nem található.", "The uninstaller was not found.")
                a.informativeText = model.t("A telepítőcsomag az Uninstall Finalcat Router alkalmazást az app mellé teszi.",
                                          "The installer puts Uninstall Finalcat Router next to the app.")
                a.runModal()
            }
        }
    }
}

RouterApp.main()
