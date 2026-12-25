import AppKit
import SwiftUI

struct SubscriptionsView: View {
    @Environment(AppModel.self) private var model
    @State private var editor: SubscriptionEditor.Draft?
    @State private var removing: Subscription?

    var body: some View {
        VStack(spacing: 0) {
            PageControls {
                if model.refreshing_all { ProgressView().controlSize(.small) }
                Button("Refresh All", systemImage: "arrow.clockwise") {
                    Task { await model.refresh_all_subscriptions() }
                }
                .disabled(model.saved.subscriptions.isEmpty || model.refreshing_all || model.is_busy)
                Button {
                    editor = .init()
                } label: {
                    Label("Add Subscription", systemImage: "plus")
                }
                .buttonStyle(.borderedProminent)
                .disabled(!model.storage_available)
            }
            if model.saved.subscriptions.isEmpty {
                EmptyPage(title: "No subscriptions", icon: "tray",
                          message: "Add a subscription URL or choose a local YAML file.")
            } else {
                ScrollView {
                    LazyVStack(spacing: 10) {
                        ForEach(model.saved.subscriptions) { subscription in
                            subscription_row(subscription)
                        }
                    }
                    .padding(.horizontal, 28)
                    .padding(.bottom, 24)
                    .frame(maxWidth: 1050)
                }
            }
        }
        .sheet(item: $editor) { draft in
            SubscriptionEditor(draft: draft)
        }
        .confirmationDialog("Remove Subscription", isPresented: Binding(
            get: { removing != nil },
            set: { if !$0 { removing = nil } }
        ), titleVisibility: .visible, presenting: removing) { subscription in
            Button("Remove", role: .destructive) {
                Task { await model.delete_subscription(subscription.id) }
            }
        } message: { subscription in
            Text("Remove “\(subscription.name)” and its cached configuration?")
        }
    }

    private func subscription_row(_ subscription: Subscription) -> some View {
        let is_active = model.saved.active_id == subscription.id
        let source = subscription.url.isFileURL ? subscription.url.lastPathComponent : subscription.url.host() ?? ""
        let updated = subscription.updated_at.formatted(.relative(presentation: .named))
        return Surface(padding: 15) {
            HStack(spacing: 12) {
                Image(systemName: "doc.text")
                    .font(.system(size: 19, weight: .medium)).foregroundStyle(Color.blue)
                    .frame(width: 42, height: 42)
                    .background(Color.blue.opacity(0.10), in: RoundedRectangle(cornerRadius: 10))
                    .accessibilityHidden(true)
                VStack(alignment: .leading, spacing: 4) {
                    HStack(spacing: 8) {
                        Text(subscription.name).font(.headline).lineLimit(1)
                        if is_active { StatusPill(title: "Active", color: .blue) }
                    }
                    HStack(spacing: 6) {
                        ViewThatFits(in: .horizontal) {
                            Text("\(source) · Updated \(updated)")
                            Text("\(source) · \(subscription.updated_at.formatted(.relative(presentation: .named, unitsStyle: .abbreviated)))")
                            Text(source).truncationMode(.middle)
                        }
                        .lineLimit(1)
                        .help("\(source) · Updated \(updated)")
                        if let hours = subscription.refresh_interval_hours, hours > 0 {
                            Label("\(hours) h", systemImage: "clock.arrow.circlepath")
                                .fixedSize()
                                .help("Auto-refresh interval in hours")
                        }
                    }
                    .font(.subheadline).foregroundStyle(.secondary)
                    if let failure = model.refresh_failures[subscription.revision] {
                        Label("Auto-refresh failed", systemImage: "exclamationmark.triangle")
                            .font(.subheadline).foregroundStyle(.orange)
                            .help(failure.message)
                    }
                }
                Spacer(minLength: 8)
                if !is_active {
                    Button("Activate") { Task { await model.activate_subscription(subscription.id) } }
                }
                Button("Edit subscription", systemImage: "pencil") {
                    editor = .init(subscription)
                }
                .labelStyle(.iconOnly)
                .help("Edit subscription")
                Button("Refresh subscription", systemImage: "arrow.clockwise") {
                    Task { await model.refresh_subscription(subscription) }
                }
                .labelStyle(.iconOnly)
                .disabled(model.refreshing_all)
                .help("Refresh subscription")
                Menu {
                    Button("Edit…") { editor = .init(subscription) }
                    Button("Duplicate") { Task { await model.duplicate_subscription(subscription.id) } }
                    if is_active {
                        Button("Refresh") { Task { await model.refresh_subscription(subscription) } }
                            .disabled(model.refreshing_all)
                    }
                    Button("Reveal Config File") { model.reveal_subscription(subscription.id) }
                    Divider()
                    Button("Remove…", role: .destructive) { removing = subscription }
                } label: {
                    Image(systemName: "ellipsis.circle")
                }
                .menuIndicator(.hidden)
                .fixedSize()
                .accessibilityLabel("Subscription actions")
            }
            .allowsHitTesting(!model.is_busy)
        }
    }
}

struct SubscriptionEditor: View {
    @Environment(AppModel.self) private var model
    @Environment(\.dismiss) private var dismiss
    @State var draft: Draft

    struct Draft: Identifiable {
        let id = UUID()
        var subscription_id: UUID?
        var name = ""
        var link = ""
        var interval = "0"
        var overwrites = Set<UUID>()

        var refresh_interval_hours: Int? {
            guard let hours = Int(interval.trimmingCharacters(in: .whitespaces)), hours >= 0 else { return nil }
            return hours
        }

        init() {}

        init(_ subscription: Subscription) {
            subscription_id = subscription.id
            name = subscription.name
            link = subscription.url.absoluteString
            interval = String(subscription.refresh_interval_hours ?? 0)
            overwrites = subscription.overwrites
        }
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 19) {
            Text(draft.subscription_id == nil ? "Add Subscription" : "Edit Subscription")
                .font(.title2.weight(.semibold))
            Form {
                TextField("Name", text: $draft.name, prompt: Text("My subscription"))
                LabeledContent("URL") {
                    HStack(spacing: 8) {
                        TextField("Subscription URL", text: $draft.link, prompt: Text("https://… or file:///…"))
                            .labelsHidden()
                            .autocorrectionDisabled()
                        Button("Choose File…") { choose_file() }
                    }
                }
                LabeledContent("Auto-refresh") {
                    HStack(spacing: 8) {
                        TextField("Refresh interval in hours", text: $draft.interval)
                            .labelsHidden()
                            .frame(width: 65)
                        Text(draft.refresh_interval_hours == 1 ? "hour" : "hours")
                        Text(draft.refresh_interval_hours == nil ? "Enter a whole number ≥ 0" : "0 to disable")
                            .foregroundStyle(draft.refresh_interval_hours == nil ? Color.red : .secondary)
                    }
                }
            }
            .allowsHitTesting(!model.is_busy)
            SubscriptionOverwrites(overwrites: model.saved.overwrites, selected: $draft.overwrites)
                .disabled(model.is_busy)
            HStack {
                Spacer()
                if model.is_busy { ProgressView().controlSize(.small) }
                Button("Cancel") { dismiss() }.keyboardShortcut(.cancelAction)
                Button(draft.subscription_id == nil ? "Add" : "Save") {
                    guard let hours = draft.refresh_interval_hours else { return }
                    Task {
                        if await model.save_subscription(id: draft.subscription_id, name: draft.name,
                                                         link: draft.link, refresh_interval_hours: hours,
                                                         overwrites: draft.overwrites) {
                            dismiss()
                        }
                    }
                }
                .keyboardShortcut(.defaultAction)
                .disabled(draft.refresh_interval_hours == nil ||
                          draft.name.trimmingCharacters(in: .whitespaces).isEmpty ||
                          draft.link.trimmingCharacters(in: .whitespaces).isEmpty)
            }
            .allowsHitTesting(!model.is_busy)
        }
        .padding(22)
        .frame(width: 470)
        .fixedSize(horizontal: false, vertical: true)
        .interactiveDismissDisabled(model.is_busy)
    }

    private func choose_file() {
        let panel = NSOpenPanel()
        panel.message = "Choose a YAML configuration to copy into Clashy."
        panel.prompt = "Choose"
        guard panel.runModal() == .OK, let url = panel.url else { return }
        draft.link = url.absoluteString
        if draft.name.isEmpty { draft.name = url.deletingPathExtension().lastPathComponent }
    }
}

private struct SubscriptionOverwrites: View {
    let overwrites: [ConfigOverwrite]
    @Binding var selected: Set<UUID>
    @State private var expanded = false

    var body: some View {
        DisclosureGroup(isExpanded: $expanded) {
            if overwrites.isEmpty {
                Text("Add an overwrite on the Overwrites page to use it here.")
                    .font(.subheadline).foregroundStyle(.secondary)
            } else {
                VStack(alignment: .leading, spacing: 9) {
                    List(overwrites) { item in
                        HStack {
                            if item.is_global {
                                Toggle(item.name, isOn: .constant(true)).labelsHidden().disabled(true)
                                Text(item.name).accessibilityHidden(true)
                                Spacer()
                                GlobalOverwriteLabel()
                            } else {
                                Toggle(item.name, isOn: Binding(
                                    get: { selected.contains(item.id) },
                                    set: { enabled in
                                        if enabled { selected.insert(item.id) }
                                        else { selected.remove(item.id) }
                                    }
                                ))
                            }
                        }
                        .toggleStyle(.checkbox)
                        .lineLimit(1)
                        .frame(height: 28)
                        .help("\(item.name) · Priority \(item.priority)")
                    }
                    .listStyle(.plain)
                    .frame(height: CGFloat(min(overwrites.count, 6) * 36))
                    .clipShape(RoundedRectangle(cornerRadius: 10))
                    .overlay { RoundedRectangle(cornerRadius: 10).strokeBorder(.primary.opacity(0.12)) }
                    Text("Highest priority first, then by name. Global overwrites are always included.")
                        .font(.subheadline).foregroundStyle(.secondary)
                }
                .padding(.top, 6)
            }
        } label: {
            HStack {
                Text("Overwrites").font(.headline)
                Spacer()
                let count = overwrites.count { $0.is_global || selected.contains($0.id) }
                Text("\(count) applied").font(.subheadline).foregroundStyle(.secondary)
            }
            .contentShape(Rectangle())
            .onTapGesture { expanded.toggle() }
        }
    }
}
