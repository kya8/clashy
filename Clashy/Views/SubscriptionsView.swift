import SwiftUI

struct SubscriptionsView: View {
    @Environment(AppModel.self) private var model
    @State private var editor: SubscriptionEditor.Draft?
    @State private var removing: Subscription?

    var body: some View {
        VStack(spacing: 0) {
            PageHeading(title: "Subscriptions", subtitle: "Download and switch Mihomo configurations") {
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
                          message: "Add a subscription URL to download your first configuration.")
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
            Text("Remove “\(subscription.name)” and its downloaded configuration?")
        }
    }

    private func subscription_row(_ subscription: Subscription) -> some View {
        let is_active = model.saved.active_id == subscription.id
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
                    Text("\(subscription.url.host() ?? "Subscription") · Updated \(subscription.updated_at.formatted(.relative(presentation: .named)))")
                        .font(.subheadline).foregroundStyle(.secondary).lineLimit(1)
                }
                Spacer(minLength: 8)
                if !is_active {
                    Button("Activate") { Task { await model.activate_subscription(subscription.id) } }
                }
                Button {
                    Task { await model.refresh_subscription(subscription) }
                } label: {
                    Image(systemName: "arrow.clockwise")
                }
                .help("Refresh subscription")
                .accessibilityLabel("Refresh subscription")
                Menu {
                    Button("Edit…") { editor = .init(subscription) }
                    if is_active {
                        Button("Refresh") { Task { await model.refresh_subscription(subscription) } }
                    }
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

        init() {}

        init(_ subscription: Subscription) {
            subscription_id = subscription.id
            name = subscription.name
            link = subscription.url.absoluteString
        }
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 19) {
            Text(draft.subscription_id == nil ? "Add Subscription" : "Edit Subscription")
                .font(.title2.weight(.semibold))
            Form {
                TextField("Name", text: $draft.name, prompt: Text("My subscription"))
                TextField("URL", text: $draft.link, prompt: Text("https://"))
                    .autocorrectionDisabled()
            }
            .allowsHitTesting(!model.is_busy)
            HStack {
                Spacer()
                if model.is_busy { ProgressView().controlSize(.small) }
                Button("Cancel") { dismiss() }.keyboardShortcut(.cancelAction)
                Button(draft.subscription_id == nil ? "Download" : "Save") {
                    Task {
                        if await model.save_subscription(id: draft.subscription_id, name: draft.name, link: draft.link) {
                            dismiss()
                        }
                    }
                }
                .keyboardShortcut(.defaultAction)
                .disabled(draft.name.trimmingCharacters(in: .whitespaces).isEmpty ||
                          draft.link.trimmingCharacters(in: .whitespaces).isEmpty)
            }
            .allowsHitTesting(!model.is_busy)
        }
        .padding(22)
        .frame(width: 470)
        .interactiveDismissDisabled(model.is_busy)
    }
}
