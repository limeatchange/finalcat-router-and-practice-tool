import SwiftUI

enum Brand {
    static let gold = Color(red: 0.784, green: 0.635, blue: 0.396)
    static let orange = Color(red: 1.0, green: 0.416, blue: 0.227)
    static let background = Color(red: 0.075, green: 0.075, blue: 0.082)
    static let card = Color.white.opacity(0.055)
    static let line = Color.white.opacity(0.09)

    // Loaded once: the views redraw far more often than these change.
    static let logo = image("logo")
    static let wordmark = image("wordmark")

    private static func image(_ name: String) -> Image {
        Bundle.main.url(forResource: name, withExtension: "png").flatMap(NSImage.init(contentsOf:)).map(Image.init(nsImage:))
            ?? Image(systemName: "pawprint.fill")
    }
}

struct ContentView: View {
    @ObservedObject var model: Model
    @Environment(\.openWindow) private var openWindow

    var body: some View {
        VStack(spacing: 14) {
            header
            if model.micDenied { micWarning }
            if model.feedbackRisk { feedbackWarning }
            inputCard
            pluginCard
            outputCard
            MetronomeCard(model: model)
            footer
        }
        .padding(.horizontal, 20)
        .padding(.top, 8)
        .padding(.bottom, 16)
        .frame(width: 460)
        .fixedSize(horizontal: false, vertical: true)
        .background(Brand.background.ignoresSafeArea())
        .tint(Brand.gold)
        .preferredColorScheme(.dark)
        .onAppear { if model.settings.showMeter == true { openWindow(id: "meter") } }
    }

    private var header: some View {
        HStack(spacing: 12) {
            Brand.logo.resizable().interpolation(.high).scaledToFit().frame(width: 58, height: 58)
                .accessibilityHidden(true)
            VStack(alignment: .leading, spacing: 3) {
                Brand.wordmark.resizable().interpolation(.high).scaledToFit().frame(height: 22)
                    .accessibilityLabel("Finalcat")
                Text("Router").font(.system(size: 13, weight: .medium)).foregroundStyle(.secondary)
            }
            Spacer()
            headerButton("gearshape", model.t("Beállítások (⌘,)", "Settings (⌘,)")) { openWindow(id: "settings") }
            headerButton("info.circle", model.t("Névjegy", "About")) { openWindow(id: "about") }
            headerButton("chart.bar.fill", model.t("Jelszintmérő (⌘L)", "Level meter (⌘L)")) { openWindow(id: "meter") }
            Button(action: model.toggle) {
                Image(systemName: "power")
                    .font(.system(size: 19, weight: .semibold))
                    .foregroundStyle(model.enabled ? Color.black : Color.primary)
                    .frame(width: 46, height: 46)
                    .background(Circle().fill(model.enabled ? Brand.gold : Color.white.opacity(0.1)))
            }
            .buttonStyle(.plain)
            .keyboardShortcut(.space, modifiers: .control)
            .help(model.t("Be- és kikapcsolás (⌃Szóköz)", "Turn on or off (⌃Space)"))
            .accessibilityLabel(model.enabled ? model.t("Kikapcsolás", "Turn off") : model.t("Bekapcsolás", "Turn on"))
        }
    }

    private func headerButton(_ icon: String, _ label: String, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Image(systemName: icon).font(.system(size: 16)).foregroundStyle(.secondary).frame(width: 30, height: 30)
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .help(label)
        .accessibilityLabel(label)
    }

    private var micWarning: some View {
        Notice(icon: "mic.slash.fill", text: model.t("Engedélyezd a mikrofon-hozzáférést. A macOS minden audio bemenetet így hív, az USB-s gitárerősítőt is.", "Allow microphone access. macOS uses that name for every audio input, including a USB guitar amp.")) {
            Button(model.t("Megnyitás", "Open")) {
                NSWorkspace.shared.open(URL(string: "x-apple.systempreferences:com.apple.preference.security?Privacy_Microphone")!)
            }
        }
    }

    private var feedbackWarning: some View {
        Notice(icon: "speaker.wave.3.fill", text: model.t("A beépített mikrofon és hangszóró együtt begerjedhet.", "The built-in microphone and speakers can feed back.")) { EmptyView() }
    }

    private var inputCard: some View {
        Card(title: "INPUT") {
            DevicePicker(model: model, label: model.t("Bemeneti eszköz", "Input device"), devices: model.inputs, chosen: model.inputDevice,
                         saved: model.settings.input, choose: model.chooseInput)
            HStack {
                ChannelPicker(count: model.inputDevice?.inputs ?? 0, value: model.settings.inputChannels,
                              choose: model.chooseInputChannels)
                GainSlider(label: model.t("Bemeneti szint", "Input level"), value: model.settings.inputDB, range: -24...24, language: model.language, set: model.setInputDB)
            }
            LiveBars(hub: model.hub) { MiniRenderer(first: 0) }.frame(height: 11).accessibilityHidden(true)
        }
    }

    private var outputCard: some View {
        Card(title: "OUTPUT") {
            DevicePicker(model: model, label: model.t("Kimeneti eszköz", "Output device"), devices: model.outputs, chosen: model.outputDevice,
                         saved: model.settings.output, choose: model.chooseOutput)
            HStack {
                ChannelPicker(count: model.outputDevice?.outputs ?? 0, value: model.settings.outputChannels,
                              choose: model.chooseOutputChannels)
                GainSlider(label: model.t("Kimeneti szint", "Output level"), value: model.settings.outputDB, range: -60...12, language: model.language, set: model.setOutputDB)
                Button { model.muted.toggle() } label: {
                    Image(systemName: model.muted ? "speaker.slash.fill" : "speaker.wave.2.fill")
                        .foregroundStyle(model.muted ? Brand.orange : .secondary)
                        .frame(width: 22, height: 22)
                }
                .buttonStyle(.plain)
                .keyboardShortcut(".", modifiers: .command)
                .help(model.t("Némítás (⌘.)", "Mute (⌘.)"))
                .accessibilityLabel(model.muted ? model.t("Némítás ki", "Unmute") : model.t("Némítás", "Mute"))
            }
            LiveBars(hub: model.hub) { MiniRenderer(first: 2) }.frame(height: 11).accessibilityHidden(true)
        }
    }

    private var pluginCard: some View {
        Card(title: "PLUGIN") {
            HStack {
                Picker("Plugin", selection: Binding(get: { model.settings.plugin?.id ?? "" },
                                                    set: { id in model.choosePlugin(model.plugins.first { $0.id == id }) })) {
                    Text(model.t("Nincs, közvetlen jel", "None, direct signal")).tag("")
                    if let p = model.settings.plugin, !model.plugins.contains(where: { $0.id == p.id }) {
                        Text(p.name).tag(p.id)
                    }
                    ForEach(makers, id: \.self) { maker in
                        Section(maker) {
                            ForEach(model.plugins.filter { $0.maker == maker }) { Text($0.name).tag($0.id) }
                        }
                    }
                }
                .labelsHidden()
                if model.settings.plugin != nil {
                    Button(model.t("Szerkesztő", "Editor"), action: model.openEditor).disabled(model.unit == nil)
                    Toggle("Bypass", isOn: Binding(get: { model.settings.bypass }, set: model.setBypass))
                        .toggleStyle(.button)
                }
            }
            if model.pluginFailed {
                Text(model.t("A plugin nem tölthető be. A jel közvetlenül megy tovább.", "The plug-in could not be loaded. The signal passes through directly."))
                    .font(.caption).foregroundStyle(Brand.orange)
            }
        }
    }

    private var makers: [String] {
        var seen = Set<String>()
        return model.plugins.map(\.maker).filter { seen.insert($0).inserted }
    }

    private var footer: some View {
        VStack(spacing: 10) {
            HStack {
                Picker("Buffer", selection: Binding(get: { model.settings.buffer }, set: model.chooseBuffer)) {
                    ForEach(Model.buffers, id: \.self) { Text("\($0) " + model.t("minta", "samples")).tag($0) }
                }
                .fixedSize()
                Spacer()
                Toggle(model.t("Indítás megnyitáskor", "Start on launch"), isOn: Binding(get: { model.settings.autoStart }, set: model.setAutoStart))
                    .toggleStyle(.checkbox)
            }
            .font(.callout)
            HStack(alignment: .firstTextBaseline, spacing: 7) {
                Circle().fill(statusColor).frame(width: 7, height: 7)
                Text(statusText).fixedSize(horizontal: false, vertical: true)
                Spacer()
                if model.status == .running {
                    Text(details).monospacedDigit().foregroundStyle(.secondary)
                }
            }
            .font(.callout)
        }
    }

    private var details: String {
        var s = String(format: "≈ %.1f ms · %g kHz", model.latencyMs, model.sampleRate / 1000)
        if model.actualBuffer != model.settings.buffer { s += " · \(model.actualBuffer) " + model.t("minta", "samples") }
        if model.dropouts > 0 { s += " · \(model.dropouts) " + model.t("kihagyás", "dropouts") }
        return s
    }

    private var statusText: String {
        switch model.status {
        case .off: return model.t("Kikapcsolva", "Off")
        case .starting: return model.t("Indítás…", "Starting…")
        case .loadingPlugin(let n): return model.t("\(n) betöltése…", "Loading \(n)…")
        case .waiting(let s), .failed(let s): return s(model.language)
        case .running: return model.muted ? model.t("Némítva", "Muted") : model.t("Szól", "Live")
        }
    }

    private var statusColor: Color {
        switch model.status {
        case .running: return model.muted ? Brand.orange : .green
        case .failed: return .red
        case .off: return .gray
        default: return Brand.gold
        }
    }
}

struct Card<Content: View>: View {
    let title: String
    @ViewBuilder let content: Content

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            Text(title).font(.system(size: 11, weight: .bold)).foregroundStyle(Brand.gold)
            content
        }
        .padding(14)
        .frame(maxWidth: .infinity, alignment: .leading)
        .background(RoundedRectangle(cornerRadius: 12, style: .continuous).fill(Brand.card))
        .overlay(RoundedRectangle(cornerRadius: 12, style: .continuous).strokeBorder(Brand.line))
    }
}

private struct Notice<Action: View>: View {
    let icon: String
    let text: String
    @ViewBuilder let action: Action

    var body: some View {
        HStack(spacing: 10) {
            Image(systemName: icon).foregroundStyle(Brand.orange)
            Text(text).font(.callout).fixedSize(horizontal: false, vertical: true)
            Spacer(minLength: 0)
            action
        }
        .padding(12)
        .background(RoundedRectangle(cornerRadius: 10, style: .continuous).fill(Brand.orange.opacity(0.14)))
    }
}

private struct DevicePicker: View {
    let model: Model
    let label: String
    let devices: [FCDevice]
    let chosen: FCDevice?
    let saved: DeviceRef?
    let choose: (String) -> Void

    var body: some View {
        Picker(label, selection: Binding(get: { chosen?.uid ?? saved?.uid ?? "" }, set: choose)) {
            if saved == nil { Text(model.t("Válassz eszközt", "Choose a device")).tag("") }
            if let saved, chosen == nil { Text(saved.name + model.t(" (nincs csatlakoztatva)", " (not connected)")).tag(saved.uid) }
            ForEach(devices, id: \.uid) { Text($0.name).tag($0.uid) }
        }
        .labelsHidden()
        .controlSize(.large)
    }
}

private struct ChannelPicker: View {
    let count: Int
    let value: Channels
    let choose: (Channels) -> Void

    var body: some View {
        Picker("Ch", selection: Binding(get: { value }, set: choose)) {
            let list = Channels.choices(count)
            if !list.contains(value) { Text(value.label).tag(value) }
            ForEach(list, id: \.self) { Text($0.label).tag($0) }
        }
        .labelsHidden()
        .frame(width: 140)
        .disabled(count == 0)
    }
}

struct GainSlider: View {
    let label: String
    let value: Double
    let range: ClosedRange<Double>
    let language: Language
    let set: (Double) -> Void

    var body: some View {
        Slider(value: Binding(get: { value }, set: { set(abs($0) < 0.75 ? 0 : $0) }), in: range) { Text(label) }
            .labelsHidden()
        Text(value <= min(range.lowerBound, -40) ? "−∞ dB" : String(format: "%+.1f dB", value))
            .font(.callout).monospacedDigit().foregroundStyle(.secondary)
            .frame(width: 62, alignment: .trailing)
            .onTapGesture(count: 2) { set(0) }
            .help(language == .hu ? "Dupla kattintás: 0 dB" : "Double-click: 0 dB")
    }
}
