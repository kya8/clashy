import SwiftUI

struct OverwritesView: View {
    @Environment(AppModel.self) private var model
    @State private var editor: ConfigOverwrite?
    @State private var removing: ConfigOverwrite?

    var body: some View {
        VStack(spacing: 0) {
            PageControls {
                Text("Higher priorities run first. Ties are sorted by name.")
                    .foregroundStyle(.secondary)
                Spacer()
                Button("Add Overwrite", systemImage: "plus") { editor = ConfigOverwrite() }
                    .buttonStyle(.borderedProminent)
            }
            if model.saved.overwrites.isEmpty {
                EmptyPage(title: "No overwrites", icon: "curlybraces",
                          message: "Add a YAML overlay or JavaScript to customize your subscriptions.")
            } else {
                ScrollView {
                    LazyVStack(spacing: 10) {
                        ForEach(model.saved.overwrites) { overwrite in
                            overwrite_row(overwrite)
                        }
                    }
                    .padding(.horizontal, 28)
                    .padding(.bottom, 24)
                    .frame(maxWidth: 1050)
                }
            }
        }
        .disabled(!model.storage_available || model.is_busy)
        .sheet(item: $editor) { OverwriteEditor(draft: $0) }
        .confirmationDialog("Remove Overwrite", isPresented: Binding(
            get: { removing != nil },
            set: { if !$0 { removing = nil } }
        ), titleVisibility: .visible, presenting: removing) { overwrite in
            Button("Remove", role: .destructive) {
                Task { await model.delete_overwrite(overwrite.id) }
            }
        } message: { overwrite in
            Text("Remove “\(overwrite.name)” from Clashy and all subscriptions?")
        }
    }

    private func overwrite_row(_ overwrite: ConfigOverwrite) -> some View {
        Surface(padding: 15) {
            HStack(spacing: 12) {
                Image(systemName: overwrite.mode == .yaml ? "curlybraces" : "chevron.left.forwardslash.chevron.right")
                    .font(.system(size: 18, weight: .medium))
                    .foregroundStyle(.blue)
                    .frame(width: 42, height: 42)
                    .background(.blue.opacity(0.10), in: RoundedRectangle(cornerRadius: 10))
                    .accessibilityHidden(true)
                VStack(alignment: .leading, spacing: 5) {
                    Text(overwrite.name).font(.system(size: 15, weight: .medium))
                        .lineLimit(1).help(overwrite.name)
                    Text("\(overwrite.mode.title) · Priority \(overwrite.priority)")
                        .font(.subheadline).foregroundStyle(.secondary)
                }
                Spacer(minLength: 4)
                scope(overwrite).frame(width: 120, alignment: .leading)
                Button("Edit…") { editor = overwrite }.fixedSize()
                Menu {
                    Button("Duplicate…") {
                        editor = ConfigOverwrite(name: "\(overwrite.name) copy", priority: overwrite.priority,
                                                 mode: overwrite.mode, source: overwrite.source)
                    }
                    Button("Remove…", role: .destructive) { removing = overwrite }
                } label: {
                    Image(systemName: "ellipsis.circle")
                }
                .menuIndicator(.hidden)
                .fixedSize()
                .accessibilityLabel("Overwrite actions")
            }
        }
    }

    @ViewBuilder private func scope(_ overwrite: ConfigOverwrite) -> some View {
        if overwrite.is_global {
            GlobalOverwriteLabel()
        } else {
            let names = model.saved.subscriptions.filter { $0.overwrites.contains(overwrite.id) }.map(\.name)
            if names.isEmpty {
                Text("Not assigned").foregroundStyle(.secondary)
                    .help("Edit a subscription to assign this overwrite.")
            } else {
                HStack(spacing: 6) {
                    Image(systemName: "tray").foregroundStyle(.secondary)
                    Text(names.count == 1 ? names[0] : "\(names.count) subscriptions").lineLimit(1)
                }
                .help(names.joined(separator: ", "))
            }
        }
    }
}

struct GlobalOverwriteLabel: View {
    var body: some View {
        HStack(spacing: 5) {
            Image(systemName: "globe")
            Text("Global")
        }
        .font(.system(size: 12, weight: .medium))
        .foregroundStyle(.blue)
        .padding(.horizontal, 9)
        .padding(.vertical, 4)
        .background(.blue.opacity(0.10), in: Capsule())
    }
}

private struct OverwriteEditor: View {
    @Environment(AppModel.self) private var model
    @Environment(\.dismiss) private var dismiss
    @State private var draft: ConfigOverwrite
    @State private var priority: String
    @State private var shows_help = false

    init(draft: ConfigOverwrite) {
        _draft = State(initialValue: draft)
        _priority = State(initialValue: String(draft.priority))
    }

    var body: some View {
        let original = model.saved.overwrites.first { $0.id == draft.id }
        let is_yaml = draft.mode == .yaml
        let number = UInt(priority)
        VStack(alignment: .leading, spacing: 18) {
            Text(original == nil ? "Add Overwrite" : "Edit Overwrite")
                .font(.title2.weight(.semibold))
            Form {
                TextField("Name", text: $draft.name)
                LabeledContent("Priority") {
                    TextField("Priority", text: $priority).labelsHidden().frame(width: 90)
                    Text(number == nil ? "Enter a whole number ≥ 0" : "Higher priorities run first")
                        .foregroundStyle(number == nil ? Color.red : .secondary)
                }
                HStack {
                    Picker("Format", selection: $draft.mode) {
                        Text(OverwriteMode.yaml.title).tag(OverwriteMode.yaml)
                        Text(OverwriteMode.javascript.title).tag(OverwriteMode.javascript)
                    }
                    .fixedSize()
                    if is_yaml {
                        Button { shows_help = true } label: { Image(systemName: "questionmark.circle") }
                            .accessibilityLabel("YAML overlay syntax help")
                            .help("YAML overlay syntax")
                    }
                }
                Toggle("Apply to all subscriptions", isOn: $draft.is_global)
                    .toggleStyle(.checkbox)
            }
            if draft.is_global, model.saved.subscriptions.contains(where: { $0.overwrites.contains(draft.id) }) {
                Text("Saving as global removes individual subscription assignments.")
                    .font(.subheadline).foregroundStyle(.secondary)
            }
            if !is_yaml {
                Text("Define `overwrite(upstream)` to return a new configuration. The input is read-only.")
                    .font(.subheadline).foregroundStyle(.secondary)
            }
            OverwriteSourceEditor(source: $draft.source, mode: draft.mode)
                .padding(9)
                .background(.background, in: RoundedRectangle(cornerRadius: 9))
                .overlay { RoundedRectangle(cornerRadius: 9).strokeBorder(.primary.opacity(0.12)) }
                .accessibilityLabel(is_yaml ? "YAML overlay source" : "JavaScript overwrite source")
            HStack {
                Menu("Insert Example") {
                    let examples = is_yaml ? Configuration.example_overlays : Configuration.example_scripts
                    ForEach(examples, id: \.title) { example in
                        Button(example.title) { draft.source = example.source }
                    }
                }
                .fixedSize()
                .help("Replace the editor contents with an example.")
                Spacer()
                if model.is_busy { ProgressView().controlSize(.small) }
                Button("Cancel") { dismiss() }.keyboardShortcut(.cancelAction)
                Button(original == nil ? "Add" : "Save") {
                    guard let number else { return }
                    draft.priority = number
                    Task {
                        if await model.save_overwrite(draft) { dismiss() }
                    }
                }
                .buttonStyle(.borderedProminent)
                .keyboardShortcut(.defaultAction)
                .disabled(number == nil || draft.name.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty ||
                          (draft == original && number == draft.priority))
            }
        }
        .padding(22)
        .frame(minWidth: 495, idealWidth: 680, maxWidth: .infinity,
               minHeight: 420, idealHeight: 520, maxHeight: .infinity)
        .presentationSizing(.fitted)
        .disabled(model.is_busy)
        .interactiveDismissDisabled(model.is_busy)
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
                    Text("Clashy runs higher priorities first, sorting ties by name, then applies your Clash core overrides. Each YAML overlay runs these operations in the order shown.")
                    Text("**merge** updates nested mappings. Scalars, lists, and nulls replace the values at their keys.")
                    Text("**prepend** and **append** map configuration paths to lists. They insert items in the order you write them and create lists at missing paths.")
                    Text("**remove** takes a list of paths to delete. Missing fields are ignored.")
                    Text("Paths start with `/` and follow mapping keys, as in `/dns/nameserver`. Use `~1` for a slash inside a key and `~0` for a tilde.")
                    Text(verbatim: Configuration.overlay_guide)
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
