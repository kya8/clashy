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

    var title: String { self == .yaml ? "YAML Overlay" : "JavaScript" }
}

struct ConfigOverwrite: Codable, Identifiable, Equatable {
    var id = UUID()
    var name = ""
    var priority: UInt = 0
    var is_global = false
    var mode = OverwriteMode.yaml
    var source = ""

    static func runs_before(_ lhs: Self, _ rhs: Self) -> Bool {
        lhs.priority == rhs.priority ? lhs.name < rhs.name : lhs.priority < rhs.priority
    }
}

extension ConfigOverwrite {
    init(from decoder: Decoder) throws {
        let values = try decoder.container(keyedBy: CodingKeys.self)
        id = try values.decode(UUID.self, forKey: .id)
        name = try values.decode(String.self, forKey: .name)
        priority = try values.decodeIfPresent(UInt.self, forKey: .priority) ?? 0
        is_global = try values.decode(Bool.self, forKey: .is_global)
        mode = try values.decode(OverwriteMode.self, forKey: .mode)
        source = try values.decode(String.self, forKey: .source)
    }
}

private extension KeyedDecodingContainer {
    // Treat retired icon names like a missing preference.
    func decodeIfPresent(_ type: AppIcon.Type, forKey key: Key) -> AppIcon? {
        try? decode(type, forKey: key)
    }
}

struct Preferences: Codable, Equatable {
    var executable_path: String?
    var appearance: Appearance = .system
    private var app_icon: AppIcon?
    var icon: AppIcon {
        get { app_icon ?? .default }
        set { app_icon = newValue }
    }
    private var sidebar_layout: SidebarLayout?
    var sidebar: SidebarLayout {
        get { sidebar_layout ?? SidebarLayout() }
        set { sidebar_layout = newValue == SidebarLayout() ? nil : newValue }
    }
    var show_menu_bar = true
    private var close_to_menu_bar: Bool?
    var close_to_menu_bar_enabled: Bool {
        get { close_to_menu_bar ?? true }
        set { close_to_menu_bar = newValue }
    }
    var keeps_running_without_windows: Bool { show_menu_bar && close_to_menu_bar_enabled }
    var hide_dock_when_closed = true
    var launch_minimized: Bool?
    var enable_proxy_on_start = false
    var enable_tun_on_start: Bool?
    var show_tun_button: Bool?
    var fetch_subscriptions_directly: Bool?
    private var restore_proxy_on_quit: Bool?
    var restore_proxy_on_stop: Bool {
        get { restore_proxy_on_quit ?? true }
        set { restore_proxy_on_quit = newValue }
    }
    var system_proxy_bypasses: [String]?
    var bypasses: [String] { system_proxy_bypasses ?? ProxyBypasses.defaults }
    var overrides = CoreOverrides()
}

struct Subscription: Codable, Identifiable, Equatable {
    var id = UUID()
    var name: String
    var url: URL
    var revision = UUID()
    var updated_at = Date.now
    // Subscriptions saved before auto-refresh have no interval.
    var refresh_interval_hours: Int?
    var overwrites: Set<UUID> = []
    var proxy_selections: [String: String] = [:]

    func next_refresh(after_failure failure: Date?) -> Date? {
        guard let hours = refresh_interval_hours, hours > 0 else { return nil }
        return (failure ?? updated_at).addingTimeInterval(TimeInterval(hours) * 3600)
    }
}

extension Subscription {
    init(from decoder: Decoder) throws {
        let values = try decoder.container(keyedBy: CodingKeys.self)
        id = try values.decode(UUID.self, forKey: .id)
        name = try values.decode(String.self, forKey: .name)
        url = try values.decode(URL.self, forKey: .url)
        revision = try values.decode(UUID.self, forKey: .revision)
        updated_at = try values.decode(Date.self, forKey: .updated_at)
        refresh_interval_hours = try values.decodeIfPresent(Int.self, forKey: .refresh_interval_hours)
        overwrites = try values.decodeIfPresent(Set<UUID>.self, forKey: .overwrites) ?? []
        proxy_selections = try values.decodeIfPresent([String: String].self, forKey: .proxy_selections) ?? [:]
    }
}

struct SavedState: Codable, Equatable {
    var settings = Preferences()
    var core_was_running = false
    var subscriptions: [Subscription] = []
    var active_id: UUID?
    var active: Subscription? { subscriptions.first { $0.id == active_id } }
    private(set) var overwrites: [ConfigOverwrite] = []

    var assignable_overwrite_ids: Set<UUID> {
        Set(overwrites.lazy.filter { !$0.is_global }.map(\.id))
    }

    var active_overwrites: [OverwriteStep] {
        guard let active else { return [] }
        return overwrites.compactMap {
            guard $0.is_global || active.overwrites.contains($0.id) else { return nil }
            return OverwriteStep(name: $0.name, mode: $0.mode, source: $0.source)
        }
    }

    init() {}

    init(from decoder: Decoder) throws {
        let values = try decoder.container(keyedBy: CodingKeys.self)
        settings = try values.decode(Preferences.self, forKey: .settings)
        core_was_running = try values.decodeIfPresent(Bool.self, forKey: .core_was_running) ?? false
        subscriptions = try values.decode([Subscription].self, forKey: .subscriptions)
        active_id = try values.decodeIfPresent(UUID.self, forKey: .active_id)
        if let stored = try values.decodeIfPresent([ConfigOverwrite].self, forKey: .overwrites) {
            overwrites = stored
        } else {
            // The old editor kept both buffers but only ran the selected format.
            enum Legacy: CodingKey { case overwrite_mode, overwrite_script, overwrite_overlay }
            let legacy = try values.nestedContainer(keyedBy: Legacy.self, forKey: .settings)
            let script = try legacy.decodeIfPresent(String.self, forKey: .overwrite_script) ?? ""
            let yaml = try legacy.decodeIfPresent(String.self, forKey: .overwrite_overlay) ?? ""
            let mode = try legacy.decodeIfPresent(OverwriteMode.self, forKey: .overwrite_mode)
                ?? (script.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty ? .yaml : .javascript)
            for (format, source) in [(OverwriteMode.yaml, yaml), (.javascript, script)] {
                guard !source.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty else { continue }
                let name = format == mode ? "Default" : "Previous \(format.title)"
                overwrites.append(ConfigOverwrite(name: name, is_global: format == mode, mode: format, source: source))
            }
        }
        overwrites.sort(by: ConfigOverwrite.runs_before)
        let assignable = assignable_overwrite_ids
        for index in subscriptions.indices {
            subscriptions[index].overwrites.formIntersection(assignable)
        }
    }

    mutating func save_overwrite(_ overwrite: ConfigOverwrite) throws {
        var edited = overwrite
        edited.name = edited.name.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !edited.name.isEmpty else { throw ClashyError("Enter a name for the overwrite.") }
        guard !overwrites.contains(where: { $0.id != edited.id && $0.name == edited.name }) else {
            throw ClashyError("An overwrite named “\(edited.name)” already exists.")
        }
        overwrites.removeAll { $0.id == edited.id }
        overwrites.append(edited)
        overwrites.sort(by: ConfigOverwrite.runs_before)
        if edited.is_global { unassign(edited.id) }
    }

    mutating func delete_overwrite(_ id: UUID) {
        overwrites.removeAll { $0.id == id }
        unassign(id)
    }

    private mutating func unassign(_ id: UUID) {
        for index in subscriptions.indices { subscriptions[index].overwrites.remove(id) }
    }

    mutating func install(_ item: Subscription) {
        if let index = subscriptions.firstIndex(where: { $0.id == item.id }) {
            subscriptions[index] = item
        } else {
            subscriptions.append(item)
        }
        if active_id == nil { active_id = item.id }
    }

    mutating func remove_subscription(_ id: UUID) {
        subscriptions.removeAll { $0.id == id }
        if active_id == id { active_id = subscriptions.first?.id }
    }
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

    @concurrent func cache(_ yaml: String, for subscription: Subscription) async throws {
        try Data(yaml.utf8).write(to: cache(subscription), options: .atomic)
    }

    @concurrent func copy_cache(from original: Subscription, to copy: Subscription) async throws {
        try FileManager.default.copyItem(at: cache(original), to: cache(copy))
    }

    @concurrent func write_config(_ yaml: String) async throws {
        try Data(yaml.utf8).write(to: config, options: .atomic)
    }

    @concurrent func compile(_ state: SavedState, upstream: String? = nil, port: UInt16, secret: String) async throws -> String {
        let raw: String
        if let upstream {
            raw = upstream
        } else if let active = state.active {
            let data = try Data(contentsOf: cache(active))
            guard let text = String(data: data, encoding: .utf8) else {
                throw ClashyError("The subscription must contain UTF-8 YAML.")
            }
            raw = text
        } else {
            raw = #"rules: ["MATCH,DIRECT"]"#
        }
        let request = ConfigRequest(upstream: raw, overwrites: state.active_overwrites,
                                    overrides: state.settings.overrides, controller_port: port, secret: secret)
        return try await CoreProcess.compile(request, using: self)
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

    @concurrent static func fetch(_ url: URL, directly: Bool) async throws -> String {
        let body = if url.isFileURL { try read_file(url) } else { try await download(url, directly: directly) }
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

    private static func download(_ url: URL, directly: Bool) async throws -> Data {
        let client_config = URLSessionConfiguration.ephemeral
        if directly { client_config.disable_proxies() }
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
