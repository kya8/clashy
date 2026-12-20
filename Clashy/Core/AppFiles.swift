import Foundation

enum Appearance: String, CaseIterable, Codable, Identifiable {
    case system, light, dark
    var id: Self { self }
    var title: String { rawValue.capitalized }
}

struct SidebarLayout: Codable, Equatable {
    var order = WorkspaceSection.allCases
    var hidden = Set<WorkspaceSection>()
    var visible: [WorkspaceSection] { order.filter { !hidden.contains($0) } }

    init() {}

    init(from decoder: Decoder) throws {
        guard let values = try? decoder.container(keyedBy: CodingKeys.self) else { return }
        func sections(_ key: CodingKeys) -> [WorkspaceSection] {
            let names = (try? values.decode([String].self, forKey: key)) ?? []
            return names.compactMap(WorkspaceSection.init(rawValue:))
        }

        // Keep the saved order of known sections and append any new ones.
        var seen = Set<WorkspaceSection>()
        order = (sections(.order) + WorkspaceSection.allCases).filter { seen.insert($0).inserted }
        hidden = Set(sections(.hidden))
        if hidden.count == order.count { hidden.removeAll() }
    }
}

enum OverwriteMode: String, Codable {
    case yaml, javascript
}

struct ConfigOverwrite: Equatable {
    var mode: OverwriteMode
    var overlay: String
    var script: String
}

struct Preferences: Codable, Equatable {
    var executable_path: String?
    var appearance: Appearance = .system
    private var app_icon: AppIcon?
    var icon: AppIcon {
        get { app_icon ?? .summit }
        set { app_icon = newValue }
    }
    private var sidebar_layout: SidebarLayout?
    var sidebar: SidebarLayout {
        get { sidebar_layout ?? SidebarLayout() }
        set { sidebar_layout = newValue == SidebarLayout() ? nil : newValue }
    }
    var show_menu_bar = true
    var close_to_menu_bar: Bool?
    var keeps_running_without_windows: Bool { show_menu_bar && close_to_menu_bar == true }
    var hide_dock_when_closed = false
    var start_core_on_launch = false
    var enable_proxy_on_start = false
    var restore_proxy_on_quit: Bool?
    var system_proxy_bypasses: [String]?
    var bypasses: [String] { system_proxy_bypasses ?? ProxyBypasses.defaults }
    var overrides = CoreOverrides()
    private var overwrite_script = ""
    private var overwrite_overlay: String?
    private var overwrite_mode: OverwriteMode?

    var overwrite: ConfigOverwrite {
        get {
            let mode = overwrite_mode ?? (overwrite_script.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
                ? OverwriteMode.yaml : .javascript)
            return ConfigOverwrite(mode: mode, overlay: overwrite_overlay ?? "", script: overwrite_script)
        }
        set {
            overwrite_mode = newValue.mode
            overwrite_overlay = newValue.overlay
            overwrite_script = newValue.script
        }
    }
}

struct Subscription: Codable, Identifiable, Equatable {
    var id = UUID()
    var name: String
    var url: URL
    var revision = UUID()
    var updated_at = Date.now
    // Subscriptions saved before auto-refresh have no interval.
    var refresh_interval_hours: Int?

    func next_refresh(after_failure failure: Date?) -> Date? {
        guard let hours = refresh_interval_hours, hours > 0 else { return nil }
        return (failure ?? updated_at).addingTimeInterval(TimeInterval(hours) * 3600)
    }
}

struct SavedState: Codable {
    var settings = Preferences()
    var subscriptions: [Subscription] = []
    var active_id: UUID?
    var active: Subscription? { subscriptions.first { $0.id == active_id } }
}

struct AppFiles: Sendable {
    let root: URL
    private static let user_directory = URL.applicationSupportDirectory
        .appending(path: "clashy", directoryHint: .isDirectory)

    static var standard: AppFiles {
        if let path = ProcessInfo.processInfo.environment["CLASHY_DATA_DIRECTORY"], path.hasPrefix("/") {
            return Self(root: URL(filePath: path, directoryHint: .isDirectory))
        }
        return Self(root: user_directory)
    }

    var core: URL { root.appending(path: "core", directoryHint: .isDirectory) }
    var config: URL { core.appending(path: "config.yaml") }
    private var state: URL { root.appending(path: "state.json") }

    func prepare() throws {
        try FileManager.default.createDirectory(at: core, withIntermediateDirectories: true,
                                                attributes: [.posixPermissions: 0o700])
    }

    func read_state() throws -> SavedState {
        guard FileManager.default.fileExists(atPath: state.path) else { return SavedState() }
        return try JSONDecoder().decode(SavedState.self, from: Data(contentsOf: state))
    }

    func save_state(_ value: SavedState) throws {
        try JSONEncoder().encode(value).write(to: state, options: .atomic)
    }

    func sync_dock_icon(_ icon: AppIcon) {
        guard root == Self.user_directory else { return }
        UserDefaults.standard.clashy_dock_icon = icon.rawValue
    }

    func cache(_ subscription: Subscription) -> URL {
        root.appending(path: "\(subscription.id)-\(subscription.revision).yaml")
    }

    func cleanup(_ subscription: Subscription) {
        try? FileManager.default.removeItem(at: cache(subscription))
    }
}

enum SubscriptionDownload {
    private static let limit = 16 * 1024 * 1024

    static func url(from input: String) throws -> URL {
        let value = input.trimmingCharacters(in: .whitespacesAndNewlines)
        if let url = URL(string: value) {
            if url.isFileURL {
                guard value.lowercased().hasPrefix("file://"),
                      ["", "localhost"].contains(url.host()?.lowercased() ?? ""),
                      url.user() == nil, url.password() == nil, url.port == nil,
                      url.query() == nil, url.fragment() == nil,
                      url.path().hasPrefix("/") else {
                    throw ClashyError("Use a local file URL such as file:///Users/me/config.yaml.")
                }
                return url
            }
            if ["http", "https"].contains(url.scheme?.lowercased() ?? ""),
               let host = url.host(), !host.isEmpty { return url }
        }
        throw ClashyError("Enter a complete HTTP, HTTPS, or local file URL.")
    }

    @concurrent static func fetch(_ url: URL) async throws -> String {
        let body = if url.isFileURL { try read_file(url) } else { try await download(url) }
        guard body.count <= limit else { throw ClashyError("The subscription exceeds 16 MB.") }
        guard let yaml = String(data: body, encoding: .utf8), !yaml.isEmpty else {
            throw ClashyError("The subscription must contain UTF-8 YAML.")
        }
        try Configuration.validate_yaml(yaml)
        return yaml
    }

    private static func read_file(_ url: URL) throws -> Data {
        let file = url.resolvingSymlinksInPath()
        let values = try file.resourceValues(forKeys: [.isRegularFileKey, .fileSizeKey])
        guard values.isRegularFile == true else { throw ClashyError("Choose a regular YAML file.") }
        guard let size = values.fileSize, size <= limit else { throw ClashyError("The subscription exceeds 16 MB.") }
        return try Data(contentsOf: file)
    }

    private static func download(_ url: URL) async throws -> Data {
        let client_config = URLSessionConfiguration.ephemeral
        client_config.timeoutIntervalForRequest = 20
        client_config.timeoutIntervalForResource = 60
        let client = URLSession(configuration: client_config)
        defer { client.invalidateAndCancel() }
        var request = URLRequest(url: url, cachePolicy: .reloadIgnoringLocalCacheData)
        request.setValue("clashy/0.1 (Clash)", forHTTPHeaderField: "User-Agent")
        let bytes: URLSession.AsyncBytes
        let response: URLResponse
        do {
            (bytes, response) = try await client.bytes(for: request)
        } catch {
            let code = (error as? URLError)?.code
            let reason: String
            switch code {
            case .timedOut: reason = "The request timed out."
            case .appTransportSecurityRequiresSecureConnection: reason = "Use an HTTPS subscription URL."
            default: reason = "The server could not be reached."
            }
            throw ClashyError("Subscription download failed. \(reason)")
        }
        guard let http = response as? HTTPURLResponse, (200..<300).contains(http.statusCode) else {
            let status = (response as? HTTPURLResponse)?.statusCode ?? 0
            throw ClashyError("The subscription server returned HTTP \(status).")
        }
        guard response.expectedContentLength <= limit else { throw ClashyError("The subscription exceeds 16 MB.") }
        var body = Data()
        for try await byte in bytes {
            guard body.count < limit else { throw ClashyError("The subscription exceeds 16 MB.") }
            body.append(byte)
        }
        return body
    }
}
