import AppKit
import ClashyShared
import AppIntents
import SwiftUI
import UserNotifications

@main
enum ClashyEntry {
    @MainActor static func main() {
        umask(0o077)
        let arguments = CommandLine.arguments
        if arguments.count == 6, arguments[1] == "--tun-core", let parent = pid_t(arguments[2]) {
            exit(clashy.run_tun_core(parent, arguments[3], arguments[4], arguments[5]))
        }
        if arguments.count == 4, arguments[1] == "--compile-config" {
            exit(Helper.compile(input: arguments[2], output: arguments[3]))
        }
        ClashyApp.main()
    }
}

@MainActor
final class AppDelegate: NSObject, NSApplicationDelegate {
    let model = AppModel()
    lazy var menu_bar = MenuBarController(model: model)
    private var dock_update_pending = false
    private var terminating = false
    private var tun_warning: NSAlert?

    func applicationDidFinishLaunching(_ notification: Notification) {
        UNUserNotificationCenter.current().delegate = self
        // As of macOS 27.3, a late mouse entry after menu dismissal could leave
        // AppKit tracking background mouse movement for the entire app.
        // Workaround this bug by discarding mouse-entry events for windows
        // that are hidden and at the popup-menu window level.
        _ = NSEvent.addLocalMonitorForEvents(matching: .mouseEntered) { event in
            if let window = event.window, !window.isVisible, window.level == .popUpMenu {
                return nil
            }
            return event
        }

        NotificationCenter.default.addObserver(self, selector: #selector(window_will_close),
                                               name: NSWindow.willCloseNotification, object: nil)
        NotificationCenter.default.addObserver(self, selector: #selector(window_became_key),
                                               name: NSWindow.didBecomeKeyNotification, object: nil)
        NotificationCenter.default.addObserver(self, selector: #selector(update_workspace_visibility),
                                               name: NSWindow.didChangeOcclusionStateNotification, object: nil)
        update_workspace_visibility(notification)
        Task { await present_notices() }
        Task { await menu_bar.observe_status() }
        let startup = Task {
            await offer_helper_update()
            await model.launch()
            return model
        }
        // A shortcut can launch Clashy while the core is still starting.
        AppDependencyManager.shared.add(dependency: { await startup.value })
    }

    private func offer_helper_update() async {
        guard model.storage_available, ProxyHelperInstaller.script_url != nil,
              let helper = ProxyHelperInstallation.current, helper.update == .required else { return }
        let alert = NSAlert()
        alert.icon = model.settings.icon.image
        alert.messageText = "Update the proxy helper?"
        let version = helper.version.map { " (\($0))" } ?? ""
        alert.informativeText = "Clashy can’t use the installed proxy helper\(version). If you skip this update, macOS may ask you to authorize proxy changes."
        alert.addButton(withTitle: "Update…")
        alert.addButton(withTitle: "Not Now").keyEquivalent = "\u{1b}"
        if await present(alert) == .alertFirstButtonReturn {
            await model.manage_proxy_helper(.update)
        }
    }

    // One presenter for all scenes, including sheets and menu-bar-only sessions.
    private func present_notices() async {
        for await notice in model.notices {
            switch notice.kind {
            case .alert:
                break
            case .refresh(let id):
                _ = await notify(notice, identifier: "refresh-\(id)")
                continue
            case .core_exit:
                // Keep the existing warning if macOS can't deliver notifications.
                if await notify(notice, identifier: "core-exit") { continue }
            case .tun_failure:
                if !terminating, !(await notify(notice, identifier: "tun-failure")), !terminating {
                    show_tun_warning(notice)
                }
                continue
            }
            let alert = NSAlert()
            alert.icon = model.settings.icon.image
            alert.messageText = notice.title
            alert.informativeText = notice.message
            _ = await present(alert)
        }
    }

    // A menu-bar-only launch has no window to host a sheet. Keep the
    // warning modeless so denied notifications never block the next action.
    private func show_tun_warning(_ notice: AppNotice) {
        dismiss_tun_warning()
        let alert = NSAlert()
        alert.icon = model.settings.icon.image
        alert.messageText = notice.title
        alert.informativeText = notice.message
        let dismiss = alert.addButton(withTitle: "OK")
        alert.layout()
        dismiss.target = self
        dismiss.action = #selector(dismiss_tun_warning)
        tun_warning = alert
        alert.window.center()
        NSApp.activate()
        alert.window.makeKeyAndOrderFront(nil)
    }

    @objc private func dismiss_tun_warning() {
        tun_warning?.window.orderOut(nil)
        tun_warning = nil
    }

    private func notify(_ notice: AppNotice, identifier: String) async -> Bool {
        let center = UNUserNotificationCenter.current()
        do {
            guard try await center.requestAuthorization(options: .alert) else { return false }
            let content = UNMutableNotificationContent()
            content.title = notice.title
            content.body = notice.message
            try await center.add(UNNotificationRequest(identifier: identifier, content: content, trigger: nil))
            return true
        } catch {
            return false
        }
    }

    private func present(_ alert: NSAlert) async -> NSApplication.ModalResponse {
        let parent = NSApp.keyWindow ?? NSApp.mainWindow
            ?? NSApp.orderedWindows.first { $0.isVisible && $0.canBecomeMain }
        if var window = parent, window.isVisible {
            while let sheet = window.attachedSheet { window = sheet }
            return await alert.beginSheetModal(for: window)
        }
        NSApp.activate()
        return alert.runModal()
    }

    func applicationDidBecomeActive(_ notification: Notification) {
        Task { model.refresh_login_status() }
    }

    func applicationShouldHandleReopen(_ sender: NSApplication, hasVisibleWindows: Bool) -> Bool {
        // Restore the tile before SwiftUI opens the window from the Dock or Spotlight.
        model.set_dock_visible(true, refresh_icon: true)
        if !hasVisibleWindows, let open_window = menu_bar.open_window {
            open_window(id: "main")
            return false
        }
        return true
    }

    @objc private func update_workspace_visibility(_ notification: Notification) {
        // The menu bar and Settings don't display traffic or connections.
        model.workspace_visible = NSApp.windows.contains {
            $0.identifier?.rawValue == "main" && $0.occlusionState.contains(.visible)
        }
    }

    func update_dock_visibility() {
        guard !dock_update_pending else { return }
        dock_update_pending = true
        // Changing the activation policy during a SwiftUI window update can reenter the scene graph.
        DispatchQueue.main.async { [weak self] in
            guard let self else { return }
            dock_update_pending = false
            apply_dock_visibility()
        }
    }

    private func apply_dock_visibility() {
        let visible = NSApp.windows.contains { $0.isVisible && $0.canBecomeKey && !$0.isFloatingPanel }
        let hide = model.settings.show_menu_bar && model.settings.hide_dock_when_closed && !visible
        model.set_dock_visible(!hide)
    }

    @objc private func window_will_close(_ notification: Notification) {
        update_dock_visibility()
    }

    @objc private func window_became_key(_ notification: Notification) {
        update_dock_visibility()
    }

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool {
        !model.settings.keeps_running_without_windows
    }

    private func confirm_quit(_ warning: AppNotice) -> Bool {
        let alert = NSAlert()
        alert.alertStyle = .warning
        alert.messageText = warning.title
        alert.informativeText = warning.message
        alert.addButton(withTitle: "Cancel")
        alert.addButton(withTitle: "Quit Anyway").hasDestructiveAction = true
        NSApp.activate()
        return alert.runModal() == .alertSecondButtonReturn
    }

    func applicationShouldTerminate(_ sender: NSApplication) -> NSApplication.TerminateReply {
        guard !terminating else { return .terminateLater }
        terminating = true
        Task {
            let ready = await model.shutdown(confirm_quit: confirm_quit)
            terminating = false
            sender.reply(toApplicationShouldTerminate: ready)
        }
        return .terminateLater
    }
}

extension AppDelegate: UNUserNotificationCenterDelegate {
    nonisolated func userNotificationCenter(
        _ center: UNUserNotificationCenter, willPresent notification: UNNotification
    ) async -> Int {
        let options: UNNotificationPresentationOptions = [.banner, .list]
        return Int(options.rawValue)
    }

    nonisolated func userNotificationCenter(
        _ center: UNUserNotificationCenter, didReceive response: UNNotificationResponse
    ) async {
        guard response.actionIdentifier == UNNotificationDefaultActionIdentifier else { return }
        let section: WorkspaceSection = response.notification.request.identifier == "core-exit" ? .logs : .subscriptions
        await MainActor.run {
            model.selection = section
            menu_bar.show_main()
        }
    }
}

extension AppModel {
    func set_dock_visible(_ visible: Bool, refresh_icon: Bool = false) {
        let policy: NSApplication.ActivationPolicy = visible ? .regular : .accessory
        if NSApp.activationPolicy() != policy {
            guard NSApp.setActivationPolicy(policy) else { return }
        } else if !refresh_icon {
            return
        }
        if visible {
            // The Dock can recreate the tile with the bundle icon when we return to .regular.
            DispatchQueue.main.async { [self] in
                guard NSApp.activationPolicy() == .regular else { return }
                apply_dock_icon()
            }
        }
    }

    func apply_dock_icon() {
        let icon = settings.icon
        NSApp.applicationIconImage = icon == .default ? nil : icon.image
    }
}

struct ClashyApp: App {
    @NSApplicationDelegateAdaptor(AppDelegate.self) private var delegate
    @Environment(\.openWindow) private var open_window
    @Environment(\.openSettings) private var open_settings
    private static let github_url = URL(string: "https://github.com/kya8/clashy")!

    var body: some Scene {
        let settings = delegate.model.settings
        let minimized = settings.launch_minimized == true
        Window("Clashy", id: "main") {
            WorkspaceView(show_about_panel: show_about_panel)
                .environment(delegate.model)
                .tint(.blue)
                .frame(minWidth: 780, minHeight: 535)
                .task {
                    _ = try? await UNUserNotificationCenter.current().requestAuthorization(options: .alert)
                }
        }
        // Removing the title in the view can restart mouse tracking as the window closes.
        .windowToolbarStyle(.unified(showsTitle: false))
        .defaultSize(width: 1040, height: 700)
        .defaultLaunchBehavior(minimized ? .suppressed : .presented)
        .restorationBehavior(minimized ? .disabled : .automatic)
        .onChange(of: settings.show_menu_bar && settings.hide_dock_when_closed, initial: true) {
            // The menu must be usable before either window has appeared.
            delegate.menu_bar.open_window = open_window
            delegate.menu_bar.open_settings = open_settings
            delegate.update_dock_visibility()
        }
        .onChange(of: delegate.model.settings.appearance, initial: true) { _, appearance in
            NSApp.appearance = switch appearance {
            case .system: nil
            case .light: NSAppearance(named: .aqua)
            case .dark: NSAppearance(named: .darkAqua)
            }
        }
        .onChange(of: delegate.model.settings.icon, initial: true) {
            delegate.model.apply_dock_icon()
        }
        .commands {
            CommandGroup(replacing: .appInfo) {
                Button("About Clashy", action: show_about_panel)
            }
            CommandGroup(replacing: .help) {
                Button("Clashy Help", action: show_help)
                    .keyboardShortcut("?")
            }
            CoreCommands(model: delegate.model)
        }

        Settings {
            SettingsView()
                .environment(delegate.model)
                .tint(.blue)
        }
    }

    private func show_about_panel() {
        func line(_ keys: String...) -> String {
            keys.compactMap { Bundle.main.object(forInfoDictionaryKey: $0) as? String }
                .joined(separator: " · ")
        }
        let revision = line("ClashyVersion", "ClashyCommitDate")
        let build = line("ClashyBuildType", "ClashyBuildConfiguration")
        let credits = NSMutableAttributedString(string: "\(build)\n", attributes: [
            .foregroundColor: NSColor.secondaryLabelColor
        ])
        credits.append(NSAttributedString(string: "Clashy on GitHub", attributes: [
            .link: Self.github_url
        ]))
        let paragraph = NSMutableParagraphStyle()
        paragraph.alignment = .center
        paragraph.paragraphSpacing = 4
        credits.addAttributes([
            .font: NSFont.systemFont(ofSize: NSFont.smallSystemFontSize),
            .paragraphStyle: paragraph
        ], range: NSRange(location: 0, length: credits.length))
        NSApp.orderFrontStandardAboutPanel(options: [
            .applicationIcon: delegate.model.settings.icon.image,
            .applicationVersion: revision,
            .version: "",
            .credits: credits
        ])
    }

    private func show_help() {
        let alert = NSAlert()
        alert.icon = delegate.model.settings.icon.image
        alert.messageText = "Clashy Help"
        alert.informativeText = "Clashy’s documentation is available on GitHub."
        alert.addButton(withTitle: "Open GitHub")
        alert.addButton(withTitle: "Cancel")
        if alert.runModal() == .alertFirstButtonReturn {
            NSWorkspace.shared.open(Self.github_url)
        }
    }
}

private struct CoreCommands: Commands {
    let model: AppModel

    var body: some Commands {
        CommandMenu("Clash") {
            Button(model.core_action_title) {
                Task { await model.toggle_core() }
            }
            .keyboardShortcut("r", modifiers: [.command, .shift])
            .disabled(model.is_busy || !model.ready_to_start)
            Button(model.system_proxy_on ? "Turn Off System Proxy" : "Turn On System Proxy") {
                Task { await model.toggle_system_proxy() }
            }
            .disabled(!model.can_change_proxy)
            Button(model.tun_action) { [enable = model.tun_phase == .off] in
                Task { await model.set_tun(enable) }
            }
                .disabled(!model.has_live_core || model.is_busy)
        }
    }
}
