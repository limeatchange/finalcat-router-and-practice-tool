import AppKit

let appID = "com.finalcat.router"
let fm = FileManager.default

/// The language the app was set to, otherwise the system's.
let hungarian = (UserDefaults(suiteName: appID)?.string(forKey: "language") ?? Locale.preferredLanguages.first ?? "").hasPrefix("hu")
func t(_ hu: String, _ en: String) -> String { hungarian ? hu : en }

let beside = Bundle.main.bundleURL.deletingLastPathComponent()
let folder = fm.fileExists(atPath: beside.appendingPathComponent("Finalcat Router.app").path)
    ? beside : URL(fileURLWithPath: "/Applications/Finalcat Router")
/// Only these two bundles are ever deleted; the folder goes only when nothing else is left in it.
let bundles = ["Finalcat Router.app", "Uninstall Finalcat Router.app"].map(folder.appendingPathComponent)

func run(_ tool: String, _ args: [String]) {
    let p = Process()
    p.executableURL = URL(fileURLWithPath: tool)
    p.arguments = args
    p.standardOutput = FileHandle.nullDevice
    p.standardError = FileHandle.nullDevice
    try? p.run()
    p.waitUntilExit()
}

func quote(_ s: String) -> String { "'" + s.replacingOccurrences(of: "'", with: "'\\''") + "'" }

func quitRouter() -> Bool {
    let running = { NSRunningApplication.runningApplications(withBundleIdentifier: appID) }
    running().forEach { $0.terminate() }
    for _ in 0..<50 where !running().isEmpty { RunLoop.current.run(until: Date().addingTimeInterval(0.1)) }
    return running().isEmpty
}

/// Returns nil on success, otherwise the message to show.
func removeProgram() -> String? {
    let targets = bundles.map(\.path).filter { fm.fileExists(atPath: $0) }
    let empties = folder.lastPathComponent == "Finalcat Router" ? "; /bin/rmdir \(quote(folder.path)) 2>/dev/null" : ""
    let command = "/bin/rm -rf " + targets.map(quote).joined(separator: " ") + empties
        + "; /bin/rm -rf '/Library/Application Support/Finalcat Router'"
        + "; /usr/sbin/pkgutil --forget \(appID).pkg >/dev/null 2>&1; true"
    let literal = command.replacingOccurrences(of: "\\", with: "\\\\").replacingOccurrences(of: "\"", with: "\\\"")
    var info: NSDictionary?
    NSAppleScript(source: "do shell script \"\(literal)\" with administrator privileges")?.executeAndReturnError(&info)
    if let info {
        if info[NSAppleScript.errorNumber] as? Int == -128 { return t("Megszakítva. Semmi nem lett eltávolítva.", "Cancelled. Nothing was removed.") }
        return info[NSAppleScript.errorMessage] as? String ?? t("Ismeretlen hiba.", "Unknown error.")
    }
    let left = targets.filter { fm.fileExists(atPath: $0) }
    return left.isEmpty ? nil : t("Nem törölhető: ", "Could not delete: ") + left.joined(separator: ", ")
}

func removeUserData() {
    let lib = fm.homeDirectoryForCurrentUser.appendingPathComponent("Library")
    run("/usr/bin/defaults", ["delete", appID])
    for path in ["Application Support/Finalcat Router", "Preferences/\(appID).plist", "Caches/\(appID)",
                 "HTTPStorages/\(appID)", "Saved Application State/\(appID).savedState"] {
        try? fm.removeItem(at: lib.appendingPathComponent(path))
    }
    run("/usr/bin/tccutil", ["reset", "Microphone", appID])
}

func alert(_ title: String, _ text: String, buttons: [String] = ["OK"], accessory: NSView? = nil) -> Int {
    let a = NSAlert()
    a.messageText = title
    a.informativeText = text
    a.accessoryView = accessory
    buttons.forEach { a.addButton(withTitle: $0) }
    NSApp.activate(ignoringOtherApps: true)
    return a.runModal().rawValue - NSApplication.ModalResponse.alertFirstButtonReturn.rawValue
}

let app = NSApplication.shared
app.setActivationPolicy(.regular)
app.appearance = NSAppearance(named: .darkAqua)

let wipe = NSButton(checkboxWithTitle: t("Mentett beállítások törlése is", "Also delete saved settings"), target: nil, action: nil)
wipe.state = .on
wipe.sizeToFit()

if !bundles.contains(where: { fm.fileExists(atPath: $0.path) }) {
    _ = alert(t("A Finalcat Router nincs telepítve.", "Finalcat Router is not installed."), t("Nincs mit eltávolítani.", "There is nothing to remove."))
    exit(0)
}
if alert(t("Eltávolítod a Finalcat Routert?", "Remove Finalcat Router?"), t("Törlés innen: \(folder.path)", "Deletes from: \(folder.path)"),
         buttons: [t("Eltávolítás", "Remove"), t("Mégse", "Cancel")], accessory: wipe) != 0 { exit(0) }

if !quitRouter() {
    _ = alert(t("A Finalcat Router még fut.", "Finalcat Router is still running."), t("Lépj ki belőle, majd indítsd újra az eltávolítót.", "Quit it, then open the uninstaller again."))
    exit(1)
}
if let problem = removeProgram() {
    _ = alert(t("Az eltávolítás nem sikerült.", "Removal failed."), problem)
    exit(1)
}
if wipe.state == .on { removeUserData() }
_ = alert(t("A Finalcat Router eltávolítva.", "Finalcat Router has been removed."), wipe.state == .on ? t("A beállítások is törlődtek.", "The settings were deleted too.") : t("A beállítások megmaradtak.", "The settings were kept."))
exit(0)
