import SwiftUI

private enum ProxyLayout: String {
    case lines, cards

    var columns: [GridItem] {
        switch self {
        case .lines: [GridItem(.flexible())]
        case .cards: [GridItem(.adaptive(minimum: 162, maximum: 162), spacing: 10)]
        }
    }
}

struct ProxiesView: View {
    @Environment(AppModel.self) private var model
    @Environment(\.layoutDirection) private var layout_direction
    @AppStorage("proxy_groups_width_ratio") private var groups_ratio = 0.5
    @GestureState private var divider_offset: CGFloat = 0
    @State private var selection: String?

    private var active_group: ProxyGroup? {
        model.groups.first { $0.id == selection } ?? model.groups.first(where: \.is_selector) ?? model.groups.first
    }

    var body: some View {
        VStack(spacing: 0) {
            PageHeading(title: "Proxies") {
                Button("Refresh", systemImage: "arrow.clockwise") {
                    Task { await model.refresh_groups() }
                }
                .disabled(!model.has_live_core)
            }
            if !model.has_live_core {
                EmptyPage(title: "Clash is stopped", icon: "arrow.triangle.branch", message: "Start Clash to see your proxy groups.")
            } else if let group = active_group {
                GeometryReader { geometry in
                    columns(group, width: geometry.size.width)
                }
                .background(.background)
                .clipShape(RoundedRectangle(cornerRadius: 12))
                .overlay { RoundedRectangle(cornerRadius: 12).strokeBorder(.primary.opacity(0.09)) }
                .padding(.horizontal, 28)
                .padding(.bottom, 24)
            } else {
                EmptyPage(title: "No proxy groups", icon: "arrow.triangle.branch",
                          message: "The active configuration has no proxy groups.")
            }
        }
        .task(id: model.workspace_visible && model.has_live_core) {
            // Read the core's history and automatic selections without starting a test.
            while model.workspace_visible, model.has_live_core, !Task.isCancelled {
                await model.refresh_groups()
                try? await Task.sleep(for: .seconds(5))
            }
        }
    }

    private func columns(_ group: ProxyGroup, width: CGFloat) -> some View {
        let divider_width: CGFloat = 1
        let min_groups: CGFloat = 204
        let min_proxies: CGFloat = 275
        let available = max(width - divider_width, min_groups + min_proxies)
        let direction: CGFloat = layout_direction == .rightToLeft ? -1 : 1
        func constrained(_ width: CGFloat) -> CGFloat {
            min(max(width, min_groups), available - min_proxies)
        }

        // Resizing the window can constrain the split without changing the user's preference.
        let initial = constrained(available * groups_ratio)
        let current = constrained(initial + direction * divider_offset)
        func resize(by offset: CGFloat) {
            let adjusted = constrained(initial + offset)
            if adjusted != initial { groups_ratio = adjusted / available }
        }

        return HStack(spacing: 0) {
            groups_panel(group, layout: .lines).frame(width: current)
            Divider()
                .frame(width: divider_width)
                .padding(.horizontal, 4)
                .contentShape(Rectangle())
                .pointerStyle(.columnResize)
                .gesture(DragGesture(minimumDistance: 1, coordinateSpace: .global)
                    .updating($divider_offset) { drag, offset, _ in offset = drag.translation.width }
                    .onEnded { drag in resize(by: direction * drag.translation.width) })
                .allowsWindowActivationEvents()
                .accessibilityElement()
                .accessibilityLabel("Groups column width")
                .accessibilityValue(Text(current / available, format: .percent.precision(.fractionLength(0))))
                .accessibilityAdjustableAction { adjustment in
                    resize(by: available * (adjustment == .increment ? 0.05 : -0.05))
                }
                .frame(width: divider_width)
                .zIndex(1)
            ProxyTargets(group: group)
                .id(group.id)
                .frame(maxWidth: .infinity)
        }
    }

    private func groups_panel(_ current: ProxyGroup, layout: ProxyLayout) -> some View {
        VStack(spacing: 0) {
            HStack {
                Text("Groups").font(.headline)
                Spacer()
                Text(model.groups.count, format: .number).foregroundStyle(.secondary).monospacedDigit()
            }
            .frame(height: 56)
            .padding(.horizontal, 16)
            Divider()
            ProxyGrid(layout: layout) {
                ForEach(model.groups) { group in
                    ProxyItem(layout: layout, name: group.name, type: group.type,
                              target: group.now, selected: group.id == current.id) {
                        selection = group.id
                    }
                }
            }
        }
        .background(.primary.opacity(0.025))
    }
}

private struct ProxyTargets: View {
    let group: ProxyGroup
    @Environment(AppModel.self) private var model
    @AppStorage("proxy_layout") private var layout = ProxyLayout.lines
    @State private var filter = ""
    @State private var position = ScrollPosition(idType: Int.self)

    @ViewBuilder private func controls(_ endpoints: [String]) -> some View {
        HStack(spacing: 8) {
            let title = filter.isEmpty ? "Test latency for all endpoints" : "Test latency for matching endpoints"
            Button(title, systemImage: "gauge.with.dots.needle.50percent") {
                model.test_latency(endpoints, in: group)
            }
            .labelStyle(.iconOnly)
            .help(title)
            .disabled(model.is_busy || endpoints.isEmpty || !model.testing_proxies.isDisjoint(with: endpoints))
            Picker("View as", selection: $layout) {
                Label("Lines", systemImage: "list.bullet").tag(ProxyLayout.lines)
                Label("Cards", systemImage: "square.grid.2x2").tag(ProxyLayout.cards)
            }
            .pickerStyle(.segmented)
            .labelsHidden()
            .labelStyle(.iconOnly)
            .fixedSize()
            .help("Show proxies as lines or cards")
        }
        FilterField(title: "Filter proxies", text: $filter, width: 142)
    }

    var body: some View {
        let all = group.all
        let targets = filter.isEmpty ? all : all.filter { $0.localizedCaseInsensitiveContains(filter) }
        let endpoints = targets.filter { model.proxy_targets[$0]?.is_endpoint == true }
        VStack(spacing: 0) {
            HStack(spacing: 8) {
                VStack(alignment: .leading, spacing: 3) {
                    Text(group.name).font(.headline)
                        .help(group.is_selector ? group.name : "\(group.name) · Managed by Clash")
                    if let target = group.now, !target.isEmpty {
                        let visible_index = targets.firstIndex(of: target)
                        let index = visible_index ?? all.firstIndex(of: target)
                        Button("Current · \(target)") {
                            guard let index else { return }
                            if visible_index == nil { filter = "" }
                            withAnimation { position.scrollTo(id: index, anchor: .center) }
                        }
                        .buttonStyle(.plain)
                        .font(.caption)
                        .foregroundStyle(.tint)
                        .help("Scroll to \(target)")
                        .disabled(index == nil)
                    } else {
                        Text(group.type).font(.caption).foregroundStyle(.secondary)
                    }
                }
                .lineLimit(1)
                .frame(minWidth: 92, alignment: .leading)
                Spacer(minLength: 0)
                ViewThatFits(in: .horizontal) {
                    HStack(spacing: 8) { controls(endpoints) }
                    VStack(alignment: .trailing, spacing: 4) { controls(endpoints) }.padding(.vertical, 6)
                }
                .layoutPriority(1)
            }
            .frame(minHeight: 56)
            .padding(.horizontal, 12)
            Divider()
            if targets.isEmpty {
                EmptyPage(title: filter.isEmpty ? "No proxies" : "No matching proxies", icon: "magnifyingglass",
                          message: filter.isEmpty ? "This group has no targets." : "Try another name.")
            } else {
                ProxyGrid(layout: layout) {
                    ForEach(targets.enumerated(), id: \.offset) { _, name in
                        let proxy = model.proxy_targets[name]
                        let endpoint = proxy?.is_endpoint == true
                        let current = endpoint ? nil : model.groups.first { $0.id == name }?.now
                        ProxyItem(layout: layout, name: name, type: proxy?.type ?? "Proxy",
                                  target: current, selected: group.now == name,
                                  latency: endpoint ? LatencyButton(name: name, group: group) : nil,
                                  action: group.is_selector ? {
                                      Task { await model.choose_proxy(name, group: group) }
                                  } : nil)
                    }
                }
                .scrollPosition($position)
            }
        }
    }
}

private struct LatencyButton: View {
    let name: String
    let group: ProxyGroup
    @Environment(AppModel.self) private var model

    var body: some View {
        let testing = model.testing_proxies.contains(name)
        let delay = model.proxy_targets[name]?.latency(in: group)
        let (label, color): (String, Color) = if testing {
            ("Testing…", .accentColor)
        } else if let delay {
            delay > 0 ? ("\(delay) ms", .green) : ("Failed", .red)
        } else {
            ("Test", .cyan)
        }
        Button {
            model.test_latency([name], in: group)
        } label: {
            Text(label)
                .font(.subheadline.weight(.medium))
                .monospacedDigit()
                .foregroundStyle(color)
                .padding(.horizontal, 6)
                .frame(minWidth: 44, minHeight: 22, alignment: .trailing)
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .disabled(testing || model.is_busy)
        .accessibilityLabel("Test latency for \(name)")
        .accessibilityValue(label)
        .help("Test latency for \(name)")
    }
}

private struct ProxyGrid<Content: View>: View {
    let layout: ProxyLayout
    @ViewBuilder var content: Content

    var body: some View {
        ScrollView {
            LazyVGrid(columns: layout.columns, spacing: layout == .cards ? 10 : 4) {
                content
            }
            .scrollTargetLayout()
            .padding(10)
        }
    }
}

private struct ProxyItem: View {
    let layout: ProxyLayout
    let name: String
    let type: String
    let target: String?
    let selected: Bool
    var latency: LatencyButton? = nil
    let action: (() -> Void)?
    @State private var hovered = false

    private var detail: String {
        if let target, !target.isEmpty { return target }
        return type
    }

    var body: some View {
        Group {
            if let action {
                Button(action: action) { label }
                    .buttonStyle(.plain)
                    .onHover { hovered = $0 }
            } else {
                label
            }
        }
        .accessibilityElement(children: .combine)
        .accessibilityAddTraits(selected ? .isSelected : [])
        .help([name, type, target].compactMap { $0 }.joined(separator: " · "))
        .overlay(alignment: .bottomTrailing) {
            latency?.padding(.trailing, 6).padding(.bottom, layout == .cards ? 5 : 3)
        }
    }

    private var label: some View {
        let card = layout == .cards
        let shape = RoundedRectangle(cornerRadius: card ? 11 : 8, style: .continuous)
        return Group {
            if card {
                VStack(alignment: .leading, spacing: 5) {
                    HStack {
                        Text(type).font(.caption.weight(.medium)).foregroundStyle(.secondary)
                        Spacer(minLength: 4)
                        indicator
                    }
                    title.lineLimit(target == nil ? 2 : 1)
                    if target != nil { subtitle }
                    Spacer(minLength: latency == nil ? 0 : 14)
                }
            } else {
                HStack(spacing: 11) {
                    indicator
                    VStack(alignment: .leading, spacing: 3) {
                        title.lineLimit(1)
                        subtitle
                    }
                    Spacer(minLength: latency == nil ? 0 : 58)
                }
            }
        }
        .padding(.horizontal, 12)
        .padding(.vertical, card ? 10 : 7)
        .frame(maxWidth: .infinity, alignment: .leading)
        .frame(height: card ? 100 : 52)
        .background {
            if card { shape.fill(.background) }
            if selected { shape.fill(.blue.opacity(hovered ? 0.18 : 0.12)) }
            else if hovered { shape.fill(.primary.opacity(0.05)) }
        }
        .overlay {
            shape.strokeBorder(selected ? Color.blue.opacity(0.6) : .primary.opacity(card ? 0.12 : 0))
        }
        .contentShape(Rectangle())
    }

    private var title: some View {
        Text(name).font(.system(size: 14, weight: .medium)).truncationMode(.middle)
    }

    private var subtitle: some View {
        ViewThatFits(in: .horizontal) {
            if layout == .lines, target != nil {
                HStack(spacing: 4) {
                    Text(type)
                    target_label
                }
                .fixedSize()
            }
            target_label
        }
        .font(.subheadline)
        .foregroundStyle(.secondary)
    }

    private var target_label: some View {
        HStack(spacing: 4) {
            if target != nil {
                Image(systemName: "arrow.turn.down.right").accessibilityLabel("Current target")
            }
            Text(detail).lineLimit(1).truncationMode(.middle)
        }
    }

    private var indicator: some View {
        Image(systemName: selected ? "checkmark.circle.fill" : (target == nil ? "circle" : "arrow.triangle.branch"))
            .font(.system(size: 16))
            .foregroundStyle(selected ? Color.blue : .secondary.opacity(0.65))
            .accessibilityHidden(true)
    }
}
