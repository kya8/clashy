import AppKit
import ServiceManagement
import SwiftUI

struct SettingsView: View {
    var body: some View {
        TabView {
            GeneralSettings()
                .tabItem { Label("General", systemImage: "gearshape") }
            SystemProxySettings()
                .tabItem { Label("System Proxy", systemImage: "network") }
            OverwriteSettings()
                .tabItem { Label("Overwrite", systemImage: "curlybraces") }
        }
        .padding(14)
        .frame(width: 580, height: 535)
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
                    Picker("App icon", selection: preference(\.icon)) {
                        ForEach(AppIcon.allCases) { icon in
                            HStack(spacing: 8) {
                                BrandMark(icon: icon, size: 30)
                                Text(icon.title)
                            }
                            .tag(icon)
                        }
                    }
                    .pickerStyle(.radioGroup)
                    .horizontalRadioGroupLayout()
                    .labelsHidden()
                    .fixedSize()
                }
                LabeledContent("Sidebar sections") {
                    Button("Customize…") { shows_sidebar_editor = true }
                }
                Toggle("Show menu bar icon", isOn: preference(\.show_menu_bar))
                Toggle("Close to menu bar", isOn: Binding(
                    get: { model.settings.close_to_menu_bar ?? false },
                    set: { enabled in model.change_preferences { $0.close_to_menu_bar = enabled } }
                ))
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
                Toggle("Start the Clash core when Clashy opens", isOn: preference(\.start_core_on_launch))
                Toggle("Enable system proxy when the Clash core starts", isOn: preference(\.enable_proxy_on_start))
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
        .frame(width: 404, height: 406)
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
            Toggle("Restore system proxy on quit", isOn: Binding(
                get: { model.settings.restore_proxy_on_quit ?? true },
                set: { value in model.change_preferences { $0.restore_proxy_on_quit = value } }
            ))
            Text("Quitting Clashy stops the Clash core. If you leave the proxy on, apps that use it may lose connectivity until the core restarts.")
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
                Text("Privileged Proxy Helper").font(.headline)
                Spacer()
                if checking || managing != nil { ProgressView().controlSize(.small) }
                Button("Check Status") { Task { await refresh() } }
                if can_manage {
                    if installed != nil {
                        Button("Update…") { manage(.update) }
                        Button("Remove…", role: .destructive) { manage(.remove) }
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
            Text(status).font(.subheadline).foregroundStyle(.secondary)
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
                ? "Install once to change the system proxy without repeated authentication."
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
            status = "Helper ready"
        } catch {
            status = "Helper unavailable. Check the installing account and signing certificate."
        }
    }
}

private struct OverwriteSettings: View {
    @Environment(AppModel.self) private var model
    @State private var draft: ConfigOverwrite?
    @State private var shows_help = false
    @State private var applying = false

    var body: some View {
        let overwrite = Binding(get: { draft ?? model.settings.overwrite }, set: { draft = $0 })
        let is_yaml = overwrite.wrappedValue.mode == .yaml
        let source = is_yaml ? overwrite.overlay : overwrite.script
        let has_changes = overwrite.wrappedValue != model.settings.overwrite

        VStack(alignment: .leading, spacing: 12) {
            HStack {
                Picker("Format", selection: overwrite.mode) {
                    Text("YAML Overlay").tag(OverwriteMode.yaml)
                    Text("JavaScript (Advanced)").tag(OverwriteMode.javascript)
                }
                .fixedSize()
                Spacer()
                Button {
                    shows_help = true
                } label: {
                    Image(systemName: "questionmark.circle")
                }
                .accessibilityLabel("YAML overlay syntax help")
                .help("YAML overlay syntax")
            }
            Group {
                if is_yaml {
                    Text("Clashy applies YAML changes before Clash core overrides. Leave the editor blank to skip the overlay.")
                } else {
                    Text("Define `overwrite(upstream)` to return a new configuration. The upstream object is read-only. Clash core overrides apply after the script.")
                }
            }
            .font(.subheadline).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            TextEditor(text: source)
                .id(overwrite.wrappedValue.mode)
                .font(.system(size: 12, design: .monospaced))
                .autocorrectionDisabled()
                .padding(7)
                .background(.background, in: RoundedRectangle(cornerRadius: 9))
                .overlay { RoundedRectangle(cornerRadius: 9).strokeBorder(.primary.opacity(0.12)) }
                .accessibilityLabel(is_yaml ? "YAML overlay source" : "JavaScript overwrite source")
            HStack {
                Button("Insert Example") {
                    source.wrappedValue = is_yaml ? Configuration.example_overlay : Configuration.example_script
                }
                Spacer()
                if applying { ProgressView().controlSize(.small) }
                Button("Revert Edits") { draft = nil }.disabled(!has_changes)
                Button("Apply") {
                    guard !applying else { return }
                    applying = true
                    let changes = overwrite.wrappedValue
                    Task {
                        defer { applying = false }
                        if await model.save_overwrite(changes), draft == changes { draft = nil }
                    }
                }
                .buttonStyle(.borderedProminent)
                .disabled(!has_changes)
            }
        }
        .padding(16)
        .disabled(!model.storage_available)
        .sheet(isPresented: $shows_help) { YAMLOverlayHelp() }
    }
}

private struct YAMLOverlayHelp: View {
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        VStack(alignment: .leading, spacing: 16) {
            Text("YAML Overlay Syntax").font(.title2.weight(.semibold))
            ScrollView {
                VStack(alignment: .leading, spacing: 12) {
                    Text("Clashy applies the overlay to the latest subscription, then applies your Clash core overrides. You can include any of these operations. They run in the order shown.")
                    Text("**merge** updates nested mappings. Scalars, lists, and nulls replace the values at their keys.")
                    Text("**prepend** and **append** map configuration paths to lists. They insert items in the order you write them and create lists at missing paths.")
                    Text("**remove** takes a list of paths to delete. Missing fields are ignored.")
                    Text("Paths start with `/` and follow mapping keys, as in `/dns/nameserver`. Use `~1` for a slash inside a key and `~0` for a tilde.")
                    Text(verbatim: Configuration.example_overlay)
                        .font(.system(.body, design: .monospaced))
                        .textSelection(.enabled)
                        .frame(maxWidth: .infinity, alignment: .leading)
                        .padding(12)
                        .background(.primary.opacity(0.06), in: RoundedRectangle(cornerRadius: 8))
                }
                .fixedSize(horizontal: false, vertical: true)
            }
            Button("Done") { dismiss() }
                .keyboardShortcut(.defaultAction)
                .frame(maxWidth: .infinity, alignment: .trailing)
        }
        .padding(20)
        .frame(width: 510, height: 420)
    }
}
