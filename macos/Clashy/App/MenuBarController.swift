import AppKit
import Observation
import SwiftUI

@MainActor
final class MenuBarController: NSObject, NSMenuDelegate {
    let model: AppModel
    var open_window: OpenWindowAction?
    var open_settings: OpenSettingsAction?

    private var item: NSStatusItem?
    private var visibility: NSKeyValueObservation?

    init(model: AppModel) {
        self.model = model
    }

    func observe_status() async {
        // Keep observing while the workspace and Settings are both closed.
        let states = Observations { [model] in
            (model.settings.show_menu_bar, model.settings.icon, model.phase, model.system_proxy_on, model.tun_phase)
        }
        for await (visible, icon, phase, proxy, tun) in states {
            guard visible else {
                visibility = nil
                if let item { NSStatusBar.system.removeStatusItem(item) }
                item = nil
                continue
            }
            if item == nil { install_item() }
            guard let button = item?.button else { continue }
            button.image = StatusMenuIcon.image(icon, running: phase == .running, proxy: proxy, tun: tun == .on)
            button.setAccessibilityLabel("Clashy, \(model.menu_status)")
            button.toolTip = model.menu_status
        }
    }

    private func install_item() {
        let item = NSStatusBar.system.statusItem(withLength: NSStatusItem.variableLength)
        self.item = item
        item.behavior = .removalAllowed
        item.isVisible = true
        item.button?.target = self
        item.button?.action = #selector(clicked)
        item.button?.sendAction(on: [.leftMouseUp, .rightMouseUp])
        visibility = item.observe(\.isVisible, options: [.new]) { [weak self] _, change in
            guard change.newValue == false else { return }
            Task { @MainActor in
                guard let self, self.item?.isVisible == false else { return }
                self.model.change_preferences { $0.show_menu_bar = false }
                self.model.set_dock_visible(true)
            }
        }
    }

    @objc private func clicked(_ button: NSStatusBarButton) {
        let event = NSApp.currentEvent
        if event?.type == .rightMouseUp || event?.modifierFlags.contains(.control) == true {
            guard let item, item.menu == nil else { return }
            // Use the current snapshot immediately and pick up provider changes on demand.
            Task { await model.refresh_groups() }
            // Temporarily use the status item's own menu positioning and tracking.
            let menu = make_menu()
            menu.delegate = self
            item.menu = menu
            button.performClick(nil)
        } else {
            show_main()
        }
    }

    private func make_menu() -> NSMenu {
        let menu = NSMenu()
        menu.autoenablesItems = false
        menu.addItem(withTitle: model.menu_status, action: nil, keyEquivalent: "").isEnabled = false
        if let name = model.saved.active?.name {
            menu.addItem(withTitle: name, action: nil, keyEquivalent: "").isEnabled = false
        }
        menu.addItem(.separator())
        menu.command("Open Clashy") { [weak self] in self?.show_main() }
        menu.command("Settings…", key: ",") { [weak self] in self?.show_settings() }
        menu.addItem(.separator())
        menu.command(model.core_action_title, enabled: !model.is_busy && model.ready_to_start) { [model] in
            Task { await model.toggle_core() }
        }
        menu.command(model.system_proxy_on ? "Turn Off System Proxy" : "Turn On System Proxy",
                     enabled: !model.is_busy && model.can_change_proxy) { [model] in
            Task { await model.toggle_system_proxy() }
        }
        let enable_tun = model.tun_phase == .off
        menu.command(model.tun_action, enabled: !model.is_busy && model.has_live_core) { [model] in
            Task { await model.set_tun(enable_tun) }
        }
        menu.addItem(.separator())
        let running = !model.is_busy && model.has_live_core
        let modes = menu.submenu("Routing Mode", enabled: running)
        for mode in RoutingMode.allCases {
            modes.command(mode.title, checked: model.status?.mode == mode) { [model] in
                Task { await model.choose_routing_mode(mode) }
            }
        }
        let subscriptions = menu.submenu("Subscriptions", enabled: !model.is_busy && !model.saved.subscriptions.isEmpty)
        for subscription in model.saved.subscriptions {
            let id = subscription.id
            subscriptions.command(subscription.name, checked: model.saved.active_id == id) { [model] in
                Task { await model.activate_subscription(id) }
            }
        }
        let proxies = menu.submenu("Proxies", enabled: running && model.groups.contains(where: \.is_selector))
        proxies.delegate = self
        menu.addItem(.separator())
        menu.command("Quit Clashy", key: "q") { NSApp.terminate(nil) }
        return menu
    }

    // Build only the proxy submenu being opened. Large subscriptions often
    // repeat the same hundreds of endpoints across many groups.
    func menuNeedsUpdate(_ menu: NSMenu) {
        guard let parent = menu.supermenu else { return }
        menu.removeAllItems()
        if parent === item?.menu {
            for group in model.groups where group.is_selector {
                menu.submenu(group.name, enabled: !model.is_busy && !group.all.isEmpty).delegate = self
            }
        } else if let group = model.groups.first(where: { $0.name == menu.title && $0.is_selector }) {
            let subscription = model.saved.active_id
            for name in group.all {
                menu.command(name, enabled: !model.is_busy, checked: group.now == name) { [model] in
                    Task {
                        guard model.saved.active_id == subscription else { return }
                        await model.choose_proxy(name, group: group)
                    }
                }
            }
        }
    }

    func menuDidClose(_ menu: NSMenu) {
        if item?.menu === menu { item?.menu = nil }
    }

    func show_main() {
        model.set_dock_visible(true)
        if NSApp.isHidden { NSApp.unhide(nil) }
        NSApp.activate()
        if !raise_workspace() { open_window?(id: "main") }
        Task { @MainActor in
            if !NSApp.isActive {
                // Status bar clicks are routed by macOS. Use Launch Services to
                // activate this running app when the AppKit request isn't granted.
                let configuration = NSWorkspace.OpenConfiguration()
                configuration.allowsRunningApplicationSubstitution = false
                configuration.addsToRecentItems = false
                configuration.promptsUserIfNeeded = false
                _ = try? await NSWorkspace.shared.openApplication(at: Bundle.main.bundleURL, configuration: configuration)
            }
            _ = raise_workspace()
        }
    }

    private func raise_workspace() -> Bool {
        guard let window = NSApp.windows.first(where: {
            $0.identifier?.rawValue == "main" && ($0.isVisible || $0.isMiniaturized)
        }) else { return false }
        if window.isMiniaturized { window.deminiaturize(nil) }
        window.orderFrontRegardless()
        (window.attachedSheet ?? window).makeKeyAndOrderFront(nil)
        return true
    }

    func show_settings() {
        model.set_dock_visible(true)
        open_settings?()
        NSApp.activate()
    }
}

private extension AppModel {
    var menu_status: String {
        "Clash core \(phase.rawValue.lowercased()) · System proxy \(system_proxy_on ? "on" : "off") · TUN \(tun_phase.rawValue.lowercased())"
    }
}

private final class MenuCommand: NSMenuItem {
    var handler: (() -> Void)?

    @objc func invoke() { handler?() }
}

private extension NSMenu {
    func command(_ title: String, key: String = "", enabled: Bool = true, checked: Bool = false,
                 handler: @escaping () -> Void) {
        let item = MenuCommand(title: title, action: #selector(MenuCommand.invoke), keyEquivalent: key)
        item.target = item
        item.handler = handler
        item.isEnabled = enabled
        item.state = checked ? .on : .off
        addItem(item)
    }

    func submenu(_ title: String, enabled: Bool) -> NSMenu {
        let item = addItem(withTitle: title, action: nil, keyEquivalent: "")
        let menu = NSMenu(title: title)
        menu.autoenablesItems = false
        item.submenu = menu
        item.isEnabled = enabled
        return menu
    }
}
