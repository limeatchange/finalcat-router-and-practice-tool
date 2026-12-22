import SwiftUI

struct MeterView: View {
    @ObservedObject var model: Model

    var body: some View {
        VStack(spacing: 14) {
            HStack {
                Picker(model.t("Mért jel", "Measured signal"),
                       selection: Binding(get: { model.settings.meterInput ?? false }, set: model.setMeterInput)) {
                    Text("Input").tag(true)
                    Text("Output").tag(false)
                }
                .pickerStyle(.segmented)
                .fixedSize()
                Spacer()
                Button(model.t("Nullázás", "Reset all")) { model.resetMeter(FC_RESET_LOUDNESS | FC_RESET_LRA | FC_RESET_PEAKS) }
            }
            bars("BS.1770 Momentary") {
                BarsRenderer(scale: .loudness, unit: "LUFS",
                             rows: [MeterRow(value: { $0.now.momentary }, hold: { $0.held.momentary }, mark: { $0.now.momentaryMax })],
                             readout: { ($0.now.momentary, MeterColor.gold) })
            }
            bars(model.t("BS.1770 Short Term és Integrated", "BS.1770 Short Term and Integrated"), reset: FC_RESET_LOUDNESS) {
                BarsRenderer(scale: .loudness, unit: "LUFS",
                             rows: [MeterRow(value: { $0.now.shortTerm }, mark: { $0.now.integrated })],
                             readout: { ($0.now.integrated, MeterColor.cyan) })
            }
            bars("VU") {
                BarsRenderer(scale: .level, unit: "dBFS",
                             rows: [MeterRow(label: "L", value: { $0.now.vu.0 }, hold: { $0.held.vu.0 }),
                                    MeterRow(label: "R", value: { $0.now.vu.1 }, hold: { $0.held.vu.1 })],
                             readout: { (max($0.now.vu.0, $0.now.vu.1), MeterColor.gold) })
            }
            bars("PPM", reset: FC_RESET_PEAKS) {
                BarsRenderer(scale: .level, unit: "dBFS",
                             rows: [MeterRow(label: "L", value: { $0.now.ppm.0 }, hold: { $0.held.ppm.0 }, mark: { $0.now.ppmMax.0 }),
                                    MeterRow(label: "R", value: { $0.now.ppm.1 }, hold: { $0.held.ppm.1 }, mark: { $0.now.ppmMax.1 })],
                             readout: { (max($0.now.ppm.0, $0.now.ppm.1), MeterColor.gold) })
            }
            bars("True Peak", reset: FC_RESET_PEAKS) {
                BarsRenderer(scale: .truePeak, unit: "dBTP",
                             rows: [MeterRow(label: "L", value: { $0.now.truePeak.0 }, mark: { $0.now.truePeakMax.0 }),
                                    MeterRow(label: "R", value: { $0.now.truePeak.1 }, mark: { $0.now.truePeakMax.1 })],
                             readout: {
                                 let top = max($0.now.truePeakMax.0, $0.now.truePeakMax.1)
                                 return (top, top > 0 ? MeterColor.red : MeterColor.cyan)
                             })
            }
            bars("LRA", reset: FC_RESET_LRA, height: BarsRenderer.header) {
                BarsRenderer(scale: nil, unit: "LU", rows: [], readout: { ($0.now.lra, MeterColor.gold) })
            }
            if model.status != .running {
                Text(model.t("Az audio ki van kapcsolva", "Audio is off")).font(.callout).foregroundStyle(.secondary)
            }
        }
        .padding(18)
        .frame(minWidth: 480, maxWidth: .infinity, maxHeight: .infinity, alignment: .top)
        .background(Brand.background.ignoresSafeArea())
        .tint(Brand.gold)
        .preferredColorScheme(.dark)
        .navigationTitle(model.t("Jelszintmérő", "Level Meter"))
        .onAppear { model.setShowMeter(true) }
        .onDisappear { model.setShowMeter(false) }
    }

    private func bars(_ title: String, reset: Int? = nil, height: CGFloat? = nil, _ make: @escaping () -> BarsRenderer) -> some View {
        ZStack(alignment: .topLeading) {
            LiveBars(hub: model.hub, make: make)
                .frame(height: height ?? make().height)
                .accessibilityHidden(true)
            HStack(spacing: 6) {
                Text(title).font(.system(size: 11, weight: .bold))
                if let reset {
                    let label = model.t("Nullázás", "Reset")
                    Button { model.resetMeter(reset) } label: {
                        Image(systemName: "arrow.counterclockwise").font(.system(size: 11, weight: .semibold))
                    }
                    .buttonStyle(.plain)
                    .foregroundStyle(.secondary)
                    .help(label)
                    .accessibilityLabel("\(title): \(label)")
                }
            }
            .frame(height: BarsRenderer.header)
        }
    }
}
