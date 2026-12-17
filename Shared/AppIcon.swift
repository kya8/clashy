import Foundation

enum AppIcon: String, CaseIterable, Codable, Identifiable {
    case summit, scout, swell

    init(from decoder: Decoder) throws {
        let name = try? decoder.singleValueContainer().decode(String.self)
        self = name.flatMap(Self.init(rawValue:)) ?? .summit
    }

    var id: Self { self }
    var title: String { rawValue.capitalized }
}

// The Dock plug-in runs in a separate process. Share just the icon selection.
extension UserDefaults {
    @objc dynamic var clashy_dock_icon: String? {
        get { string(forKey: #function) }
        set { set(newValue, forKey: #function) }
    }
}
