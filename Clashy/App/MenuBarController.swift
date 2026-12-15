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
            (model.settings.show_menu_bar, model.settings.icon, model.phase, model.system_proxy_on)
        }
        for await (visible, icon, phase, proxy) in states {
            guard visible else {
                visibility = nil
                if let item { NSStatusBar.system.removeStatusItem(item) }
                item = nil
                continue
            }
            if item == nil { install_item() }
            guard let button = item?.button else { continue }
            button.image = StatusMenuIcon.image(icon, running: phase == .running, proxy: proxy)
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
                NSApp.setActivationPolicy(.regular)
            }
        }
    }

    @objc private func clicked(_ button: NSStatusBarButton) {
        let event = NSApp.currentEvent
        if event?.type == .rightMouseUp || event?.modifierFlags.contains(.control) == true {
            guard let item, item.menu == nil else { return }
            // Temporarily use the status item's own menu positioning and tracking.
            let menu = NSHostingMenu(rootView: StatusMenu(controller: self))
            menu.delegate = self
            item.menu = menu
            button.performClick(nil)
        } else {
            show_main()
        }
    }

    func menuDidClose(_ menu: NSMenu) {
        if item?.menu === menu { item?.menu = nil }
    }

    func show_main() {
        if NSApp.activationPolicy() != .regular { NSApp.setActivationPolicy(.regular) }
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
        if NSApp.activationPolicy() != .regular { NSApp.setActivationPolicy(.regular) }
        open_settings?()
        NSApp.activate()
    }
}

private extension AppModel {
    var menu_status: String {
        "Clash core \(phase.rawValue.lowercased()) · System proxy \(system_proxy_on ? "on" : "off")"
    }
}

private struct StatusMenu: View {
    let controller: MenuBarController

    var body: some View {
        let model = controller.model
        Text(model.menu_status)
        if let name = model.saved.active?.name { Text(name) }
        Divider()
        Button("Open Clashy") { controller.show_main() }
        Button("Settings…") { controller.show_settings() }
            .keyboardShortcut(",")
        Divider()
        Button(model.core_action_title) {
            Task { await model.toggle_core() }
        }
        .disabled(model.is_busy || !model.ready_to_start)
        Button(model.system_proxy_on ? "Turn Off System Proxy" : "Turn On System Proxy") {
            Task { await model.toggle_system_proxy() }
        }
        .disabled(!model.can_change_proxy)
        Divider()
        Button("Quit Clashy") { NSApp.terminate(nil) }
            .keyboardShortcut("q")
    }
}
