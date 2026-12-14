import SwiftUI

struct RulesView: View {
    @Environment(AppModel.self) private var model
    @State private var browser: RuleBrowser?
    @State private var failure: String?
    @State private var request = RuleQuery()
    @State private var reload = 0

    var body: some View {
        VStack(spacing: 0) {
            PageHeading(title: "Rules", subtitle: "Evaluated in order from top to bottom") {
                FilterField(title: "Filter rules", text: Binding(
                    get: { request.filter },
                    set: { request = RuleQuery(filter: $0) }
                ))
                Button("Refresh", systemImage: "arrow.clockwise") { reload += 1 }
                    .labelStyle(.iconOnly)
                    .help("Refresh rules")
                    .disabled(!model.has_live_core)
            }
            if !model.has_live_core {
                EmptyPage(title: "Mihomo is stopped", icon: "list.bullet.rectangle",
                          message: "Start Mihomo to inspect the active rules.")
            } else {
                VStack(spacing: 0) {
                    if let browser {
                        RuleResults(browser: browser, request: $request)
                            .id(ObjectIdentifier(browser))
                    } else if let failure {
                        EmptyPage(title: "Couldn’t load rules", icon: "exclamationmark.triangle", message: failure)
                    } else {
                        ProgressView("Loading rules…").frame(maxWidth: .infinity, maxHeight: .infinity)
                    }
                }
                .task(id: [model.rules_revision, reload]) {
                    browser = nil
                    failure = nil
                    request.page = 1
                    do {
                        browser = try await model.load_rules()
                    } catch {
                        if !Task.isCancelled { failure = error.localizedDescription }
                    }
                }
                .onDisappear { browser = nil }
            }
        }
    }
}

private struct RuleResults: View {
    let browser: RuleBrowser
    @Binding var request: RuleQuery
    @State private var result: RulePage?
    @State private var page_input = ""

    var body: some View {
        let query = request
        VStack(spacing: 0) {
            if let result, !result.rows.isEmpty {
                Table(result.rows) {
                    TableColumn("Order") { (rule: RouteRule) in
                        Text(rule.position, format: .number).monospacedDigit().foregroundStyle(.secondary)
                    }.width(min: 52, ideal: 65, max: 82)
                    TableColumn("Type", value: \.type).width(min: 104, ideal: 135)
                    TableColumn("Value") { rule in
                        Text(rule.payload.isEmpty ? "—" : rule.payload).help(rule.payload)
                    }.width(min: 125, ideal: 265)
                    TableColumn("Policy", value: \.proxy).width(min: 80, ideal: 132)
                }
                .id(result.query)
                .monitor_table()
                page_controls(result)
            } else if let result, result.query == query {
                EmptyPage(title: query.filter.isEmpty ? "No rules" : "No matching rules", icon: "list.bullet.rectangle",
                          message: query.filter.isEmpty ? "The active configuration has no routing rules." : "Try a different rule type, value, or policy.")
            } else {
                ProgressView().frame(maxWidth: .infinity, maxHeight: .infinity)
            }
        }
        .task(id: query) {
            do {
                if !query.filter.isEmpty, query.filter != result?.query.filter {
                    try await Task.sleep(for: .milliseconds(180))
                }
                let next = try await browser.page(query)
                guard !Task.isCancelled, request == query else { return }
                if query != next.query { request = next.query }
                result = next
                page_input = String(next.query.page)
            } catch is CancellationError {
                // A newer query or navigation away from Rules superseded this one.
            } catch {
                assertionFailure(error.localizedDescription)
            }
        }
    }

    private func page_controls(_ page: RulePage) -> some View {
        HStack(spacing: 10) {
            Text("\(page.first.formatted())–\(page.last.formatted()) of \(page.count.formatted())")
                .foregroundStyle(.secondary)
            if request.filter != page.query.filter { ProgressView().controlSize(.small) }
            Spacer()
            if page.page_count > 1 {
                Button("First page", systemImage: "chevron.left.2") { request.page = 1 }
                    .disabled(request.page == 1)
                Button("Previous page", systemImage: "chevron.left") { request.page -= 1 }
                    .disabled(request.page == 1)
                Text("Page")
                TextField("Page", text: $page_input)
                    .labelsHidden()
                    .multilineTextAlignment(.center)
                    .frame(width: 48)
                    .onSubmit {
                        let number = Int(page_input) ?? page.query.page
                        request.page = min(max(number, 1), page.page_count)
                        page_input = String(request.page)
                    }
                Text("of \(page.page_count.formatted())")
                Button("Next page", systemImage: "chevron.right") { request.page += 1 }
                    .disabled(request.page == page.page_count)
                Button("Last page", systemImage: "chevron.right.2") { request.page = page.page_count }
                    .disabled(request.page == page.page_count)
            }
        }
        .labelStyle(.iconOnly)
        .monospacedDigit()
        .allowsHitTesting(request.filter == page.query.filter)
        .padding(.horizontal, 28)
        .padding(.bottom, 18)
    }
}
