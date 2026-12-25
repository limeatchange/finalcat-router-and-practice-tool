import SwiftUI

struct SettingsView: View {
    @ObservedObject var model: Model

    var body: some View {
        Form {
            Picker(model.t("Nyelv", "Language"), selection: Binding(get: { model.language }, set: model.setLanguage)) {
                ForEach(Language.allCases, id: \.self) { Text($0.name).tag($0) }
            }
            Toggle(model.t("Audio indítása megnyitáskor", "Start audio on launch"),
                   isOn: Binding(get: { model.settings.autoStart }, set: model.setAutoStart))
        }
        .formStyle(.grouped)
        .scrollDisabled(true)
        .frame(width: 380, height: 130)
        .tint(Brand.gold)
        .preferredColorScheme(.dark)
        .navigationTitle(model.t("Beállítások", "Settings"))
    }
}

struct AboutView: View {
    @ObservedObject var model: Model

    private var version: String {
        Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? "?"
    }

    var body: some View {
        VStack(spacing: 10) {
            Brand.logo.resizable().interpolation(.high).scaledToFit().frame(width: 128, height: 128).accessibilityHidden(true)
            Brand.wordmark.resizable().interpolation(.high).scaledToFit().frame(height: 34).accessibilityLabel("Finalcat")
            Text("Router").font(.title3.weight(.medium))
            Text(model.t("Verzió: ", "Version ") + version).monospacedDigit().foregroundStyle(.secondary).textSelection(.enabled)
            VStack(spacing: 4) {
                Link(destination: URL(string: "https://finalcat.sk")!) { Text(verbatim: "finalcat.sk") }
                Link(destination: URL(string: "mailto:hello@finalcat.sk")!) { Text(verbatim: "hello@finalcat.sk") }
            }
            .foregroundStyle(Brand.gold)
            .padding(.top, 4)
            Text(model.t("A hangosságmérés az ITU-R BS.1770-4\nés az EBU R 128 szerint működik.",
                         "Loudness is measured to\nITU-R BS.1770-4 and EBU R 128."))
                .font(.caption).foregroundStyle(.secondary).multilineTextAlignment(.center).padding(.top, 6)
        }
        .padding(.horizontal, 36)
        .padding(.top, 14)
        .padding(.bottom, 26)
        .background(Brand.background.ignoresSafeArea())
        .preferredColorScheme(.dark)
        .navigationTitle(model.t("Névjegy", "About"))
    }
}
