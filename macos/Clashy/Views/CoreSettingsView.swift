import SwiftUI

struct CoreDraft: Equatable {
    var overrides: CoreOverrides
    var mixed_port: String
    var http_port: ListenerDraft
    var socks_port: ListenerDraft
    var allowed_lan_ranges: [LANRange]
    var tun_mtu: String
    var tun_exclusions: [LANRange]

    struct LANRange: Identifiable, Equatable {
        let id: Int
        var text: String

        var cidr: String { text.trimmingCharacters(in: .whitespacesAndNewlines) }
        var is_valid: Bool { IPPrefix(cidr) != nil }
    }

    init(_ current: CoreOverrides) {
        overrides = current
        mixed_port = current.mixed_port.map(String.init) ?? ""
        http_port = ListenerDraft(current.http_port)
        socks_port = ListenerDraft(current.socks_port)
        allowed_lan_ranges = (current.lan_allowed_ips ?? []).enumerated().map { LANRange(id: $0, text: $1) }
        tun_mtu = current.tun_mtu.map(String.init) ?? ""
        tun_exclusions = (current.tun_exclusions ?? []).enumerated().map { LANRange(id: $0, text: $1) }
    }

    private var mtu: String { tun_mtu.trimmingCharacters(in: .whitespaces) }
    var valid_mtu: Bool { mtu.isEmpty || (UInt16(mtu) ?? 0) > 0 }

    var proposed: CoreOverrides? {
        let raw = mixed_port.trimmingCharacters(in: .whitespaces)
        let mixed = Int(raw)
        guard raw.isEmpty || (0...65_535).contains(mixed ?? -1),
              http_port.is_valid, socks_port.is_valid else { return nil }
        var result = overrides
        result.mixed_port = mixed
        result.http_port = http_port.value
        result.socks_port = socks_port.value
        let ranges = allowed_lan_ranges.map(\.cidr)
        result.lan_allowed_ips = ranges.isEmpty ? nil : ranges
        result.tun_mtu = UInt16(mtu)
        result.tun_exclusions = tun_exclusions.isEmpty ? nil : tun_exclusions.map(\.cidr)
        return result
    }
}

struct ListenerDraft: Equatable {
    var enabled: Bool
    var number: String

    init(_ port: Int?) {
        enabled = port != 0
        number = enabled ? port.map(String.init) ?? "" : ""
    }

    private var trimmed: String { number.trimmingCharacters(in: .whitespaces) }
    var value: Int? { enabled ? Int(trimmed) : 0 }
    var is_valid: Bool { !enabled || trimmed.isEmpty || (1...65_535).contains(value ?? 0) }
}

struct CoreSettingsView: View {
    @Environment(AppModel.self) private var model
    @Binding var edits: CoreDraft?
    @State private var applying = false

    var body: some View {
        let draft = Binding(get: { edits ?? CoreDraft(model.settings.overrides) }, set: { edits = $0 })
        let proposed = draft.wrappedValue.proposed
        let valid_ranges = draft.wrappedValue.allowed_lan_ranges.allSatisfy(\.is_valid)
        let valid_exclusions = draft.wrappedValue.tun_exclusions.allSatisfy(\.is_valid)
        let valid_mtu = draft.wrappedValue.valid_mtu
        let changed = proposed != model.settings.overrides || !valid_mtu
        VStack(spacing: 0) {
            PageControls {
                if applying { ProgressView().controlSize(.small) }
                Button("Revert Edits") { edits = nil }
                    .disabled(!changed)
                Button("Apply") {
                    guard let proposed, !applying else { return }
                    applying = true
                    Task {
                        defer { applying = false }
                        if await model.save_overrides(proposed), edits?.proposed == proposed { edits = nil }
                    }
                }
                .buttonStyle(.borderedProminent)
                .keyboardShortcut(.defaultAction)
                .disabled(!changed || proposed == nil || !valid_ranges || !valid_mtu || !valid_exclusions || model.is_busy)
            }
            Form {
                Section {
                    LabeledContent("Clash core executable") {
                        let bundled = model.bundled_core_path != nil
                        Text(model.settings.executable_path ?? (bundled ? "Mihomo (bundled)" : "No binary selected"))
                            .foregroundStyle(.secondary)
                            .truncationMode(.middle).lineLimit(1).textSelection(.enabled)
                        if bundled && model.settings.executable_path != nil {
                            Button("Use Bundled") {
                                model.change_preferences { $0.executable_path = nil }
                            }
                        }
                        Button("Choose…") { model.choose_binary() }
                    }
                    .disabled(model.is_busy)
                } footer: {
                    if model.has_live_core {
                        Text("Clashy uses the new executable the next time you start the core.")
                    }
                }

                Section {
                    Picker("Routing mode", selection: draft.overrides.mode) {
                        Text("From configuration").tag(RoutingMode?.none)
                        ForEach(RoutingMode.allCases) { Text($0.title).tag(Optional($0)) }
                    }
                    Picker("Log level", selection: draft.overrides.log_level) {
                        Text("From configuration").tag(LogLevel?.none)
                        ForEach(LogLevel.allCases) { Text($0.title).tag(Optional($0)) }
                    }
                    boolean_picker("IPv6", selection: draft.overrides.ipv6)
                    boolean_picker("Concurrent TCP", selection: draft.overrides.tcp_concurrent)
                } header: {
                    Text("Configuration Overrides")
                } footer: {
                    Text("Overrides apply to the running core and persist across subscription changes.")
                }

                Section {
                    TextField("Mixed port", text: draft.mixed_port, prompt: Text("From configuration"))
                        .monospacedDigit()
                    listener_field("HTTP port", draft: draft.http_port)
                    listener_field("SOCKS port", draft: draft.socks_port)
                } header: {
                    Text("Proxy Ports")
                } footer: {
                    if proposed == nil {
                        Text("Enter a port between 1 and 65535. Only the mixed port accepts 0.").foregroundStyle(.red)
                    } else {
                        Text("Leave a field empty to use the configuration. Turn off a switch to remove that listener. The mixed port is independent and can be disabled with 0.")
                    }
                }

                Section {
                    boolean_picker("Allow LAN", selection: draft.overrides.allow_lan)
                    RangeEditor(title: "Allowed LAN IP ranges", ranges: draft.allowed_lan_ranges)
                } header: {
                    Text("Local Network")
                } footer: {
                    if !valid_ranges {
                        Text("Enter one IPv4 or IPv6 CIDR range per row or remove the invalid rows.").foregroundStyle(.red)
                    } else {
                        Text("An empty list uses the subscription’s settings. Include the loopback range when using the system proxy.")
                    }
                }

                Section {
                    Picker("Stack", selection: draft.overrides.tun_stack) {
                        Text("From configuration").tag(String?.none)
                        Text("Mips").tag(Optional("mips"))
                        Text("System").tag(Optional("system"))
                        Text("gVisor").tag(Optional("gvisor"))
                        Text("Mixed").tag(Optional("mixed"))
                    }
                    TextField("MTU (bytes)", text: draft.tun_mtu, prompt: Text("From configuration"))
                        .monospacedDigit()
                    boolean_picker("Auto-route", selection: draft.overrides.tun_auto_route)
                    boolean_picker("Auto-detect interface", selection: draft.overrides.tun_auto_detect_interface)
                    RangeEditor(title: "Route exclusions", ranges: draft.tun_exclusions)
                } header: {
                    Text("TUN")
                } footer: {
                    if !valid_mtu {
                        Text("Enter an MTU from 1 to 65535 or leave the field blank.").foregroundStyle(.red)
                    } else if !valid_exclusions {
                        Text("Enter one IPv4 or IPv6 CIDR range per row.").foregroundStyle(.red)
                    } else {
                        Text("Exclusions replace the configured ranges. Clear the list to inherit them. Apps using System Proxy can still send excluded traffic to Clash. Changing an active tunnel may restart the core.")
                    }
                }
            }
            .formStyle(.grouped)
        }
        .disabled(!model.storage_available)
    }

    private func listener_field(_ title: String, draft: Binding<ListenerDraft>) -> some View {
        HStack(spacing: 12) {
            Text(title)
            Spacer()
            if draft.wrappedValue.enabled {
                TextField(title, text: draft.number, prompt: Text("From configuration"))
                    .labelsHidden()
                    .multilineTextAlignment(.trailing)
                    .monospacedDigit()
            } else {
                Text("Disabled").foregroundStyle(.secondary)
            }
            Toggle("Enable \(title)", isOn: draft.enabled)
                .labelsHidden()
                .toggleStyle(.switch)
                .controlSize(.small)
        }
    }

    private func boolean_picker(_ title: String, selection: Binding<Bool?>) -> some View {
        Picker(title, selection: selection) {
            Text("From configuration").tag(Bool?.none)
            Text("On").tag(Bool?.some(true))
            Text("Off").tag(Bool?.some(false))
        }
    }
}

private struct RangeEditor: View {
    let title: String
    @Binding var ranges: [CoreDraft.LANRange]
    @FocusState private var focused_range: Int?

    var body: some View {
        VStack(alignment: .leading, spacing: 9) {
            HStack {
                Text(title)
                Spacer()
                Button("Add Range", systemImage: "plus") {
                    let id = (ranges.last?.id ?? -1) + 1
                    ranges.append(.init(id: id, text: ""))
                    focused_range = id
                }
            }
            if ranges.isEmpty {
                Text("From configuration").font(.subheadline).foregroundStyle(.secondary)
            }
            ForEach($ranges) { $range in
                HStack(spacing: 8) {
                    TextField(title, text: $range.text, prompt: Text("192.168.1.0/24 or fd00::/8"))
                        .labelsHidden()
                        .textFieldStyle(.roundedBorder)
                        .font(.system(.body, design: .monospaced))
                        .autocorrectionDisabled()
                        .focused($focused_range, equals: range.id)
                    if !range.is_valid {
                        Image(systemName: "exclamationmark.circle.fill")
                            .foregroundStyle(.red)
                            .accessibilityLabel("Invalid CIDR range")
                    }
                    Button("Remove range", systemImage: "minus.circle") {
                        let id = range.id
                        ranges.removeAll { $0.id == id }
                    }
                    .labelStyle(.iconOnly)
                    .buttonStyle(.borderless)
                    .accessibilityLabel("Remove range \(range.cidr)")
                }
            }
        }
        .padding(.vertical, 4)
    }
}
