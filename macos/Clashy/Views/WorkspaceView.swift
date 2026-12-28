import SwiftUI

struct WorkspaceView: View {
    @Environment(AppModel.self) private var model
    @Environment(\.colorScheme) private var color_scheme
    @FocusState private var sidebar_focused: Bool
    @State private var columns = NavigationSplitViewVisibility.all
    @State private var core_edits: CoreDraft?
    @State private var content_section: WorkspaceSection?
    @State private var toolbar_layouts = ToolbarLayouts()

    private struct ToolbarLayouts: Equatable {
        enum Layout { case full, proxy, icon }
        var without_tun = Layout.full
        var with_tun = Layout.full
    }

    private var show_tun_button: Bool {
        model.tun_phase == .on || model.settings.show_tun_button == true
    }

    private var toolbar_layout: ToolbarLayouts.Layout {
        show_tun_button ? toolbar_layouts.with_tun : toolbar_layouts.without_tun
    }

    let show_about_panel: () -> Void

    var body: some View {
        NavigationSplitView(columnVisibility: $columns) {
            VStack(spacing: 0) {
                Button(action: show_about_panel) {
                    HStack(spacing: 10) {
                        BrandMark(icon: model.settings.icon, size: 31)
                        Text("Clashy").font(.system(size: 21, weight: .semibold))
                    }
                    .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .focusable(false)
                .pointerStyle(.link)
                .accessibilityLabel("About Clashy")
                .help("About Clashy")
                .frame(maxWidth: .infinity, alignment: .leading)
                .padding(.horizontal, 15)
                .padding(.top, 12)
                .padding(.bottom, 16)

                let sections = model.settings.sidebar.visible
                List(selection: Binding<WorkspaceSection?>(
                    get: { sections.contains(model.selection) ? model.selection : nil },
                    set: { if let selection = $0 { model.selection = selection } }
                )) {
                    ForEach(sections) { section in
                        Label(section.title, systemImage: section.symbol)
                            .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .leading)
                            .contentShape(Rectangle())
                            // Select on press while keeping the list's keyboard navigation.
                            .simultaneousGesture(LongPressGesture(minimumDuration: 0).onEnded { _ in
                                sidebar_focused = true
                                model.selection = section
                            })
                            .allowsWindowActivationEvents()
                            .tag(section)
                    }
                }
                .listStyle(.sidebar)
                // Moving and restoring rows together can reenter the table's selection delegate.
                .id(sections)
                .focused($sidebar_focused)

                VStack(alignment: .leading, spacing: 12) {
                    Divider()
                    HStack(spacing: 9) {
                        Circle()
                            .fill(status_color)
                            .frame(width: 7, height: 7)
                        VStack(alignment: .leading, spacing: 2) {
                            Text("Clash core").font(.subheadline.weight(.semibold))
                            Text(model.phase.rawValue).font(.caption).foregroundStyle(.secondary)
                        }
                        Spacer(minLength: 2)
                        theme_button
                        SettingsLink {
                            Image(systemName: "gearshape")
                                .font(.system(size: 15))
                        }
                        .help("Settings")
                        .accessibilityLabel("Settings")
                    }
                    .buttonStyle(.borderless)
                    .accessibilityElement(children: .contain)
                }
                .padding([.horizontal, .bottom], 15)
            }
            .navigationSplitViewColumnWidth(min: 170, ideal: 193, max: 225)
        } detail: {
            let section = model.selection
            let requested = model.workspace_visible ? section : nil
            // A Group would recreate the toolbar items for each selected page.
            Color.workspace_background.ignoresSafeArea(edges: .top).overlay {
                switch content_section {
                case nil: EmptyView()
                case .overview: OverviewView()
                case .proxies: ProxiesView()
                case .subscriptions: SubscriptionsView()
                case .overwrites: OverwritesView()
                case .clash: CoreSettingsView(edits: $core_edits)
                case .rules: RulesView()
                case .connections: ConnectionsView()
                case .logs: LogsView()
                }
            }
            .allowsHitTesting(content_section == section)
            .onChange(of: model.settings.overrides.mode) {
                core_edits?.overrides.mode = model.settings.overrides.mode
            }
            .task(id: requested) {
                guard let requested, content_section != requested else { return }
                // Present the window, selection and title before building a new page.
                await Task.yield()
                guard !Task.isCancelled, model.workspace_visible, model.selection == requested else { return }
                content_section = requested
            }
            .navigationTitle(section.title)
            .toolbarBackgroundVisibility(.hidden, for: .windowToolbar)
            .onGeometryChange(for: ToolbarLayouts.self) { geometry in
                // Keep both layouts ready so toggling TUN needs no window resize.
                let width = geometry.size.width
                return ToolbarLayouts(
                    without_tun: width >= 460 ? .full : width >= 280 ? .proxy : .icon,
                    with_tun: width >= 575 ? .full : width >= 380 ? .proxy : .icon
                )
            } action: { toolbar_layouts = $0 }
            .toolbar {
                ToolbarItem(placement: .navigation) {
                    Text(section.title)
                        .font(.system(size: 18, weight: .semibold))
                        .fixedSize()
                        .padding(.leading, 24)
                        .accessibilityAddTraits(.isHeader)
                }
                .sharedBackgroundVisibility(.hidden)
                .visibilityPriority(.high)
                ToolbarSpacer(.flexible, placement: .primaryAction)
                if toolbar_layout == .full {
                    ToolbarItem(placement: .primaryAction) {
                        Picker("Routing mode", selection: routing_mode) {
                            ForEach(RoutingMode.allCases) { Text($0.title).tag(Optional($0)) }
                        }
                        .pickerStyle(.segmented)
                        .labelsHidden()
                        .fixedSize()
                        .disabled(!model.has_live_core || model.is_busy)
                        .help("Clash routing mode")
                    }
                    .visibilityPriority(.low)
                    ToolbarSpacer(.fixed, placement: .primaryAction)
                }
                ToolbarItem(placement: .primaryAction) {
                    HStack(spacing: 7) {
                        if show_tun_button {
                            network_button(tun: true)
                        }
                        network_button(tun: false)
                    }
                    .padding(.trailing, 4)
                }
                .sharedBackgroundVisibility(.hidden)
            }
        }
    }

    private var theme_button: some View {
        let is_dark = color_scheme == .dark
        let title = is_dark ? "Switch to Light Mode" : "Switch to Dark Mode"
        return Button(title, systemImage: is_dark ? "moon" : "sun.max") {
            model.change_preferences { $0.appearance = is_dark ? .light : .dark }
        }
        .labelStyle(.iconOnly)
        .font(.system(size: 15))
        .help(title)
        .disabled(!model.storage_available)
    }

    private var routing_mode: Binding<RoutingMode?> {
        Binding(
            get: { model.status?.mode ?? model.settings.overrides.mode },
            set: { mode in
                guard let mode else { return }
                Task { await model.choose_routing_mode(mode) }
            }
        )
    }

    private var status_color: Color {
        switch model.phase {
        case .running: model.live_error == nil ? .green : .orange
        case .failed: .red
        case .stopped: model.system_proxy_on ? .orange : .gray
        case .starting, .stopping: .gray
        }
    }

    private func network_button(tun: Bool) -> some View {
        let enabled = tun ? model.tun_phase == .on : model.system_proxy_on
        let pending = tun && (model.tun_phase == .starting || model.tun_phase == .stopping)
        let active_fill = tun ? Color(red: 125/255, green: 84/255, blue: 215/255) : .green
        let active_text: Color = tun ? .white : .black
        let value = tun ? model.tun_phase.rawValue : (enabled ? "On" : "Off")
        let compact = toolbar_layout == .icon
        return Button {
            Task {
                if tun { await model.set_tun(!enabled) }
                else { await model.toggle_system_proxy() }
            }
        } label: {
            HStack(spacing: 6) {
                if pending {
                    if compact { ProgressView().controlSize(.mini) }
                    else { Text(model.tun_action) }
                } else {
                    if tun { Image(systemName: "point.3.connected.trianglepath.dotted") }
                    else { Image(systemName: enabled ? "checkmark.circle.fill" : "circle") }
                    if !compact { Text(tun ? "TUN \(value)" : "Proxy \(value)") }
                }
            }
            .font(.system(size: 13, weight: .medium))
            .frame(width: compact ? 36 : 106, height: 36)
            .foregroundStyle(enabled ? active_text : .primary)
            .background(enabled ? active_fill : .secondary.opacity(0.12), in: Capsule())
            .contentShape(Capsule())
        }
        .buttonStyle(.plain)
        .disabled(!(tun ? model.has_live_core : model.can_change_proxy) || model.is_busy || pending)
        .accessibilityLabel(tun ? "TUN" : "System Proxy")
        .accessibilityValue(value)
        .help(tun ? model.tun_action : (enabled ? "Turn off the macOS system proxy" : "Turn on the macOS system proxy"))
    }
}

struct OverviewView: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 17) {
                hero
                if !model.ready_to_start { setup }
                HStack(spacing: 12) {
                    metric("Download", icon: "arrow.down", value: byte_count(model.traffic.down) + "/s",
                           detail: byte_count(model.downloaded) + " received")
                    metric("Upload", icon: "arrow.up", value: byte_count(model.traffic.up) + "/s",
                           detail: byte_count(model.uploaded) + " sent")
                    metric("Connections", icon: "point.3.connected.trianglepath.dotted",
                           value: model.connections.count.formatted(), detail: "Active connections")
                }
                HStack(alignment: .top, spacing: 12) {
                    Surface {
                        VStack(alignment: .leading, spacing: 12) {
                            Text("Active Subscription").font(.headline)
                            HStack {
                                VStack(alignment: .leading, spacing: 4) {
                                    Text(model.saved.active?.name ?? "No subscription")
                                        .font(.system(size: 15, weight: .medium))
                                        .lineLimit(1)
                                    if let date = model.saved.active?.updated_at {
                                        Text("Updated \(date.formatted(.relative(presentation: .named)))")
                                            .font(.subheadline).foregroundStyle(.secondary)
                                    }
                                }
                                Spacer(minLength: 8)
                                Button("Manage") { model.selection = .subscriptions }
                            }
                        }
                    }
                    Surface {
                        VStack(alignment: .leading, spacing: 12) {
                            Text("Routing").font(.headline)
                            HStack {
                                VStack(alignment: .leading, spacing: 4) {
                                    Text(model.status?.mode.title ?? "—")
                                        .font(.system(size: 15, weight: .medium))
                                    Text(routing_detail)
                                        .font(.subheadline).foregroundStyle(.secondary)
                                }
                                Spacer(minLength: 8)
                                Button("View Rules") { model.selection = .rules }
                            }
                        }
                    }
                }
                if let error = model.live_error {
                    Label(error, systemImage: "exclamationmark.circle").font(.subheadline).foregroundStyle(.secondary)
                }
            }
            .padding(.horizontal, 28)
            .padding(.top, 16)
            .padding(.bottom, 28)
            .frame(maxWidth: 1150, alignment: .leading)
        }
    }

    private var routing_detail: String {
        guard model.has_live_core else { return "Clash is stopped" }
        if let count = model.rule_count { return "\(count.formatted()) rules" }
        return "\(model.groups.count.formatted()) proxy groups"
    }

    private func core_summary(_ title: String) -> some View {
        VStack(alignment: .leading, spacing: 5) {
            HStack(spacing: 9) {
                Text(title).font(.system(size: 20, weight: .semibold))
                StatusPill(title: model.phase.rawValue, color: model.has_live_core ? .blue : .secondary)
            }
            Text(model.version.map { "Version \($0)" } ?? model.saved.active?.name ?? "Local proxy engine")
                .font(.subheadline).foregroundStyle(.secondary)
                .lineLimit(1)
        }
    }

    private var hero: some View {
        Surface(padding: 20) {
            HStack(spacing: 15) {
                ViewThatFits(in: .horizontal) {
                    HStack(spacing: 15) {
                        BrandMark(icon: model.settings.icon, size: 51)
                        core_summary("Clash core")
                    }
                    core_summary("Clash")
                }
                Spacer(minLength: 0)
                if model.has_live_core || model.system_proxy_on {
                    VStack(alignment: .trailing, spacing: 6) {
                        Toggle("System Proxy", isOn: Binding(
                            get: { model.system_proxy_on },
                            set: { enabled in
                                if enabled != model.system_proxy_on {
                                    Task { await model.toggle_system_proxy() }
                                }
                            }
                        ))
                        .disabled(!model.can_change_proxy)
                        Toggle("TUN", isOn: Binding(
                            get: { model.tun_phase == .on },
                            set: { enabled in Task { await model.set_tun(enabled) } }
                        ))
                        .disabled(!model.has_live_core)
                    }
                    .toggleStyle(.switch)
                    .controlSize(.small)
                    .fixedSize()
                    .disabled(model.is_busy)
                    Divider().frame(height: 26)
                }
                if model.phase == .starting || model.phase == .stopping {
                    ProgressView().controlSize(.small)
                }
                Button {
                    Task { await model.toggle_core() }
                } label: {
                    Label(model.core_action_title,
                          systemImage: model.has_live_core ? "stop.fill" : "play.fill")
                }
                .buttonStyle(.borderedProminent)
                .controlSize(.large)
                .disabled(!model.ready_to_start)
            }
        }
    }

    private var setup: some View {
        Surface {
            VStack(alignment: .leading, spacing: 12) {
                Text("Get Started").font(.headline)
                HStack(spacing: 9) {
                    Label("Clash core executable", systemImage: model.core_path == nil ? "circle" : "checkmark.circle.fill")
                        .symbolRenderingMode(.hierarchical)
                    Spacer()
                    if model.core_path == nil {
                        Button("Choose Binary…") { model.choose_binary() }
                    }
                }
                Divider()
                HStack(spacing: 9) {
                    Label("Subscription", systemImage: model.saved.active == nil ? "circle" : "checkmark.circle.fill")
                        .symbolRenderingMode(.hierarchical)
                    Spacer()
                    if model.saved.active == nil {
                        Button("Open Subscriptions") { model.selection = .subscriptions }
                    }
                }
            }
        }
        .disabled(!model.storage_available)
    }

    private func metric(_ title: String, icon: String, value: String, detail: String) -> some View {
        Surface {
            VStack(alignment: .leading, spacing: 8) {
                Label(title, systemImage: icon).font(.subheadline.weight(.medium)).foregroundStyle(.secondary)
                Text(value).font(.system(size: 23, weight: .semibold, design: .rounded))
                    .monospacedDigit().lineLimit(1).minimumScaleFactor(0.7)
                Text(detail).font(.caption).foregroundStyle(.secondary).lineLimit(1)
            }
        }
        .accessibilityElement(children: .combine)
    }
}
