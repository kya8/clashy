import AppKit
import ServiceManagement
import SwiftUI

struct SettingsView: View {
    private enum Pane { case general, system_proxy, tun }
    @State private var pane = Pane.general

    var body: some View {
        TabView(selection: $pane) {
            Tab("General", systemImage: "gearshape", value: .general) {
                GeneralSettings()
            }
            Tab("System Proxy", systemImage: "network", value: .system_proxy) {
                SystemProxySettings()
            }
            Tab("TUN", systemImage: "point.3.connected.trianglepath.dotted", value: .tun) {
                TunSettings { pane = .system_proxy }
            }
        }
        .padding(14)
        .frame(width: 580, height: 625)
    }
}

private struct GeneralSettings: View {
    @Environment(AppModel.self) private var model
    @State private var shows_sidebar_editor = false

    var body: some View {
        Form {
            Section("Appearance") {
                Picker("Theme", selection: preference(\.appearance)) {
                    ForEach(Appearance.allCases) { Text($0.title).tag($0) }
                }
                HStack {
                    Text("App icon")
                    Spacer()
                    AppIconPicker(selection: preference(\.icon))
                        .controlSize(.large)
                        .fixedSize()
                }
                LabeledContent("Sidebar sections") {
                    Button("Customize…") { shows_sidebar_editor = true }
                }
                Toggle("Show menu bar icon", isOn: preference(\.show_menu_bar))
                Toggle("Close to menu bar", isOn: preference(\.close_to_menu_bar_enabled))
                    .disabled(!model.settings.show_menu_bar)
                Toggle("Hide Dock icon when windows are closed", isOn: preference(\.hide_dock_when_closed))
                    .disabled(!model.settings.show_menu_bar)
            }
            Section("Startup") {
                Toggle("Launch Clashy at login", isOn: Binding(
                    get: { model.login_status == .enabled || model.login_status == .requiresApproval },
                    set: { model.set_launch_at_login($0) }
                ))
                if model.login_status == .requiresApproval {
                    Button("Open Login Items Settings") { SMAppService.openSystemSettingsLoginItems() }
                }
                Toggle("Always launch minimized", isOn: Binding(
                    get: { model.settings.launch_minimized ?? false },
                    set: { enabled in model.change_preferences { $0.launch_minimized = enabled } }
                ))
                Toggle("Enable system proxy when the Clash core starts", isOn: preference(\.enable_proxy_on_start))
            }
            Section("Subscriptions") {
                Toggle("Fetch subscriptions directly without using a proxy", isOn: Binding(
                    get: { model.settings.fetch_subscriptions_directly == true },
                    set: { enabled in model.change_preferences { $0.fetch_subscriptions_directly = enabled } }
                ))
            }
        }
        .formStyle(.grouped)
        .disabled(!model.storage_available)
        .sheet(isPresented: $shows_sidebar_editor) { SidebarEditor(sidebar: preference(\.sidebar)) }
    }

    private func preference<T>(_ key: WritableKeyPath<Preferences, T>) -> Binding<T> {
        Binding(
            get: { model.settings[keyPath: key] },
            set: { value in model.change_preferences { $0[keyPath: key] = value } }
        )
    }
}

// SwiftUI menu pickers shrink previews to the standard menu row height.
private struct AppIconPicker: NSViewRepresentable {
    @Binding var selection: AppIcon

    func makeCoordinator() -> Coordinator { Coordinator(self) }

    func makeNSView(context: Context) -> NSPopUpButton {
        let menu = NSMenu()
        for icon in AppIcon.allCases {
            let item = menu.addItem(withTitle: icon.title, action: nil, keyEquivalent: "")
            item.representedObject = icon
            item.image = icon.thumbnail(size: 26)
            item.preferredImageVisibility = .visible
        }
        let button = NSPopUpButton(popUpMenu: menu, target: context.coordinator,
                                   action: #selector(Coordinator.select_icon(_:)))
        button.font = .menuFont(ofSize: 15)
        button.setAccessibilityLabel("App icon")
        return button
    }

    func updateNSView(_ button: NSPopUpButton, context: Context) {
        context.coordinator.parent = self
        button.isEnabled = context.environment.isEnabled
        button.selectItem(at: button.indexOfItem(withRepresentedObject: selection))
    }

    @MainActor
    final class Coordinator: NSObject {
        var parent: AppIconPicker

        init(_ parent: AppIconPicker) { self.parent = parent }

        @objc func select_icon(_ button: NSPopUpButton) {
            if let icon = button.selectedItem?.representedObject as? AppIcon {
                parent.selection = icon
            }
        }
    }
}

private struct SidebarEditor: View {
    @Binding var sidebar: SidebarLayout
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        VStack(alignment: .leading, spacing: 16) {
            VStack(alignment: .leading, spacing: 5) {
                Text("Sidebar Sections").font(.title2.weight(.semibold))
                Text("Select the sections to show. Drag rows to reorder them.")
                    .foregroundStyle(.secondary)
            }
            List {
                ForEach(sidebar.order) { section in
                    row(section)
                }
                .onMove { sidebar.order.move(fromOffsets: $0, toOffset: $1) }
            }
            .listStyle(.plain)
            .clipShape(RoundedRectangle(cornerRadius: 10))
            .overlay { RoundedRectangle(cornerRadius: 10).strokeBorder(.primary.opacity(0.1)) }

            HStack {
                Button("Restore Defaults") { sidebar = SidebarLayout() }
                    .disabled(sidebar == SidebarLayout())
                Spacer()
                Button("Done") { dismiss() }
                    .buttonStyle(.borderedProminent)
                    .keyboardShortcut(.defaultAction)
            }
        }
        .padding(20)
        .frame(width: 404, height: 444)
    }

    private func row(_ section: WorkspaceSection) -> some View {
        let visible = !sidebar.hidden.contains(section)
        let last_visible = visible && sidebar.hidden.count == sidebar.order.count - 1
        return HStack(spacing: 10) {
            Toggle(section.title, isOn: Binding(
                get: { !sidebar.hidden.contains(section) },
                set: { show in
                    if show { sidebar.hidden.remove(section) }
                    else { sidebar.hidden.insert(section) }
                }
            ))
            .labelsHidden()
            .toggleStyle(.checkbox)
            .disabled(last_visible)
            .help(last_visible ? "Keep at least one section visible" : "Show or hide \(section.title) in the sidebar")
            Image(systemName: section.symbol)
                .frame(width: 20)
                .foregroundStyle(visible ? Color.accentColor : .secondary)
            Text(section.title).foregroundStyle(visible ? .primary : .secondary)
            Spacer()
            Image(systemName: "line.3.horizontal")
                .foregroundStyle(.secondary)
                .accessibilityHidden(true)
        }
        .frame(height: 30)
        .contentShape(Rectangle())
    }
}

private struct SystemProxySettings: View {
    @Environment(AppModel.self) private var model
    @State private var draft: String?
    @State private var applying = false

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            Toggle("Restore system proxy when Clashy is stopped", isOn: Binding(
                get: { model.settings.restore_proxy_on_stop },
                set: { value in model.change_preferences { $0.restore_proxy_on_stop = value } }
            ))
            Text("Leaving the system proxy on may interrupt connections until the core restarts.")
                .font(.subheadline).foregroundStyle(.secondary)
            Divider()
            Text("Bypass Proxy for Hosts & Domains").font(.headline)
            Text("Enter addresses, domain patterns, or IPv4 CIDR ranges, separated by commas or new lines. macOS sends matching requests directly when Clashy’s system proxy is on.")
                .font(.subheadline).foregroundStyle(.secondary)
            TextEditor(text: Binding(
                get: { draft ?? model.settings.bypasses.joined(separator: "\n") },
                set: { draft = $0 }
            ))
            .font(.system(size: 12, design: .monospaced))
            .autocorrectionDisabled()
            .padding(7)
            .background(.background, in: RoundedRectangle(cornerRadius: 9))
            .overlay { RoundedRectangle(cornerRadius: 9).strokeBorder(.primary.opacity(0.12)) }
            .accessibilityLabel("System proxy bypass list")
            HStack {
                Button("Restore Defaults") { draft = ProxyBypasses.defaults.joined(separator: "\n") }
                Spacer()
                if applying { ProgressView().controlSize(.small) }
                Button("Revert Edits") { draft = nil }.disabled(!has_changes)
                Button("Apply") {
                    guard let draft, !applying else { return }
                    applying = true
                    Task {
                        defer { applying = false }
                        if await model.save_proxy_bypasses(network_list(draft)), self.draft == draft { self.draft = nil }
                    }
                }
                .buttonStyle(.borderedProminent)
                .disabled(!has_changes)
            }
            Divider()
            ProxyHelperSettings()
        }
        .padding(16)
        .disabled(!model.storage_available)
    }

    private var has_changes: Bool { draft.map { network_list($0) != model.settings.bypasses } ?? false }
}

private struct TunSettings: View {
    @Environment(AppModel.self) private var model
    let show_system_proxy: () -> Void

    var body: some View {
        Form {
            Section("Startup") {
                Toggle("Enable TUN when the Clash core starts", isOn: Binding(
                    get: { model.settings.enable_tun_on_start == true },
                    set: { enabled in model.change_preferences { $0.enable_tun_on_start = enabled } }
                ))
                .disabled(!model.storage_available)
            }
            Section("Appearance") {
                Toggle("Always show the TUN button in the toolbar", isOn: Binding(
                    get: { model.settings.show_tun_button == true },
                    set: { enabled in model.change_preferences { $0.show_tun_button = enabled } }
                ))
                .disabled(!model.storage_available)
            }
            Section("Privileged Helper") {
                Text("Install, update or remove the shared helper in System Proxy settings.")
                    .foregroundStyle(.secondary)
                Button("Open System Proxy Settings", action: show_system_proxy)
            }
        }
        .formStyle(.grouped)
    }
}

private struct ProxyHelperSettings: View {
    @Environment(AppModel.self) private var model
    @State private var status = "Checking helper status…"
    @State private var installed: ProxyHelperInstallation?
    @State private var checking = false
    @State private var managing: ProxyHelperAction?

    private var can_manage: Bool { ProxyHelperInstaller.script_url != nil }
    private var bundled_version: String? {
        can_manage ? Bundle.main.object(forInfoDictionaryKey: "ClashyVersion") as? String : nil
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 4) {
            HStack {
                Text("Privileged Helper").font(.headline)
                Spacer()
                if checking || managing != nil { ProgressView().controlSize(.small) }
                Button("Check Status") { Task { await refresh() } }
                if can_manage {
                    if installed != nil {
                        Button("Update…") { manage(.update) }.disabled(model.tun_phase != .off)
                        Button("Remove…", role: .destructive) { manage(.remove) }.disabled(model.tun_phase != .off)
                    } else {
                        Button("Install…") { manage(.install) }
                    }
                }
            }
            .disabled(checking || managing != nil || model.is_busy)
            HStack(spacing: 12) {
                if let installed {
                    Text(installed.version.map { "Installed version \($0)" } ?? "Installed version unknown")
                        .foregroundStyle(.secondary)
                    if let update = installed.update {
                        let title = update == .required ? "Update required" : "Update available"
                        let target = bundled_version.map { " · \($0)" } ?? ""
                        Label(title + target, systemImage: "arrow.down.circle.fill")
                            .foregroundStyle(update == .required ? Color.orange : .blue)
                    }
                } else if let version = bundled_version {
                    Text("Bundled version \(version)").foregroundStyle(.secondary)
                }
            }
            .font(.subheadline)
            Text(model.tun_phase == .off ? status : "Turn off TUN before updating or removing this helper.")
                .font(.subheadline).foregroundStyle(.secondary)
                .fixedSize(horizontal: false, vertical: true)
        }
        .task { await refresh() }
    }

    private func manage(_ action: ProxyHelperAction) {
        guard managing == nil, !checking, !model.is_busy else { return }
        managing = action
        status = "Waiting for administrator approval…"
        Task {
            await model.manage_proxy_helper(action)
            managing = nil
            await refresh()
        }
    }

    private func refresh() async {
        guard !checking, managing == nil else { return }
        installed = ProxyHelperInstallation.current
        guard let installed else {
            status = can_manage
                ? "Install once to use TUN and change the system proxy without repeated authentication."
                : "The helper installer is available in a certificate-signed build."
            return
        }
        guard installed.is_compatible else {
            status = can_manage ? "Update the helper to use it with this version of Clashy."
                                : "The installed helper needs an update from a signed build."
            return
        }
        checking = true
        status = "Checking helper status…"
        defer { checking = false }
        do {
            try await ProxyHelperClient.call()
            status = installed.supports_tun ? "Ready for TUN and System Proxy." : "Update the helper to use TUN."
        } catch {
            status = "Helper unavailable. Check the installing account and signing certificate."
        }
    }
}
