import SwiftUI

struct Metronome: Codable, Equatable {
    var bpm = 120.0             // quarter notes per minute, as in Logic
    var beats = 4
    var unit = 4
    var subdivision = 1
    var sound = 0
    var polyphonic = true
    var db = -9.0

    static let range = 30.0...300.0
    static let signatures: [(Int, Int)] = [(2, 4), (3, 4), (4, 4), (5, 4), (6, 4), (7, 4), (3, 8), (5, 8), (6, 8), (7, 8), (9, 8), (12, 8)]
    static let subdivisions = [Msg("Osztás nélkül", "No subdivision"), Msg("2 klikk / ütés", "2 clicks per beat"),
                               Msg("Triola", "Triplets"), Msg("4 klikk / ütés", "4 clicks per beat")]
    // Same order as the sounds in fc_metro.c.
    static let sounds = [Msg("Digitális", "Digital"), Msg("Fatömb", "Woodblock"), Msg("Claves", "Claves"), Msg("Kolomp", "Cowbell"),
                         Msg("Rimshot", "Rimshot"), Msg("Cintányér", "Hi-hat"), Msg("Pattanás", "Tick"), Msg("Dob", "Drum")]

    var signature: String { "\(beats)/\(unit)" }
}

struct MetronomeCard: View {
    @ObservedObject var model: Model

    private var m: Metronome { model.settings.metronome ?? Metronome() }

    private func bind<V>(_ path: WritableKeyPath<Metronome, V>) -> Binding<V> {
        Binding(get: { m[keyPath: path] }, set: { v in model.setMetronome { $0[keyPath: path] = v } })
    }

    var body: some View {
        Card(title: model.t("METRONÓM", "METRONOME")) {
            HStack(spacing: 10) {
                let label = model.metronomeOn ? model.t("Metronóm leállítása (⌘K)", "Stop metronome (⌘K)")
                                              : model.t("Metronóm indítása (⌘K)", "Start metronome (⌘K)")
                Button(action: model.toggleMetronome) {
                    Image(systemName: model.metronomeOn ? "stop.fill" : "play.fill")
                        .font(.system(size: 13, weight: .semibold))
                        .foregroundStyle(model.metronomeOn ? Color.black : Color.primary)
                        .frame(width: 32, height: 32)
                        .background(Circle().fill(model.metronomeOn ? Brand.gold : Color.white.opacity(0.1)))
                }
                .buttonStyle(.plain)
                .keyboardShortcut("k")
                .help(label)
                .accessibilityLabel(label)
                TextField("BPM", value: bind(\.bpm), format: .number.precision(.fractionLength(0...1)))
                    .font(.system(size: 15, weight: .semibold).monospacedDigit())
                    .multilineTextAlignment(.trailing)
                    .frame(width: 54)
                Stepper("BPM", value: bind(\.bpm), in: Metronome.range, step: 1).labelsHidden()
                Text("♩ BPM").foregroundStyle(.secondary).fixedSize()
                Slider(value: Binding(get: { m.bpm }, set: { v in model.setMetronome { $0.bpm = v.rounded() } }), in: Metronome.range) {
                    Text("BPM")
                }
                .labelsHidden()
                Button("Tap", action: model.tapTempo)
                    .help(model.t("Kopogd be a tempót", "Tap the tempo"))
            }
            HStack {
                Picker(model.t("Ütem", "Time signature"), selection: Binding(
                    get: { m.signature },
                    set: { s in
                        guard let c = Metronome.signatures.first(where: { "\($0.0)/\($0.1)" == s }) else { return }
                        model.setMetronome { ($0.beats, $0.unit) = c }
                    })) {
                    ForEach(Metronome.signatures.map { "\($0.0)/\($0.1)" }, id: \.self) { Text($0).tag($0) }
                }
                .fixedSize()
                Picker(model.t("Osztás", "Subdivision"), selection: bind(\.subdivision)) {
                    ForEach(0..<4, id: \.self) { Text(Metronome.subdivisions[$0](model.language)).tag($0 + 1) }
                }
                .labelsHidden()
            }
            HStack {
                Picker(model.t("Hang", "Sound"), selection: bind(\.sound)) {
                    ForEach(Metronome.sounds.indices, id: \.self) { Text(Metronome.sounds[$0](model.language)).tag($0) }
                }
                .fixedSize()
                Picker(model.t("Klikk", "Click"), selection: bind(\.polyphonic)) {
                    Text(model.t("Mono", "Mono")).tag(false)
                    Text(model.t("Poli", "Poly")).tag(true)
                }
                .pickerStyle(.segmented)
                .labelsHidden()
                .fixedSize()
                .help(model.t("Mono: egyetlen hangmagasság, az új klikk elvágja az előzőt. Poli: a hangsúly, az ütés és az osztás külön hangmagasságon szól, és átfedhetik egymást.",
                              "Mono: one pitch, and each click cuts off the last. Poly: accent, beat and subdivision have their own pitch and may overlap."))
                GainSlider(label: model.t("Klikk hangereje", "Click volume"), value: m.db, range: -40...6, language: model.language) { v in
                    model.setMetronome { $0.db = v }
                }
            }
        }
        .overlay(alignment: .topTrailing) {
            BeatDots(hub: model.hub, beats: m.beats).frame(width: 170, height: 12).padding(14).accessibilityHidden(true)
        }
    }
}
