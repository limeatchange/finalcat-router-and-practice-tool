import AVFoundation
import AppKit
import CoreAudioKit
import SwiftUI

/// A mono channel or a stereo pair, counted from 0. right == -1 means mono.
struct Channels: Hashable, Codable {
    var left: Int
    var right: Int

    var label: String {
        right < 0 ? "\(left + 1) · mono" : "\(left + 1)–\(right + 1) · stereo"
    }

    static func choices(_ count: Int) -> [Channels] {
        let pairs = stride(from: 0, to: count - 1, by: 2).map { Channels(left: $0, right: $0 + 1) }
        return pairs + (0..<max(count, 0)).map { Channels(left: $0, right: -1) }
    }

    func fits(_ count: Int) -> Bool { max(left, right) < count }
}

/// Remembers a device even while it is unplugged.
struct DeviceRef: Codable, Hashable {
    var uid: String
    var name: String
}

struct PluginRef: Codable, Hashable, Identifiable {
    var type: UInt32
    var subtype: UInt32
    var manufacturer: UInt32
    var name: String
    var maker: String

    var id: String { "\(type)-\(subtype)-\(manufacturer)" }
    var description: AudioComponentDescription {
        AudioComponentDescription(componentType: type, componentSubType: subtype,
                                  componentManufacturer: manufacturer, componentFlags: 0, componentFlagsMask: 0)
    }
    var isHelix: Bool { maker.localizedCaseInsensitiveContains("Line 6") }
}

struct Settings: Codable, Equatable {
    var input: DeviceRef?
    var inputChannels = Channels(left: 0, right: 1)
    var output: DeviceRef?
    var outputChannels = Channels(left: 0, right: 1)
    var buffer: UInt32 = 64
    var inputDB = 0.0
    var outputDB = 0.0
    var plugin: PluginRef?
    var bypass = false
    var autoStart = true
    // Optional: settings written by 1.0 lack these.
    var muted: Bool?
    var showMeter: Bool?
    var meterInput: Bool?
    var language: Language?
    var metronome: Metronome?
}

enum Status: Equatable {
    case off
    case starting
    case loadingPlugin(String)
    case waiting(Msg)
    case running
    case failed(Msg)
}

@MainActor
final class Model: ObservableObject {
    static let buffers: [UInt32] = [16, 32, 64, 128, 256, 512, 1024]

    @Published private(set) var devices: [FCDevice] = []
    @Published private(set) var plugins: [PluginRef] = []
    @Published private(set) var status: Status = .off
    @Published private(set) var latencyMs = 0.0
    @Published private(set) var sampleRate = 0.0
    @Published private(set) var actualBuffer: UInt32 = 0
    @Published private(set) var dropouts: UInt32 = 0
    @Published private(set) var micDenied = false
    @Published private(set) var unit: AUAudioUnit?
    @Published var muted = false {
        didSet {
            engine.setMuted(muted)
            settings.muted = muted
            save()
        }
    }
    @Published private(set) var settings: Settings
    @Published private(set) var enabled = false
    @Published private(set) var language: Language
    @Published private(set) var metronomeOn = false
    let hub: MeterHub

    private let engine: FCEngine
    private var taps: [TimeInterval] = []
    private let queue = DispatchQueue(label: "com.finalcat.router.engine", qos: .userInitiated)
    private let store: UserDefaults
    private var generation = 0
    private var restart: DispatchWorkItem?
    private var loadedPlugin: PluginRef?
    private var failedPlugin: PluginRef?
    private var runningIDs: [AudioDeviceID] = []
    private var timer: Timer?
    private var activity: NSObjectProtocol?
    private var editor: NSWindow?
    private var quitting = false

    init(store: UserDefaults = .standard) {
        self.store = store
        let saved = store.data(forKey: "settings").flatMap { try? JSONDecoder().decode(Settings.self, from: $0) } ?? Settings()
        settings = saved
        language = Language.initial(saved: saved.language, store: store)
        engine = FCEngine()
        hub = MeterHub(engine: engine)
        devices = FCEngine.devices()
        engine.setInputGain(Self.linear(settings.inputDB))
        engine.setOutputGain(Self.linear(settings.outputDB))
        engine.setBypass(settings.bypass)
        engine.setMeterInput(settings.meterInput ?? false)
        muted = settings.muted ?? false
        engine.setMuted(muted)
        settings.language = language
        language.publish(to: store)
        applyMetronome()

        FCEngine.observeDevices(on: .main) { [weak self] in
            MainActor.assumeIsolated { self?.devicesChanged() }
        }
        engine.formatChanged = { [weak self] in
            Task { @MainActor in self?.reconfigure(after: 0.5) }
        }
        NotificationCenter.default.addObserver(forName: AVAudioUnitComponentManager.registrationsChangedNotification,
                                               object: nil, queue: .main) { [weak self] _ in
            MainActor.assumeIsolated { self?.scanPlugins() }
        }
        scanPlugins()
        if settings.autoStart, settings.input != nil, settings.output != nil, !feedbackRisk { setEnabled(true) }
    }

    // MARK: Devices

    var inputs: [FCDevice] { devices.filter { $0.inputs > 0 } }
    var outputs: [FCDevice] { devices.filter { $0.outputs > 0 } }
    var inputDevice: FCDevice? { find(settings.input, in: inputs) }
    var outputDevice: FCDevice? { find(settings.output, in: outputs) }

    /// USB devices without a serial number get a new UID in another port, so the name is the fallback.
    private func find(_ ref: DeviceRef?, in list: [FCDevice]) -> FCDevice? {
        guard let ref else { return nil }
        return list.first { $0.uid == ref.uid } ?? list.first { $0.name == ref.name }
    }

    var feedbackRisk: Bool {
        guard let i = inputDevice, let o = outputDevice else { return false }
        return i.builtIn && o.builtIn
    }

    private func devicesChanged() {
        devices = FCEngine.devices()
        guard enabled else { return }
        let ids = [inputDevice?.deviceID, outputDevice?.deviceID].compactMap { $0 }
        if ids.count < 2 || ids != runningIDs { reconfigure(after: 0.3) }
    }

    // MARK: Choices

    func chooseInput(_ uid: String) {
        guard let d = inputs.first(where: { $0.uid == uid }) else { return }
        change {
            $0.input = DeviceRef(uid: d.uid, name: d.name)
            $0.inputChannels = Channels.choices(d.inputs).first ?? Channels(left: 0, right: -1)
        }
    }

    func chooseOutput(_ uid: String) {
        guard let d = outputs.first(where: { $0.uid == uid }) else { return }
        change {
            $0.output = DeviceRef(uid: d.uid, name: d.name)
            $0.outputChannels = Channels.choices(d.outputs).first ?? Channels(left: 0, right: -1)
        }
    }

    func chooseInputChannels(_ c: Channels) { change { $0.inputChannels = c } }
    func chooseOutputChannels(_ c: Channels) { change { $0.outputChannels = c } }
    func chooseBuffer(_ b: UInt32) { change { $0.buffer = b } }

    func choosePlugin(_ p: PluginRef?) {
        savePluginState()
        failedPlugin = nil
        change { $0.plugin = p }
        if !enabled { syncPlugin {} }
    }

    func setInputDB(_ v: Double) {
        settings.inputDB = v
        engine.setInputGain(Self.linear(v))
        save()
    }

    func setOutputDB(_ v: Double) {
        settings.outputDB = v
        engine.setOutputGain(Self.linear(v))
        save()
    }

    func setBypass(_ v: Bool) {
        settings.bypass = v
        engine.setBypass(v)
        save()
    }

    func setAutoStart(_ v: Bool) {
        settings.autoStart = v
        save()
    }

    func setMeterInput(_ v: Bool) {
        settings.meterInput = v
        engine.setMeterInput(v)
        save()
    }

    func setShowMeter(_ v: Bool) {
        guard !quitting, settings.showMeter != v else { return }
        settings.showMeter = v
        save()
    }

    func resetMeter(_ what: Int) {
        engine.resetMeter(UInt32(what))
        // While stopped the audio thread cannot apply it, so the display is cleared here.
        if status != .running { hub.clear() }
    }

    // MARK: Language

    func t(_ hu: String, _ en: String) -> String { language == .hu ? hu : en }

    func setLanguage(_ l: Language) {
        language = l
        settings.language = l
        l.publish(to: store)
        save()
    }

    private func waitingFor(_ d: DeviceRef) -> Msg { Msg("Várakozás: \(d.name)", "Waiting for \(d.name)") }

    // MARK: Metronome

    func toggleMetronome() {
        metronomeOn.toggle()
        engine.setMetronomeRunning(metronomeOn)
        // The click needs the audio engine; never open a built-in mic onto built-in speakers for it.
        if metronomeOn, !enabled, !feedbackRisk { setEnabled(true) }
    }

    func setMetronome(_ edit: (inout Metronome) -> Void) {
        var m = settings.metronome ?? Metronome()
        edit(&m)
        m.bpm = min(max(m.bpm, Metronome.range.lowerBound), Metronome.range.upperBound)
        guard m != settings.metronome else { return }
        settings.metronome = m
        applyMetronome()
        save()
    }

    /// Averages up to the last five taps; a pause of two seconds starts over.
    func tapTempo() {
        let now = ProcessInfo.processInfo.systemUptime
        if let last = taps.last, now - last > 2 { taps = [] }
        taps = Array((taps + [now]).suffix(5))
        guard taps.count > 1 else { return }
        let beat = (now - taps[0]) / Double(taps.count - 1)
        setMetronome { $0.bpm = (60 / beat * 4 / Double($0.unit)).rounded() }
    }

    private func applyMetronome() {
        let m = settings.metronome ?? Metronome()
        engine.setMetronomeBPM(Float(m.bpm), beats: UInt32(m.beats), unit: UInt32(m.unit), subdivision: UInt32(m.subdivision),
                               sound: UInt32(m.sound), polyphonic: m.polyphonic, gain: m.db <= -40 ? 0 : Self.linear(m.db))
    }

    private func change(_ edit: (inout Settings) -> Void) {
        var next = settings
        edit(&next)
        guard next != settings else { return }
        settings = next
        save()
        if enabled { reconfigure(after: 0.05) }
    }

    private func save() {
        if let d = try? JSONEncoder().encode(settings) { store.set(d, forKey: "settings") }
    }

    private static func linear(_ db: Double) -> Float { db <= -60 ? 0 : Float(pow(10, db / 20)) }

    // MARK: Engine

    func toggle() { setEnabled(!enabled) }

    func setEnabled(_ on: Bool) {
        guard on else {
            enabled = false
            if metronomeOn { toggleMetronome() }
            halt(.off)
            return
        }
        AVCaptureDevice.requestAccess(for: .audio) { ok in
            Task { @MainActor in
                self.micDenied = !ok
                guard ok else {
                    self.enabled = false
                    self.status = .failed(Msg("A macOS nem engedi az audio bemenetet.", "macOS does not allow audio input."))
                    return
                }
                self.enabled = true
                self.reconfigure(after: 0)
            }
        }
        if status == .off { status = .starting }
    }

    private func halt(_ next: Status) {
        restart?.cancel()
        generation += 1
        status = next
        runningIDs = []
        stopTimer()
        nonisolated(unsafe) let engine = engine
        queue.async { engine.stop() }
    }

    private func reconfigure(after delay: Double) {
        restart?.cancel()
        let work = DispatchWorkItem { [weak self] in
            MainActor.assumeIsolated { self?.startNow() }
        }
        restart = work
        DispatchQueue.main.asyncAfter(deadline: .now() + delay, execute: work)
    }

    private func startNow() {
        guard enabled else { return }
        guard settings.input != nil else { return halt(.waiting(Msg("Válassz bemenetet.", "Choose an input."))) }
        guard settings.output != nil else { return halt(.waiting(Msg("Válassz kimenetet.", "Choose an output."))) }
        guard let input = inputDevice else { return halt(.waiting(waitingFor(settings.input!))) }
        guard let output = outputDevice else { return halt(.waiting(waitingFor(settings.output!))) }

        if !settings.inputChannels.fits(input.inputs) {
            settings.inputChannels = Channels.choices(input.inputs)[0]
            save()
        }
        if !settings.outputChannels.fits(output.outputs) {
            settings.outputChannels = Channels.choices(output.outputs)[0]
            save()
        }
        if loadedPlugin != settings.plugin, failedPlugin != settings.plugin || settings.plugin == nil {
            halt(settings.plugin.map { .loadingPlugin($0.name) } ?? .starting)
            syncPlugin { [weak self] in self?.startNow() }
            return
        }

        generation += 1
        let mine = generation
        status = .starting
        runningIDs = [input.deviceID, output.deviceID]
        let s = settings
        nonisolated(unsafe) let unit = unit, engine = engine
        let inUID = input.uid, outUID = output.uid
        queue.async {
            var message: String?
            do {
                try engine.start(withInput: inUID, left: s.inputChannels.left, right: s.inputChannels.right,
                                 output: outUID, left: s.outputChannels.left, right: s.outputChannels.right,
                                 bufferFrames: s.buffer, audioUnit: unit)
            } catch { message = error.localizedDescription }
            let rate = engine.sampleRate, frames = engine.bufferFrames, latency = engine.latencyMs
            Task { @MainActor in
                guard self.generation == mine else { return }
                if let message {
                    self.status = .failed(Msg(engine: message))
                    self.stopTimer()
                    return
                }
                self.sampleRate = rate
                self.actualBuffer = frames
                self.latencyMs = latency
                self.status = .running
                self.startTimer()
            }
        }
    }

    private func startTimer() {
        if activity == nil {
            activity = ProcessInfo.processInfo.beginActivity(
                options: [.userInitiated, .latencyCritical, .idleSystemSleepDisabled], reason: "Live audio")
        }
        hub.start()
        guard timer == nil else { return }
        timer = Timer.scheduledTimer(withTimeInterval: 0.5, repeats: true) { [weak self] _ in
            MainActor.assumeIsolated {
                guard let self else { return }
                let n = self.engine.overloads()
                if n != self.dropouts { self.dropouts = n }
            }
        }
    }

    private func stopTimer() {
        timer?.invalidate()
        timer = nil
        hub.stop()
        if let a = activity { ProcessInfo.processInfo.endActivity(a) }
        activity = nil
    }

    // MARK: Plug-ins

    func scanPlugins() {
        DispatchQueue.global(qos: .utility).async {
            let found = AVAudioUnitComponentManager.shared().components(passingTest: { c, _ in
                let t = c.audioComponentDescription.componentType
                return t == kAudioUnitType_Effect || t == kAudioUnitType_MusicEffect
            }).map { c -> PluginRef in
                let d = c.audioComponentDescription
                return PluginRef(type: d.componentType, subtype: d.componentSubType,
                                 manufacturer: d.componentManufacturer, name: c.name, maker: c.manufacturerName)
            }
            var seen = Set<String>()
            let list = found.filter { seen.insert($0.id).inserted }.sorted {
                ($0.isHelix ? 0 : 1, $0.maker.lowercased(), $0.name.lowercased())
                    < ($1.isHelix ? 0 : 1, $1.maker.lowercased(), $1.name.lowercased())
            }
            Task { @MainActor in self.plugins = list }
        }
    }

    /// Makes the loaded unit match the chosen one, then calls `done` on the main actor.
    private func syncPlugin(_ done: @escaping @MainActor () -> Void) {
        editor?.close()
        editor = nil
        unit = nil
        loadedPlugin = nil
        guard let want = settings.plugin else { return done() }
        Task { @MainActor in
            var loaded = try? await AUAudioUnit.instantiate(with: want.description, options: .loadOutOfProcess)
            if loaded == nil { loaded = try? await AUAudioUnit.instantiate(with: want.description, options: []) }
            guard self.settings.plugin == want else { return }   // another choice was made meanwhile
            if let loaded {
                if let d = try? Data(contentsOf: self.stateURL(want)),
                   let state = try? PropertyListSerialization.propertyList(from: d, format: nil) as? [String: Any] {
                    loaded.fullState = state
                }
                self.unit = loaded
                self.loadedPlugin = want
            } else {
                self.failedPlugin = want
            }
            done()
        }
    }

    var pluginFailed: Bool { failedPlugin != nil && failedPlugin == settings.plugin }

    private func stateURL(_ p: PluginRef) -> URL {
        let dir = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0]
            .appendingPathComponent("Finalcat Router", isDirectory: true)
        try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        return dir.appendingPathComponent("\(p.id).plist")
    }

    func savePluginState() {
        guard let p = loadedPlugin, let state = unit?.fullState,
              let d = try? PropertyListSerialization.data(fromPropertyList: state, format: .binary, options: 0) else { return }
        try? d.write(to: stateURL(p), options: .atomic)
    }

    func openEditor() {
        if let e = editor { return e.makeKeyAndOrderFront(nil) }
        guard let current = self.unit, let p = loadedPlugin else { return }
        nonisolated(unsafe) let unit = current
        unit.requestViewController { vc in
            DispatchQueue.main.async {
                MainActor.assumeIsolated {
                    guard self.unit === unit, self.editor == nil else { return }
                    let content: NSViewController
                    if let vc { content = vc } else {
                        let generic = AUGenericViewController()
                        generic.auAudioUnit = unit
                        content = generic
                    }
                    let size = content.preferredContentSize.width > 0 ? content.preferredContentSize : content.view.frame.size
                    let w = NSWindow(contentViewController: content)
                    w.title = p.name
                    w.isReleasedWhenClosed = false
                    w.appearance = NSAppearance(named: .darkAqua)
                    if size.width > 50, size.height > 50 { w.setContentSize(size) }
                    w.center()
                    w.makeKeyAndOrderFront(nil)
                    self.editor = w
                }
            }
        }
    }

    /// Every change is saved at once; this also catches the plug-in's own knobs and flushes to disk.
    func shutDown() {
        quitting = true
        save()
        store.synchronize()
        savePluginState()
        generation += 1
        enabled = false
        let engine = engine
        queue.sync { engine.stop() }
    }
}
