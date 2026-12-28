import AppKit
import Foundation
import Observation
import ServiceManagement

enum WorkspaceSection: String, CaseIterable, Codable, Identifiable {
    case overview, proxies, subscriptions, overwrites, clash, rules, connections, logs

    var id: Self { self }
    var title: String { rawValue.capitalized }
    var symbol: String {
        switch self {
        case .overview: "square.grid.2x2"
        case .proxies: "arrow.triangle.branch"
        case .subscriptions: "tray"
        case .overwrites: "curlybraces"
        case .clash: "slider.horizontal.3"
        case .rules: "list.bullet.rectangle"
        case .connections: "point.3.connected.trianglepath.dotted"
        case .logs: "terminal"
        }
    }
}

enum CorePhase: String {
    case stopped = "Stopped"
    case failed = "Failed"
    case starting = "Starting"
    case running = "Running"
    case stopping = "Stopping"
}

struct AppNotice: Sendable {
    enum Kind: Sendable {
        case alert, refresh(UUID), core_exit, tun_failure
    }

    let title: String
    let message: String
    var kind: Kind = .alert
}

@MainActor @Observable
final class AppModel {
    private(set) var saved = SavedState()
    private(set) var phase = CorePhase.stopped
    private var operation: Task<Void, Error>?
    var is_busy: Bool { operation != nil }
    private(set) var system_proxy_on = false
    private(set) var tun_phase = TunPhase.off
    private(set) var tun_error: String?
    var tun_action: String {
        switch tun_phase {
        case .on: "Turn Off TUN"
        case .off: "Turn On TUN"
        case .starting: "Starting TUN…"
        case .stopping: "Stopping TUN…"
        }
    }
    private(set) var version: String?
    private(set) var status: CoreStatus?
    private(set) var groups: [ProxyGroup] = []
    private(set) var proxy_targets: [String: ProxyTarget] = [:]
    private(set) var testing_proxies = Set<String>()
    @ObservationIgnored private var pending_tests: ArraySlice<(name: String, group: ProxyGroup)> = []
    @ObservationIgnored private var latency_jobs: [String: Task<Void, Never>] = [:]
    @ObservationIgnored private var groups_revision = 0
    private(set) var rule_count: Int?
    private(set) var rules_revision = 0
    private(set) var connections: [Connection] = []
    @ObservationIgnored private var connections_revision = 0
    private var connection_sample_time: ContinuousClock.Instant?
    private(set) var downloaded: Int64 = 0
    private(set) var uploaded: Int64 = 0
    private(set) var traffic = TrafficSample(up: 0, down: 0)
    let log = CoreLog()
    private(set) var live_error: String?
    private(set) var login_status = SMAppService.Status.notRegistered
    private(set) var active_name: String?
    private(set) var storage_available = false
    private(set) var refresh_failures: [UUID: (time: Date, message: String)] = [:]
    private(set) var refreshing_all = false
    var selection = WorkspaceSection.overview
    var workspace_visible = false {
        didSet {
            if workspace_visible != oldValue { update_live_monitoring() }
        }
    }
    private let notice_channel = AsyncStream.makeStream(of: AppNotice.self)
    private var pending_tun_notice: AppNotice?
    var notices: AsyncStream<AppNotice> { notice_channel.stream }

    private let files: AppFiles
    private let system_proxy = SystemProxy()
    private var runtime: Runtime?
    @ObservationIgnored private var monitor_jobs: [Task<Void, Never>] = []
    @ObservationIgnored private var auto_refresh_job: Task<Void, Never>?
    @ObservationIgnored private var downloads: [UUID: Task<String, Error>] = [:]
    @ObservationIgnored private var refreshing_groups = false
    @ObservationIgnored private var replacing_core = false
    private var shutting_down = false

    private struct Runtime {
        let process: CoreProcess
        let api: CoreAPI
        var tunnel: TunSession?
        // Always descriptor-free, even when TUN is active.
        var yaml: String
    }

    // Resolve the default in the current app bundle, even after a move or upgrade.
    let bundled_core_path: String? = {
        guard let url = Bundle.main.url(forResource: "mihomo", withExtension: nil, subdirectory: "Core"),
              FileManager.default.isExecutableFile(atPath: url.path) else { return nil }
        return url.path
    }()

    var settings: Preferences { saved.settings }
    var core_path: String? { settings.executable_path ?? bundled_core_path }
    var ready_to_start: Bool {
        storage_available && core_path != nil && saved.active != nil
    }
    var has_live_core: Bool { phase == .running }
    var core_action_title: String { has_live_core ? "Stop Clash" : "Start Clash" }
    var can_change_proxy: Bool { has_live_core || system_proxy_on }

    init(files: AppFiles = .standard) {
        self.files = files
        do {
            try files.prepare()
            saved = try files.read_state()
            selection = settings.sidebar.visible.first ?? .overview
            files.sync_dock_icon(saved.settings.icon)
            storage_available = true
        } catch {
            present("Couldn’t open Clashy’s data", error)
        }
        refresh_login_status()
    }

    func launch() async {
        guard storage_available, !shutting_down else { return }
        if saved.core_was_running, ready_to_start, phase == .stopped {
            await toggle_core()
        }
        schedule_auto_refresh()
    }

    func toggle_core() async {
        switch phase {
        case .stopped, .failed:
            await perform("Couldn’t start the Clash core") { [self] in try await start() }
        case .running:
            await perform("Couldn’t stop the Clash core") { [self] in
                try await stop(restore_proxy: settings.restore_proxy_on_stop)
            }
        case .starting, .stopping:
            break
        }
    }

    func toggle_system_proxy() async {
        await perform("Couldn’t change the system proxy") { [self] in
            try await change_system_proxy(!system_proxy_on)
        }
    }

    func set_system_proxy(_ enabled: Bool) async throws {
        try await run_exclusively { [self] in try await change_system_proxy(enabled) }
    }

    private func change_system_proxy(_ enabled: Bool) async throws {
        guard enabled != system_proxy_on else { return }
        if enabled {
            guard let status, has_live_core else {
                throw ClashyError("Start the Clash core before enabling the system proxy.")
            }
            try await enable_system_proxy(status)
        } else {
            try await restore_system_proxy()
        }
    }

    func manage_proxy_helper(_ action: ProxyHelperAction) async {
        await perform("Couldn’t \(action.rawValue) the proxy helper") { [self] in
            guard tun_phase == .off else { throw ClashyError("Turn off TUN before changing the helper.") }
            try await ProxyHelperInstaller.shared.perform(action)
        }
    }

    func set_tun(_ enabled: Bool) async {
        await perform("Couldn’t change TUN") { [self] in
            guard has_live_core, let runtime, enabled != (runtime.tunnel != nil) else { return }
            tun_error = nil
            if !enabled {
                try await disable_tun(runtime)
                return
            }
            let installed = ProxyHelperInstallation.current
            if installed?.supports_tun != true || installed?.is_compatible != true {
                guard ProxyHelperInstaller.script_url != nil else {
                    throw ClashyError("TUN requires a signed Clashy build that includes the privileged helper.")
                }
                let action = installed == nil ? ProxyHelperAction.install : .update
                let alert = NSAlert()
                alert.icon = settings.icon.image
                alert.messageText = action == .install ? "Install the privileged helper?" : "Update the privileged helper?"
                alert.informativeText = "Clashy needs administrator approval to set up the helper for TUN. The Clash core will keep running under your account."
                alert.addButton(withTitle: action == .install ? "Install…" : "Update…")
                alert.addButton(withTitle: "Cancel")
                NSApp.activate()
                guard alert.runModal() == .alertFirstButtonReturn else { return }
                try await ProxyHelperInstaller.shared.perform(action)
                guard ProxyHelperInstallation.current?.supports_tun == true else { return }
            }
            try check_runtime(runtime)
            // Reserve while the current proxy still works. An unavailable
            // helper should not interrupt existing connections.
            let tunnel = try await reserve_tun()
            do { try check_runtime(runtime) }
            catch {
                try? tunnel.1.close()
                await release_tun(tunnel.0)
                throw error
            }
            await stop_core(replacing: true)
            do {
                try await relaunch(runtime, tunnel: tunnel)
            } catch {
                try await recover_proxy(runtime, after: error)
            }
        }
    }

    func shutdown(confirm_quit: (AppNotice) -> Bool) async -> Bool {
        shutting_down = true
        auto_refresh_job?.cancel()
        for task in downloads.values { task.cancel() }
        if phase == .starting { operation?.cancel() }
        // Let a live configuration transaction or an unexpected exit finish recovery.
        await wait_until_idle()
        if phase == .stopping {
            for await phase in Observations({ self.phase }) where phase != .stopping { break }
        }
        if settings.restore_proxy_on_stop {
            do {
                defer { system_proxy_on = system_proxy.has_pending_changes }
                try await system_proxy.restore_on_quit()
            } catch {
                let warning = AppNotice(
                    title: "Quit without restoring the system proxy?",
                    message: "Apps that use the proxy may lose connectivity when the Clash core stops.\n\n\(error.localizedDescription)"
                )
                if !confirm_quit(warning) {
                    shutting_down = false
                    replacing_core = false
                    schedule_auto_refresh()
                    // Exit and XPC callbacks intentionally skip recovery during
                    // shutdown. A canceled quit must account for those events.
                    if let runtime, !runtime.process.is_running {
                        await core_exited(runtime.process)
                    } else if let session = runtime?.tunnel, session.lost {
                        await tunnel_lost(session.id)
                    }
                    return false
                }
            }
        }
        // Replacing a live core doesn't express an intent to stop at login.
        let was_running = replacing_core || (has_live_core && runtime?.process.is_running == true)
        await stop_core()
        system_proxy.release_authorization()
        if storage_available, saved.core_was_running != was_running {
            var next = saved
            next.core_was_running = was_running
            do { try commit(next) } catch {
                record("Couldn’t save the core state on quit. " + error.localizedDescription)
            }
        }
        return true
    }

    func choose_binary() {
        guard !is_busy, !shutting_down else { return }
        let panel = NSOpenPanel()
        panel.message = "Choose a Clash core executable for this Mac."
        panel.prompt = "Choose Binary"
        panel.canChooseDirectories = false
        panel.allowsMultipleSelection = false
        guard panel.runModal() == .OK, let url = panel.url else { return }
        guard FileManager.default.isExecutableFile(atPath: url.path) else {
            present("Clash core executable", ClashyError("The selected file is not executable."))
            return
        }
        change_preferences { $0.executable_path = url.path }
    }

    func change_preferences(_ change: (inout Preferences) -> Void) {
        guard !shutting_down, storage_available else { return }
        var candidate = saved
        change(&candidate.settings)
        guard candidate.settings != saved.settings else { return }
        do { try commit(candidate) } catch { present("Couldn’t save settings", error) }
    }

    func refresh_login_status() {
        let status = SMAppService.mainApp.status
        if login_status != status { login_status = status }
    }

    func set_launch_at_login(_ enabled: Bool) {
        guard !shutting_down else { return }
        do {
            if enabled {
                try SMAppService.mainApp.register()
            } else {
                try SMAppService.mainApp.unregister()
            }
        } catch {
            present("Couldn’t change Launch at Login", error)
        }
        refresh_login_status()
    }

    func save_overrides(_ overrides: CoreOverrides) async -> Bool {
        await perform("Couldn’t apply Clash settings") { [self] in
            try await apply_overrides(overrides)
        }
    }

    func choose_routing_mode(_ mode: RoutingMode) async {
        guard has_live_core, !is_busy, mode != status?.mode else { return }
        do { try await set_routing_mode(mode) } catch { present("Couldn’t change the routing mode", error) }
    }

    func set_routing_mode(_ mode: RoutingMode) async throws {
        try await run_exclusively { [self] in
            var overrides = settings.overrides
            overrides.mode = mode
            try await apply_overrides(overrides)
        }
    }

    private func apply_overrides(_ overrides: CoreOverrides) async throws {
        let change = overrides.change(from: settings.overrides)
        let reapply_mode = has_live_core && overrides.mode != nil && status?.mode != overrides.mode
        guard change != .unchanged || reapply_mode else { return }
        var candidate = saved
        candidate.settings.overrides = overrides
        try await apply(candidate, mode_change: change == .reload ? nil : overrides.mode)
    }

    func save_proxy_bypasses(_ bypasses: [String]) async -> Bool {
        await perform("Couldn’t apply system proxy bypasses") { [self] in
            try ProxyBypasses.validate(bypasses)
            guard bypasses != settings.bypasses else { return }
            let previous = settings.bypasses
            var candidate = saved
            candidate.settings.system_proxy_bypasses = bypasses == ProxyBypasses.defaults ? nil : bypasses
            guard system_proxy_on, has_live_core, let status else {
                try commit(candidate)
                return
            }
            try await restore_system_proxy()
            do {
                try await enable_system_proxy(status, bypasses: bypasses)
                try commit_configuration(candidate)
            } catch {
                do {
                    try await restore_system_proxy()
                    try await enable_system_proxy(status, bypasses: previous)
                } catch let rollback {
                    throw ClashyError("\(error.localizedDescription) Restoring the previous proxy also failed. \(rollback.localizedDescription)")
                }
                throw error
            }
        }
    }

    func save_overwrite(_ overwrite: ConfigOverwrite) async -> Bool {
        await perform("Couldn’t save the overwrite") { [self] in
            var candidate = saved
            try candidate.save_overwrite(overwrite)
            try await apply_overwrite_changes(candidate)
        }
    }

    func delete_overwrite(_ id: UUID) async {
        await perform("Couldn’t remove the overwrite") { [self] in
            var candidate = saved
            candidate.delete_overwrite(id)
            try await apply_overwrite_changes(candidate)
        }
    }

    private func apply_overwrite_changes(_ candidate: SavedState) async throws {
        // Avoid reloading the core for changes that only affect other subscriptions.
        if candidate.active_overwrites == saved.active_overwrites {
            try commit(candidate)
        } else {
            try await apply(candidate)
        }
    }

    func save_subscription(id: UUID?, name: String, link: String, refresh_interval_hours: Int,
                           overwrites: Set<UUID>) async -> Bool {
        await perform("Couldn’t save the subscription") { [self] in
            let name = name.trimmingCharacters(in: .whitespacesAndNewlines)
            guard !name.isEmpty else { throw ClashyError("Enter a name for the subscription.") }
            guard refresh_interval_hours >= 0 else { throw ClashyError("Enter a nonnegative refresh interval.") }
            guard overwrites.isSubset(of: saved.assignable_overwrite_ids) else {
                throw ClashyError("Choose only overwrites that exist and aren’t global.")
            }
            let url = try SubscriptionDownload.url(from: link)
            let old = saved.subscriptions.first(where: { $0.id == id })
            if id != nil && old == nil { throw ClashyError("Select a subscription first.") }
            if var edited = old, edited.url == url {
                edited.name = name
                edited.refresh_interval_hours = refresh_interval_hours
                edited.overwrites = overwrites
                var candidate = saved
                candidate.install(edited)
                try await apply_overwrite_changes(candidate)
                return
            }
            let yaml = try await fetch_subscription(url)
            let updated = Subscription(id: old?.id ?? UUID(), name: name, url: url,
                                       refresh_interval_hours: refresh_interval_hours, overwrites: overwrites,
                                       proxy_selections: old?.proxy_selections ?? [:])
            try await install_subscription(updated, yaml: yaml, replacing: old)
        }
    }

    func duplicate_subscription(_ id: UUID) async {
        await perform("Couldn’t duplicate the subscription") { [self] in
            guard let original = saved.subscriptions.first(where: { $0.id == id }) else { return }
            var copy = original
            copy.id = UUID()
            copy.revision = UUID()
            copy.name += " copy"
            var candidate = saved
            candidate.subscriptions.append(copy)
            try await files.copy_cache(from: original, to: copy)
            do {
                try commit_configuration(candidate)
            } catch {
                files.cleanup(copy)
                throw error
            }
        }
    }

    func reveal_subscription(_ id: UUID) {
        guard let subscription = saved.subscriptions.first(where: { $0.id == id }) else { return }
        let url = files.cache(subscription)
        guard FileManager.default.fileExists(atPath: url.path) else {
            present("Couldn’t reveal the configuration", ClashyError("Refresh the subscription to download a new copy."))
            return
        }
        NSWorkspace.shared.activateFileViewerSelecting([url])
    }

    private func fetch_subscription(_ url: URL) async throws -> String {
        guard !shutting_down else { throw CancellationError() }
        let id = UUID()
        let direct = settings.fetch_subscriptions_directly == true
        let task = Task { try await SubscriptionDownload.fetch(url, directly: direct) }
        downloads[id] = task
        defer { downloads[id] = nil }
        let yaml = try await withTaskCancellationHandler { try await task.value } onCancel: { task.cancel() }
        guard !shutting_down else { throw CancellationError() }
        try Task.checkCancellation()
        return yaml
    }

    func refresh_subscription(_ subscription: Subscription) async {
        guard !refreshing_all else { return }
        await perform("Couldn’t refresh the subscription") { [self] in
            guard let old = saved.subscriptions.first(where: { $0.id == subscription.id }) else { return }
            let yaml = try await fetch_subscription(old.url)
            try await install_refresh(old, yaml: yaml)
        }
    }

    func refresh_all_subscriptions() async {
        guard !refreshing_all, !is_busy, !shutting_down, !saved.subscriptions.isEmpty else { return }
        refreshing_all = true
        auto_refresh_job?.cancel()
        defer {
            refreshing_all = false
            schedule_auto_refresh()
        }

        // Bound concurrent downloads and serialize only the configuration changes.
        var failures: [String] = []
        await withTaskGroup(of: (UUID, Result<String, Error>).self) { group in
            var pending = saved.subscriptions.map(\.revision).makeIterator()
            @MainActor func enqueue() {
                while let revision = pending.next() {
                    guard let url = saved.subscriptions.first(where: { $0.revision == revision })?.url else { continue }
                    group.addTask {
                        do { return (revision, .success(try await self.fetch_subscription(url))) }
                        catch { return (revision, .failure(error)) }
                    }
                    return
                }
            }
            for _ in 0..<4 { enqueue() }
            for await (revision, result) in group {
                guard !shutting_down, !Task.isCancelled else { group.cancelAll(); return }
                enqueue()
                await wait_until_idle()
                guard !shutting_down, !Task.isCancelled else { group.cancelAll(); return }
                // A URL edit or removal invalidates the download. Preserve other edits.
                guard let current = saved.subscriptions.first(where: { $0.revision == revision }) else { continue }
                do {
                    let yaml = try result.get()
                    try await run_exclusively { [self] in try await install_refresh(current, yaml: yaml) }
                } catch {
                    record("Refresh failed for " + current.name + ". " + error.localizedDescription)
                    failures.append("“\(current.name)” — \(error.localizedDescription)")
                }
            }
        }
        if !failures.isEmpty, !shutting_down, !Task.isCancelled {
            present("Subscription refresh failed", ClashyError(failures.joined(separator: "\n")))
        }
    }

    private func wait_until_idle() async {
        while let operation { _ = await operation.result }
    }

    private func install_refresh(_ old: Subscription, yaml: String) async throws {
        var updated = old
        updated.revision = UUID()
        updated.updated_at = .now
        try await install_subscription(updated, yaml: yaml, replacing: old)
    }

    private func schedule_auto_refresh() {
        auto_refresh_job?.cancel()
        auto_refresh_job = nil
        guard !shutting_down, !refreshing_all else { return }

        let deadlines = saved.subscriptions.compactMap { subscription -> (subscription: Subscription, date: Date)? in
            let failed = refresh_failures[subscription.revision]?.time
            guard let date = subscription.next_refresh(after_failure: failed) else { return nil }
            return (subscription, date)
        }
        guard let (subscription, deadline) = deadlines.min(by: { $0.date < $1.date }),
              deadline < .distantFuture else { return }

        auto_refresh_job = Task { [weak self] in
            do {
                let delay = deadline.timeIntervalSinceNow
                if delay > 0 { try await Task.sleep(for: .seconds(delay)) }
                try Task.checkCancellation()
                // Fetch without blocking user actions. Subscription edits cancel this job.
                guard let self else { return }
                let yaml = try await self.fetch_subscription(subscription.url)
                await self.wait_until_idle()
                try Task.checkCancellation()
                guard !self.shutting_down else { return }

                // Keep the transaction independent of the refresh schedule.
                self.auto_refresh_job = nil
                try await self.run_exclusively { try await self.install_refresh(subscription, yaml: yaml) }
            } catch {
                guard let self, !self.shutting_down, !Task.isCancelled else { return }
                self.record("Refresh failed for " + subscription.name + ". " + error.localizedDescription)
                self.refresh_failures[subscription.revision] = (.now, error.localizedDescription)
                self.notice_channel.continuation.yield(AppNotice(
                    title: "Auto-refresh failed",
                    message: "Couldn’t update “\(subscription.name)”. See Subscriptions for details.",
                    kind: .refresh(subscription.id)
                ))
                self.schedule_auto_refresh()
            }
        }
    }

    func activate_subscription(_ id: UUID) async {
        await perform("Couldn’t activate the subscription") { [self] in
            guard saved.subscriptions.contains(where: { $0.id == id }), saved.active_id != id else { return }
            var candidate = saved
            candidate.active_id = id
            try await apply(candidate)
        }
    }

    func delete_subscription(_ id: UUID) async {
        await perform("Couldn’t remove the subscription") { [self] in
            guard let old = saved.subscriptions.first(where: { $0.id == id }) else { return }
            var candidate = saved
            candidate.remove_subscription(id)
            if saved.active_id == id {
                if candidate.active_id == nil {
                    try await stop(restore_proxy: true)
                    try commit_configuration(candidate)
                } else {
                    try await apply(candidate)
                }
            } else {
                try commit(candidate)
            }
            files.cleanup(old)
        }
    }

    func choose_proxy(_ proxy: String, group: ProxyGroup) async {
        guard has_live_core, group.is_selector, group.now != proxy else { return }
        await perform("Couldn’t change the selected proxy") { [self] in
            guard let runtime, let active = saved.subscriptions.firstIndex(where: { $0.id == saved.active_id }),
                  let index = groups.firstIndex(where: { $0.id == group.id }),
                  groups[index].is_selector, groups[index].all.contains(proxy) else {
                throw ClashyError("This proxy is no longer available. Refresh the group and try again.")
            }
            let previous = groups[index].now
            groups_revision += 1
            try await runtime.api.select(proxy, in: group.name)
            guard self.runtime?.process === runtime.process else { return }
            var candidate = saved
            candidate.subscriptions[active].proxy_selections[group.name] = proxy
            do {
                try commit(candidate)
                groups[index].now = proxy
            } catch {
                if let previous {
                    do { try await runtime.api.select(previous, in: group.name) }
                    catch let rollback {
                        throw ClashyError("\(error.localizedDescription) Restoring the previous selection also failed. \(rollback.localizedDescription)")
                    }
                }
                throw error
            }
        }
    }

    func test_latency(_ names: [String], in group: ProxyGroup) {
        guard has_live_core, !is_busy, !shutting_down else { return }
        for name in names where proxy_targets[name]?.is_endpoint == true {
            if testing_proxies.insert(name).inserted {
                pending_tests.append((name, group))
            }
        }
        start_pending_tests()
    }

    private func start_pending_tests() {
        guard let api = runtime?.api else { return }
        // Leave controller connections available for live traffic and other commands.
        while latency_jobs.count < 4, let (name, group) = pending_tests.popFirst() {
            guard let target = proxy_targets[name], target.is_endpoint else {
                testing_proxies.remove(name)
                continue
            }
            latency_jobs[name] = Task {
                let delay = try? await api.test_latency(name, provider: target.provider, in: group)
                guard !Task.isCancelled else { return }
                latency_jobs[name] = nil
                testing_proxies.remove(name)
                groups_revision += 1
                proxy_targets[name]?.record(delay, in: group)
                start_pending_tests()
                if testing_proxies.isEmpty { await refresh_groups() }
            }
        }
    }

    private func cancel_latency_tests() {
        for job in latency_jobs.values { job.cancel() }
        latency_jobs.removeAll()
        pending_tests.removeAll()
        testing_proxies.removeAll()
    }

    func close_connection(_ id: String) async {
        guard let runtime, has_live_core, !shutting_down else { return }
        do {
            guard !id.isEmpty else { throw ClashyError("Invalid connection ID.") }
            try await runtime.api.close(id)
            guard self.runtime?.process === runtime.process else { return }
            connections_revision += 1
            connections.removeAll { $0.id == id }
        } catch {
            present("Couldn’t close the connection", error)
        }
    }

    func close_filtered_connections(_ ids: Set<Connection.ID>) async -> Bool {
        guard let runtime, has_live_core, !ids.isEmpty else { return false }
        return await perform("Couldn’t close all matching connections") { [self] in
            var closed = Set<Connection.ID>()
            defer {
                if self.runtime?.process === runtime.process, !closed.isEmpty {
                    connections_revision += 1
                    connections.removeAll { closed.contains($0.id) }
                }
            }
            for id in ids {
                guard !shutting_down else { return }
                guard !id.isEmpty else { throw ClashyError("Invalid connection ID.") }
                try await runtime.api.close(id)
                closed.insert(id)
            }
        }
    }

    func close_all_connections() async -> Bool {
        guard let runtime, has_live_core, !connections.isEmpty else { return false }
        return await perform("Couldn’t close all connections") { [self] in
            try await runtime.api.close_all_connections()
            guard self.runtime?.process === runtime.process else { return }
            connections_revision += 1
            connections = []
            connection_sample_time = nil
        }
    }

    func refresh_groups() async {
        guard !is_busy, !refreshing_groups, !shutting_down else { return }
        refreshing_groups = true
        defer { refreshing_groups = false }
        await refresh_groups(restoring_selections: false)
    }

    private func refresh_groups(restoring_selections: Bool) async {
        guard let runtime, has_live_core else { return }
        if shutting_down {
            groups = []
            proxy_targets = [:]
            return
        }
        groups_revision += 1
        let revision = groups_revision
        do {
            let next = try await runtime.api.proxies()
            var updated = next.groups
            if restoring_selections, let choices = saved.active?.proxy_selections, !choices.isEmpty {
                for index in updated.indices {
                    if shutting_down || Task.isCancelled { break }
                    let group = updated[index]
                    guard group.is_selector, let target = choices[group.name],
                          target != group.now, group.all.contains(target) else { continue }
                    guard self.runtime?.process === runtime.process else { return }
                    do {
                        try await runtime.api.select(target, in: group.name)
                        updated[index].now = target
                    } catch {
                        live_error = error.localizedDescription
                    }
                }
            }
            guard !Task.isCancelled, self.runtime?.process === runtime.process, revision == groups_revision else { return }
            if groups != updated { groups = updated }
            if proxy_targets != next.targets { proxy_targets = next.targets }
        } catch {
            guard !Task.isCancelled, self.runtime?.process === runtime.process, revision == groups_revision else { return }
            // Only an ordinary poll can reuse this controller’s previous catalog.
            if restoring_selections {
                groups = []
                proxy_targets = [:]
            }
            live_error = error.localizedDescription
        }
    }

    func load_rules() async throws -> RuleBrowser {
        guard let runtime, has_live_core else { throw CancellationError() }
        let revision = rules_revision
        let rules = try await runtime.api.rules()
        try Task.checkCancellation()
        guard self.runtime?.process === runtime.process, revision == rules_revision else { throw CancellationError() }
        rule_count = rules.count
        return RuleBrowser(rules)
    }

    private func invalidate_rules() {
        rule_count = nil
        rules_revision += 1
    }

    private func commit(_ proposed: SavedState) throws {
        try files.save_state(proposed)
        if proposed.settings.icon != saved.settings.icon {
            files.sync_dock_icon(proposed.settings.icon)
        }
        let sidebar = proposed.settings.sidebar
        if sidebar.hidden.contains(selection), !settings.sidebar.hidden.contains(selection) {
            selection = sidebar.visible.first ?? .overview
        }
        let subscriptions_changed = saved.subscriptions != proposed.subscriptions
        saved = proposed
        if has_live_core { active_name = saved.active?.name }
        if subscriptions_changed {
            refresh_failures = refresh_failures.filter { revision, _ in
                saved.subscriptions.contains { $0.revision == revision && ($0.refresh_interval_hours ?? 0) > 0 }
            }
            schedule_auto_refresh()
        }
    }

    // General preferences can change while a configuration transaction awaits
    // the core or the proxy helper. Only commit the fields owned by that transaction.
    private func commit_configuration(_ candidate: SavedState) throws {
        var next = candidate
        next.core_was_running = saved.core_was_running
        next.settings = saved.settings
        next.settings.overrides = candidate.settings.overrides
        next.settings.system_proxy_bypasses = candidate.settings.system_proxy_bypasses
        try commit(next)
    }

    private func install_subscription(_ next: Subscription, yaml: String, replacing old: Subscription?) async throws {
        var candidate = saved
        candidate.install(next)
        try await files.cache(yaml, for: next)
        do {
            if candidate.active_id == next.id {
                try await apply(candidate, upstream: yaml)
            } else {
                try commit_configuration(candidate)
            }
        } catch {
            files.cleanup(next)
            throw error
        }
        if let old { files.cleanup(old) }
        record("Saved subscription " + next.name)
    }

    private func check_runtime(_ expected: Runtime) throws {
        guard runtime?.process === expected.process, expected.process.is_running else {
            throw ClashyError("The Clash core stopped during the update.")
        }
    }

    private func apply(_ candidate: SavedState, upstream: String? = nil, mode_change: RoutingMode? = nil) async throws {
        guard let runtime else {
            _ = try await files.compile(candidate, upstream: upstream, port: 1, secret: "")
            try commit_configuration(candidate)
            return
        }
        let yaml: String
        if let mode_change {
            yaml = try await Configuration.setting_mode(mode_change, in: runtime.yaml)
        } else {
            yaml = try await files.compile(candidate, upstream: upstream, port: runtime.api.port, secret: runtime.api.secret)
        }
        try check_runtime(runtime)
        let old_status = status
        var expected = runtime
        var restarting = false
        var changed_proxy = false
        do {
            // A full reload can reset manual proxy selections.
            if let mode_change {
                try await runtime.api.set_mode(mode_change)
            } else {
                cancel_latency_tests()
                groups_revision += 1
                if runtime.tunnel == nil {
                    try await runtime.api.reload(yaml)
                } else if await Configuration.can_reuse_tun(runtime.yaml, yaml) {
                    try await runtime.api.reload(Configuration.setting_tun(true, in: yaml))
                } else {
                    // ReCreateTun closes a changed listener's inherited socket.
                    // Bind a fresh socket at launch, never replay its old number.
                    restarting = true
                    await stop_core(replacing: true)
                    let tunnel = try await reserve_tun()
                    try await relaunch(runtime, yaml: yaml, overrides: candidate.settings.overrides, tunnel: tunnel)
                    guard let replacement = self.runtime else { throw ClashyError("The new core stopped.") }
                    expected = replacement
                }
            }
            let current = try await expected.api.status()
            try await expected.tunnel?.verify(expected.api)
            try check_runtime(expected)
            if let mode_change, current.mode != mode_change { throw ClashyError("The Clash core did not apply the routing mode.") }
            try current.validate_listener_overrides(candidate.settings.overrides)
            if system_proxy_on { try current.validate_local_proxy_access() }
            if system_proxy_on && (
                current.ports != old_status?.ports ||
                current.authentication != old_status?.authentication ||
                current.local_proxy_host != old_status?.local_proxy_host
            ) {
                changed_proxy = true
                try await restore_system_proxy()
                try await enable_system_proxy(current)
            }
            try await files.write_config(yaml)
            // Only undo a successful atomic replacement. Disk errors must not
            // prevent the outer transaction from restoring the live proxy.
            do {
                try check_runtime(expected)
                try commit_configuration(candidate)
            } catch {
                try await files.write_config(runtime.yaml)
                throw error
            }
            self.runtime?.yaml = yaml
            status = current
            if let mode_change {
                record("Routing mode changed to " + mode_change.title)
                return
            }
            invalidate_rules()
            await refresh_groups(restoring_selections: true)
        } catch {
            guard restarting || self.runtime?.process === runtime.process else { throw error }
            do {
                let previous_mode = mode_change == nil ? nil : old_status?.mode
                if runtime.tunnel != nil {
                    try await restore_tunnel(runtime, previous_mode: previous_mode, restarting: restarting)
                    if changed_proxy, let status {
                        try await restore_system_proxy()
                        try await enable_system_proxy(status)
                    }
                } else {
                    try await restore_configuration(runtime, previous_mode: previous_mode, restore_proxy: changed_proxy)
                }
            } catch let rollback {
                throw ClashyError("\(error.localizedDescription) Restoring the previous configuration also failed. \(rollback.localizedDescription)")
            }
            throw error
        }
    }

    private func restore_tunnel(_ previous: Runtime, previous_mode: RoutingMode?, restarting: Bool) async throws {
        if !restarting {
            do {
                try await restore_configuration(previous, previous_mode: previous_mode, restore_proxy: false)
                return
            } catch {
                if previous.tunnel?.lost == true {
                    try await recover_proxy(previous, after: error)
                    return
                }
            }
        }
        await stop_core(replacing: true)
        do {
            let tunnel = try await reserve_tun()
            try await relaunch(previous, tunnel: tunnel)
        } catch {
            try await recover_proxy(previous, after: error)
        }
    }

    // Replay the accepted bytes. Recompiling could run nondeterministic scripts again.
    private func restore_configuration(_ running: Runtime, previous_mode: RoutingMode?, restore_proxy: Bool) async throws {
        if let previous_mode {
            try await running.api.set_mode(previous_mode)
        } else if let session = running.tunnel {
            try await session.verify(running.api)
            try await running.api.reload(Configuration.setting_tun(true, in: running.yaml))
        } else {
            try await running.api.reload(running.yaml)
        }
        let restored = try await running.api.status()
        try await running.tunnel?.verify(running.api)
        try check_runtime(running)
        status = restored
        if restore_proxy {
            try await restore_system_proxy()
            try await enable_system_proxy(restored)
        }
        if previous_mode == nil {
            invalidate_rules()
            await refresh_groups(restoring_selections: true)
        }
    }

    private func tunnel_lost(_ id: UUID) async {
        guard runtime?.tunnel?.id == id else { return }
        tun_phase = .stopping
        await wait_until_idle()
        guard !shutting_down, let active = runtime, active.tunnel?.id == id else { return }
        await perform("Couldn’t restore ordinary proxy service") { [self] in
            try await disable_tun(active)
            if tun_error == nil {
                report_tun_error("The TUN helper disconnected or the network interface changed.")
            }
        }
    }

    private func reserve_tun() async throws -> (TunSession, FileHandle) {
        let session: TunSession
        do { session = try TunSession { [weak self] id in await self?.tunnel_lost(id) } }
        catch {
            tun_error = error.localizedDescription
            throw error
        }
        tun_phase = .starting
        do { return (session, try await session.reserve()) }
        catch {
            tun_error = error.localizedDescription
            await release_tun(session)
            throw error
        }
    }

    private func report_tun_error(_ message: String) {
        let details = pending_tun_notice == nil ? message : [tun_error, message].compactMap { $0 }.joined(separator: "\n")
        tun_error = details
        record("TUN is off. " + message)
        guard !shutting_down else { return }
        // Defer delivery until the ordinary core and its independent system
        // proxy have recovered, including when no workspace window is open.
        pending_tun_notice = AppNotice(
            title: "TUN is off",
            message: "\(details) Apps that rely on TUN may connect directly. Turn on TUN to retry.",
            kind: .tun_failure
        )
    }

    private func release_tun(_ session: TunSession, stopping process: CoreProcess? = nil) async {
        tun_phase = .stopping
        do { try await session.end() }
        catch { report_tun_error("Couldn’t confirm helper cleanup. " + error.localizedDescription) }
        await process?.stop()
        do { try await session.verify_closed() }
        catch { report_tun_error("Couldn’t confirm tunnel cleanup. " + error.localizedDescription) }
        tun_phase = .off
    }

    private func disable_tun(_ active: Runtime) async throws {
        guard let session = active.tunnel else { return }
        tun_phase = .stopping
        do {
            try await session.end()
            try await active.api.disable_tun()
            let current = try await active.api.status()
            try check_runtime(active)
            try current.validate_listener_overrides(settings.overrides)
            if system_proxy_on { try current.validate_local_proxy_access() }
            try await session.verify_closed()
            try check_runtime(active)
            runtime?.tunnel = nil
            status = current
            tun_phase = .off
            record("Stopped TUN")
        } catch {
            try await recover_proxy(active, after: error)
        }
    }

    // Do not consult startup preferences or a newly selected binary here.
    // Recovery replays the accepted configuration without running scripts.
    private func recover_proxy(_ previous: Runtime, after failure: Error) async throws {
        await stop_core(replacing: true)
        guard !shutting_down else { throw CancellationError() }
        do {
            try await relaunch(previous)
            report_tun_error(failure.localizedDescription)
        } catch {
            phase = .failed
            try await restore_system_proxy()
            throw ClashyError("\(failure.localizedDescription) The ordinary proxy also failed to restart. \(error.localizedDescription)")
        }
    }

    private func relaunch(_ previous: Runtime, yaml: String? = nil, overrides: CoreOverrides? = nil,
                          tunnel: (TunSession, FileHandle)? = nil) async throws {
        try await run_core(binary: previous.process.binary, port: previous.api.port, secret: previous.api.secret,
                           yaml: yaml ?? previous.yaml, overrides: overrides ?? settings.overrides, tunnel: tunnel)
        if yaml == nil { await refresh_groups(restoring_selections: true) }
    }

    private func start() async throws {
        guard let binary = core_path, let active = saved.active else {
            throw ClashyError("Choose a Clash core executable and add a subscription to get started.")
        }
        phase = .starting
        live_error = nil
        tun_error = nil
        record("Starting Clash with " + active.name)
        do {
            let reserved_port = try LoopbackPort()
            let port = reserved_port.number
            let secret = UUID().uuidString + UUID().uuidString
            let yaml = try await files.compile(saved, port: port, secret: secret)
            guard !shutting_down else { throw CancellationError() }
            if settings.enable_tun_on_start == true {
                do {
                    let tunnel = try await reserve_tun()
                    try await run_core(binary: binary, port: port, secret: secret, yaml: yaml,
                                       overrides: settings.overrides, tunnel: tunnel, reservation: reserved_port)
                } catch {
                    guard !shutting_down else { throw CancellationError() }
                    report_tun_error(error.localizedDescription)
                }
            }
            if runtime == nil {
                try await run_core(binary: binary, port: port, secret: secret, yaml: yaml,
                                   overrides: settings.overrides, reservation: reserved_port)
            }
            await refresh_groups(restoring_selections: true)
            if !shutting_down, settings.enable_proxy_on_start, let status {
                do { try await enable_system_proxy(status) } catch { present("Couldn’t enable the system proxy", error) }
            }
        } catch {
            await stop_core()
            if shutting_down { return }
            phase = .failed
            throw error
        }
    }

    private func run_core(binary: String, port: UInt16, secret: String, yaml: String, overrides: CoreOverrides,
                          tunnel: (TunSession, FileHandle)? = nil, reservation: LoopbackPort? = nil) async throws {
        phase = .starting
        tun_phase = tunnel == nil ? .off : .starting
        do {
            guard !shutting_down else { throw CancellationError() }
            let staged = tunnel == nil ? yaml : try await Configuration.setting_tun(false, in: yaml)
            try await files.write_config(staged)
            guard !shutting_down else { throw CancellationError() }
            try reservation?.release()
            let startup_time = Date.now
            let process = try CoreProcess(binary: binary, files: files, log: log, tunnel: tunnel?.1) { [weak self] process in
                await self?.core_exited(process)
            }
            let api = CoreAPI(port: port, secret: secret)
            runtime = Runtime(process: process, api: api, tunnel: tunnel?.0, yaml: yaml)
            try tunnel?.1.close()
            let deadline = ContinuousClock.now + .seconds(45)
            var handshake: CoreVersion?
            while !shutting_down, process.is_running, ContinuousClock.now < deadline {
                handshake = try? await api.version()
                if handshake != nil { break }
                try await Task.sleep(for: .milliseconds(250))
            }
            guard !shutting_down else { throw CancellationError() }
            guard let handshake, process.is_running else {
                let last = log.entries.last(where: { $0.time >= startup_time })?.message
                throw ClashyError(last ?? "The Clash core did not open its local controller. Check the Logs view for details.")
            }
            var current = try await api.status()
            try current.validate_listener_overrides(overrides)
            if let (session, _) = tunnel {
                try await session.activate(api, overrides: overrides)
                current = try await api.status()
                try current.validate_listener_overrides(overrides)
                try await files.write_config(yaml)
                guard !session.lost else { throw ClashyError("The TUN helper disconnected.") }
                tun_phase = .on
                tun_error = nil
                pending_tun_notice = nil
            }
            if system_proxy_on { try current.validate_local_proxy_access() }
            guard !shutting_down else { throw CancellationError() }
            guard process.is_running else { throw ClashyError("The Clash core exited during startup.") }
            version = handshake.version
            status = current
            active_name = saved.active?.name
            phase = .running
            update_live_monitoring()
        } catch {
            if let (session, handle) = tunnel, runtime == nil {
                try? handle.close()
                await release_tun(session)
            }
            await stop_core()
            throw error
        }
    }

    private func stop(restore_proxy: Bool) async throws {
        if restore_proxy && system_proxy_on { try await restore_system_proxy() }
        await stop_core()
        record("Stopped Clash")
    }

    private func stop_core(replacing: Bool = false) async {
        if replacing { replacing_core = true }
        guard phase == .starting || phase == .running else { return }
        phase = .stopping
        if let runtime {
            detach()
            if let session = runtime.tunnel {
                await release_tun(session, stopping: runtime.process)
            } else {
                await runtime.process.stop()
            }
        }
        try? FileManager.default.removeItem(at: files.config)
        phase = .stopped
    }

    private func detach() {
        cancel_latency_tests()
        runtime?.api.invalidate()
        runtime = nil
        update_live_monitoring()
        version = nil
        status = nil
        groups = []
        proxy_targets = [:]
        invalidate_rules()
        downloaded = 0
        uploaded = 0
        active_name = nil
        live_error = nil
    }

    private func enable_system_proxy(_ status: CoreStatus, bypasses: [String]? = nil) async throws {
        guard let process = runtime?.process, process.is_running else {
            throw ClashyError("Start the Clash core before enabling the system proxy.")
        }
        guard let ports = status.ports else {
            throw ClashyError("Enable a mixed, HTTP, or SOCKS port in Clash settings first.")
        }
        guard let host = status.local_proxy_host else {
            throw ClashyError("The configured proxy listens on a specific LAN address. Set bind-address to a loopback address or a wildcard to use the system proxy.")
        }
        guard status.authentication?.isEmpty != false else {
            throw ClashyError("The configured local proxy requires authentication. Remove that requirement or configure the system proxy manually.")
        }
        try status.validate_local_proxy_access()
        defer { system_proxy_on = system_proxy.has_pending_changes }
        do {
            try await system_proxy.enable(ports, host: host, bypasses: bypasses ?? settings.bypasses)
            guard runtime?.process === process, process.is_running else {
                throw ClashyError("The Clash core stopped while enabling the system proxy.")
            }
        } catch {
            try? await system_proxy.restore()
            throw error
        }
    }

    private func restore_system_proxy() async throws {
        defer { system_proxy_on = system_proxy.has_pending_changes }
        try await system_proxy.restore()
    }

    private func core_exited(_ process: CoreProcess) async {
        guard has_live_core, runtime?.process === process else { return }
        if let active = runtime, active.tunnel != nil {
            tun_phase = .stopping
            await wait_until_idle()
            guard !shutting_down, runtime?.process === process else { return }
            await perform("Couldn’t recover after the Clash core exited") { [self] in
                try await recover_proxy(active, after: ClashyError("The Clash core exited while TUN was active."))
            }
            return
        }
        detach()
        phase = .stopping
        await wait_until_idle()
        try? FileManager.default.removeItem(at: files.config)
        defer { phase = .failed }
        guard !shutting_down else { return }
        do {
            try await restore_system_proxy()
            notice_channel.continuation.yield(AppNotice(
                title: "The Clash core stopped unexpectedly",
                message: "Check the Logs view for details.", kind: .core_exit
            ))
        } catch {
            notice_channel.continuation.yield(AppNotice(
                title: "The Clash core stopped and the system proxy is still enabled",
                message: error.localizedDescription, kind: .core_exit
            ))
        }
    }

    private func update_live_monitoring() {
        guard workspace_visible, has_live_core, let source = runtime else {
            for job in monitor_jobs { job.cancel() }
            monitor_jobs.removeAll()
            connections = []
            connection_sample_time = nil
            traffic = TrafficSample(up: 0, down: 0)
            return
        }
        guard monitor_jobs.isEmpty else { return }
        monitor_jobs.append(Task { [weak self] in
            while !Task.isCancelled {
                if let self { await refresh_connections(source) }
                try? await Task.sleep(for: .seconds(2))
            }
        })
        monitor_jobs.append(Task { [weak self] in
            await self?.receive_traffic(source)
        })
    }

    private func receive_traffic(_ source: Runtime) async {
        let decoder = JSONDecoder()
        while !Task.isCancelled, runtime?.process === source.process {
            do {
                let stream = try await source.api.traffic_stream()
                defer { stream.task.cancel() }
                for try await line in stream.lines {
                    if Task.isCancelled || runtime?.process !== source.process { return }
                    if let sample = try? decoder.decode(TrafficSample.self, from: Data(line.utf8)) {
                        traffic = sample
                    }
                }
            } catch {
                if !Task.isCancelled { traffic = TrafficSample(up: 0, down: 0) }
            }
            try? await Task.sleep(for: .seconds(1))
        }
    }

    private func refresh_connections(_ source: Runtime) async {
        // A snapshot requested before a close may still contain the closed connections.
        let revision = connections_revision
        do {
            let result = try await source.api.connections()
            guard !Task.isCancelled, runtime?.process === source.process, revision == connections_revision else { return }
            let now = ContinuousClock.now
            var next = result.connections ?? []
            if let sample_time = connection_sample_time, !connections.isEmpty, !next.isEmpty {
                let elapsed = sample_time.duration(to: now).components
                let seconds = Double(elapsed.seconds) + Double(elapsed.attoseconds) / 1e18
                Connection.measure_rates(&next, since: connections, over: seconds)
            }
            connection_sample_time = now
            connections = next
            downloaded = result.downloadTotal
            uploaded = result.uploadTotal
            live_error = nil
        } catch {
            if !Task.isCancelled, runtime?.process === source.process { live_error = error.localizedDescription }
        }
    }

    // Once the controller can have accepted a mutation, the caller (including
    // a Shortcut) must not cancel its commit or the requests that undo it.
    private func run_exclusively(_ work: @escaping @MainActor () async throws -> Void) async throws {
        guard storage_available else { throw ClashyError("Clashy’s data is unavailable.") }
        guard !is_busy, !shutting_down else { throw ClashyError("Clashy is busy. Try again in a moment.") }
        try Task.checkCancellation()
        let task = Task { @MainActor in
            defer {
                operation = nil
                if !shutting_down { replacing_core = false }
                if let pending_tun_notice, !shutting_down { notice_channel.continuation.yield(pending_tun_notice) }
                pending_tun_notice = nil
            }
            guard !shutting_down else { throw CancellationError() }
            do { try await work() } catch {
                if !shutting_down { record(error.localizedDescription) }
                throw error
            }
        }
        operation = task
        try await task.value
    }

    @discardableResult
    private func perform(_ title: String, _ work: @escaping @MainActor () async throws -> Void) async -> Bool {
        guard !is_busy, !shutting_down, storage_available else { return false }
        do {
            try await run_exclusively(work)
            return true
        } catch {
            if !shutting_down { present(title, error) }
            return false
        }
    }

    private func record(_ line: String) {
        log.append([LogEntry(output: line)])
    }

    private func present(_ title: String, _ error: Error) {
        notice_channel.continuation.yield(AppNotice(title: title, message: error.localizedDescription))
    }
}
