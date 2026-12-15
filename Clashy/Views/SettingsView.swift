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
        .frame(width: 580, height: 490)
    }
}

private struct GeneralSettings: View {
    @Environment(AppModel.self) private var model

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
    }

    private func preference<T>(_ key: WritableKeyPath<Preferences, T>) -> Binding<T> {
        Binding(
            get: { model.settings[keyPath: key] },
            set: { value in model.change_preferences { $0[keyPath: key] = value } }
        )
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
    @State private var status = "Checking helper status…"
    @State private var checking = false
    @State private var show_setup = false

    var body: some View {
        HStack {
            VStack(alignment: .leading, spacing: 4) {
                Text("Privileged Proxy Helper").font(.headline)
                Text(status).font(.subheadline).foregroundStyle(.secondary)
            }
            Spacer()
            Button("Check Status") { Task { await refresh() } }
                .disabled(checking)
            if ProxyHelperClient.setup_script != nil {
                Button("Helper Setup…") { show_setup = true }
            }
        }
        .task { await refresh() }
        .sheet(isPresented: $show_setup) {
            if let script = ProxyHelperClient.setup_script {
                ProxyHelperSetup(script: script)
            }
        }
    }

    private func refresh() async {
        guard !checking else { return }
        guard ProxyHelperClient.is_installed else {
            status = ProxyHelperClient.setup_script == nil
                ? "The helper installer is available in a certificate-signed build."
                : "Set up once to change the system proxy without authentication prompts."
            return
        }
        checking = true
        defer { checking = false }
        let client = ProxyHelperClient()
        defer { client.disconnect() }
        do {
            try await client.call { proxy, reply in proxy.check(reply) }
            status = "Helper ready"
        } catch {
            status = "Helper unavailable. Check that this build was signed with the installed helper’s certificate."
        }
    }
}

private struct ProxyHelperSetup: View {
    @Environment(\.dismiss) private var dismiss
    let script: URL

    var body: some View {
        VStack(alignment: .leading, spacing: 13) {
            Text("Set Up the Proxy Helper").font(.title2.weight(.semibold))
            Text("Run the install command in Terminal from your usual macOS account and authenticate as an administrator. Then return here and check the helper status.")
                .fixedSize(horizontal: false, vertical: true)
            command_row("Install", action: "install")
            Text("Quit Clashy before replacing or removing its helper.")
                .font(.subheadline).foregroundStyle(.secondary)
            command_row("Remove", action: "remove")
            HStack {
                Spacer()
                Button("Done") { dismiss() }.keyboardShortcut(.defaultAction)
            }
        }
        .padding(22)
        .frame(width: 515)
    }

    private func command_row(_ label: String, action: String) -> some View {
        let quoted = "'" + script.path.replacingOccurrences(of: "'", with: "'\\''") + "'"
        let command = "sudo /bin/sh \(quoted) \(action)"
        return HStack(alignment: .top) {
            Text(command)
                .font(.system(.caption, design: .monospaced))
                .textSelection(.enabled)
                .frame(maxWidth: .infinity, alignment: .leading)
            Button("Copy \(label) Command") {
                NSPasteboard.general.clearContents()
                NSPasteboard.general.setString(command, forType: .string)
            }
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
