import SwiftUI

struct ConnectionsView: View {
    @Environment(AppModel.self) private var model
    @State private var filter = ""
    @State private var selected: Connection.ID?
    @State private var sort_order = [KeyPathComparator(\Connection.download_rate, order: .reverse)]

    var body: some View {
        let connections = visible_connections
        let count = model.connections.count
        let subtitle = filter.isEmpty ? "\(count) active" : "\(connections.count) of \(count) active"
        VStack(spacing: 0) {
            PageControls {
                Text(subtitle).foregroundStyle(.secondary)
                Spacer(minLength: 0)
                HStack(spacing: 8) {
                    FilterField(title: "Filter connections", text: $filter, width: 160)
                    ViewThatFits(in: .horizontal) {
                        HStack(spacing: 8) { close_buttons(connections) }
                        VStack(alignment: .trailing, spacing: 5) { close_buttons(connections) }
                    }
                    .disabled(!model.has_live_core || model.is_busy)
                }
            }
            if !model.has_live_core {
                EmptyPage(title: "Clash is stopped", icon: "point.3.connected.trianglepath.dotted",
                          message: "Start Clash to see live connections.")
            } else if connections.isEmpty {
                EmptyPage(title: filter.isEmpty ? "No active connections" : "No matching connections",
                          icon: "point.3.connected.trianglepath.dotted",
                          message: filter.isEmpty ? "Connections appear here when traffic passes through Clash." : "Try a different host, process, or route.")
            } else {
                Table(connections, selection: $selected, sortOrder: $sort_order) {
                    TableColumn("Destination", value: \.destination) { connection in
                        Text(connection.destination).help(connection.destination)
                    }.width(min: 110, ideal: 160)
                    TableColumn("Download", sortUsing: KeyPathComparator(\.download_rate)) { connection in
                        Text(byte_count(connection.download_rate) + "/s").monospacedDigit()
                    }.width(min: 78, ideal: 88)
                    TableColumn("Upload", sortUsing: KeyPathComparator(\.upload_rate)) { connection in
                        Text(byte_count(connection.upload_rate) + "/s").monospacedDigit()
                    }.width(min: 70, ideal: 88)
                    TableColumn("Process", value: \.process) { connection in
                        Text(connection.process.isEmpty ? "—" : connection.process)
                    }.width(min: 59, ideal: 90)
                    TableColumn("Route", value: \.route) { connection in
                        Text(connection.route.isEmpty ? "—" : connection.route).help(connection.route)
                    }.width(min: 59, ideal: 90)
                    TableColumn("Received", sortUsing: KeyPathComparator(\.download)) { connection in
                        Text(byte_count(connection.download)).monospacedDigit()
                    }.width(min: 73, ideal: 77)
                    TableColumn("Sent", sortUsing: KeyPathComparator(\.upload)) { connection in
                        Text(byte_count(connection.upload)).monospacedDigit()
                    }.width(min: 60, ideal: 69)
                }
                .monitor_table()
                if let connection = connections.first(where: { $0.id == selected }) {
                    HStack(spacing: 10) {
                        VStack(alignment: .leading, spacing: 4) {
                            Text(connection.destination).font(.headline).lineLimit(1).textSelection(.enabled)
                            Text("\(connection.metadata.network.uppercased()) · Port \(connection.metadata.destinationPort) · \(connection.rule) \(connection.rulePayload)")
                                .font(.caption).foregroundStyle(.secondary).lineLimit(1)
                        }
                        Spacer()
                        Button("Close Connection") {
                            Task { await model.close_connection(connection.id) }
                        }
                    }
                    .padding(.horizontal, 28)
                    .padding(.bottom, 18)
                }
            }
        }
    }

    @ViewBuilder private func close_buttons(_ matches: [Connection]) -> some View {
        if !filter.isEmpty {
            Button("Close filtered", role: .destructive) {
                let ids = Set(matches.map(\.id))
                Task {
                    if await model.close_filtered_connections(ids), let selected, ids.contains(selected) {
                        self.selected = nil
                    }
                }
            }
            .disabled(matches.isEmpty)
            .help("Close only the connections matching the current filter")
        }
        Button("Close All", role: .destructive) {
            Task {
                if await model.close_all_connections() { selected = nil }
            }
        }
        .disabled(model.connections.isEmpty)
        .accessibilityLabel("Close all connections")
        .help("Close all active connections, including those hidden by the filter")
    }

    private var visible_connections: [Connection] {
        let matches = filter.isEmpty ? model.connections : model.connections.filter {
            $0.destination.localizedCaseInsensitiveContains(filter)
                || $0.process.localizedCaseInsensitiveContains(filter)
                || $0.route.localizedCaseInsensitiveContains(filter)
        }
        // The core can return equal-rate connections in a different order on each poll.
        return matches.sorted(using: sort_order + [KeyPathComparator(\.id)])
    }
}

struct LogsView: View {
    @Environment(AppModel.self) private var model
    @State private var filter = ""
    @State private var level = "all"
    @State private var follow = true
    @State private var last_visible: LogEntry.ID?

    var body: some View {
        // SwiftUI retains this page after close. Only observe the log while visible.
        if model.workspace_visible {
            content
        }
    }

    private var content: some View {
        let logs = model.log.entries
        let entries = visible_logs(logs)
        return VStack(spacing: 0) {
            PageControls {
                Picker("Level", selection: $level) {
                    Text("All").tag("all")
                    ForEach(["debug", "info", "warning", "error", "core"], id: \.self) { current in
                        Text(current.capitalized).tag(current)
                    }
                }
                .fixedSize()
                Toggle("Follow", isOn: $follow).toggleStyle(.switch).controlSize(.small)
                Spacer(minLength: 0)
                FilterField(title: "Filter messages", text: $filter)
                Button("Clear", systemImage: "trash") { model.log.clear() }
                    .labelStyle(.iconOnly)
                    .disabled(logs.isEmpty)
                    .help("Clear logs")
            }

            if entries.isEmpty {
                EmptyPage(title: logs.isEmpty ? "No log messages" : "No matching messages", icon: "terminal",
                          message: logs.isEmpty ? "Messages from the Clash core will appear here." : "Try a different search or log level.")
            } else {
                ScrollView {
                    LazyVStack(alignment: .leading, spacing: 0) {
                        ForEach(entries) { entry in
                            log_row(entry)
                        }
                    }
                    .scrollTargetLayout()
                    .padding(10)
                }
                .defaultScrollAnchor(.bottom, for: .alignment)
                .defaultScrollAnchor(follow ? .bottom : nil, for: .initialOffset)
                .defaultScrollAnchor(follow ? .bottom : nil, for: .sizeChanges)
                .scrollPosition(id: $last_visible, anchor: .bottom)
                .onChange(of: follow ? entries.last?.id : nil, initial: true) {
                    if follow { last_visible = entries.last?.id }
                }
                .background(.background, in: RoundedRectangle(cornerRadius: 11))
                .clipShape(RoundedRectangle(cornerRadius: 11))
                .overlay { RoundedRectangle(cornerRadius: 11).strokeBorder(.primary.opacity(0.09)) }
                .padding(.horizontal, 28)
                .padding(.bottom, 24)
            }
        }
    }

    private func visible_logs(_ logs: [LogEntry]) -> [LogEntry] {
        guard level != "all" || !filter.isEmpty else { return logs }
        return logs.filter {
            (level == "all" || $0.level == level) &&
            (filter.isEmpty || $0.message.localizedCaseInsensitiveContains(filter))
        }
    }

    private func log_row(_ entry: LogEntry) -> some View {
        HStack(alignment: .top, spacing: 11) {
            Text(entry.time.formatted(date: .omitted, time: .standard))
                .foregroundStyle(.secondary)
                .frame(width: 75, alignment: .leading)
            Text(entry.level.uppercased())
                .foregroundStyle(entry.level == "error" ? .red : entry.level == "warning" ? .orange : .blue)
                .frame(width: 59, alignment: .leading)
            Text(entry.message).textSelection(.enabled)
                .frame(maxWidth: .infinity, alignment: .leading)
        }
        .font(.system(size: 11, design: .monospaced))
        .padding(.horizontal, 7)
        .padding(.vertical, 5)
    }
}

extension View {
    func monitor_table() -> some View {
        clipShape(RoundedRectangle(cornerRadius: 11))
            .overlay { RoundedRectangle(cornerRadius: 11).strokeBorder(.primary.opacity(0.09)) }
            .padding(.horizontal, 28)
            .padding(.bottom, 18)
    }
}
