import Foundation

enum AppIcon: String, CaseIterable, Codable, Identifiable {
    case scout, summit, crest, tidepool

    static let `default`: Self = .scout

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
