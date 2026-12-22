import Foundation

enum Language: String, Codable, CaseIterable {
    case hu, en
    var name: String { self == .hu ? "Magyar" : "English" }

    static var system: Language {
        // The global domain, because the app's own AppleLanguages follows the setting below.
        let list = UserDefaults.standard.persistentDomain(forName: UserDefaults.globalDomain)?["AppleLanguages"] as? [String]
        return list?.first?.hasPrefix("hu") == true ? .hu : .en
    }

    /// The setting, unless the installer has run since with a new choice.
    static func initial(saved: Language?, store: UserDefaults) -> Language {
        // The installer writes "<language> <time>" here.
        let file = "/Library/Application Support/Finalcat Router/installer-language"
        if let line = try? String(contentsOfFile: file, encoding: .utf8).trimmingCharacters(in: .whitespacesAndNewlines),
           line != store.string(forKey: "installerLanguageSeen"), let l = Language(rawValue: String(line.prefix(2))) {
            store.set(line, forKey: "installerLanguageSeen")
            return l
        }
        return saved ?? system
    }

    /// `language` is for the uninstaller; AppleLanguages puts macOS's own menu items in the same language at next launch.
    func publish(to store: UserDefaults) {
        store.set(rawValue, forKey: "language")
        store.set([rawValue], forKey: "AppleLanguages")
    }
}

/// A text in both languages, so messages already on screen follow the setting.
struct Msg: Equatable {
    var hu: String
    var en: String

    init(_ hu: String, _ en: String) {
        self.hu = hu
        self.en = en
    }

    /// Engine errors arrive as "Hungarian<US>English".
    init(engine text: String) {
        let parts = text.components(separatedBy: "\u{1F}")
        self.init(parts[0], parts.count > 1 ? parts[1] : parts[0])
    }

    func callAsFunction(_ l: Language) -> String { l == .hu ? hu : en }
}
