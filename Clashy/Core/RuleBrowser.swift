import Foundation

struct RuleQuery: Hashable, Sendable {
    var filter = ""
    var page = 1
}

struct RulePage: Sendable {
    static let capacity = 200
    let query: RuleQuery
    let rows: [RouteRule]
    let count: Int

    var page_count: Int { (count + Self.capacity - 1) / Self.capacity }
    var first: Int { (query.page - 1) * Self.capacity + 1 }
    var last: Int { first + rows.count - 1 }
}

// Mihomo's /rules endpoint returns the entire list. Keep that snapshot and its
// search index off the main actor, only for the lifetime of the Rules page.
actor RuleBrowser {
    private let rules: [RouteRule]
    private var filter = ""
    private var matches: [Int] = []

    init(_ rules: [RouteRule]) {
        self.rules = rules
    }

    func page(_ query: RuleQuery) throws -> RulePage {
        try Task.checkCancellation()
        if query.filter != filter {
            var found: [Int] = []
            if !query.filter.isEmpty {
                for (index, rule) in rules.enumerated() {
                    if index.isMultiple(of: 256) { try Task.checkCancellation() }
                    if rule.type.localizedCaseInsensitiveContains(query.filter)
                        || rule.payload.localizedCaseInsensitiveContains(query.filter)
                        || rule.proxy.localizedCaseInsensitiveContains(query.filter) {
                        found.append(index)
                    }
                }
            }
            matches = found
            filter = query.filter
        }

        let count = filter.isEmpty ? rules.count : matches.count
        let last_page = max(1, (count + RulePage.capacity - 1) / RulePage.capacity)
        let page = min(max(1, query.page), last_page)
        let start = (page - 1) * RulePage.capacity
        let end = min(start + RulePage.capacity, count)
        let rows = (start..<end).map { offset in
            let index = filter.isEmpty ? offset : matches[offset]
            var rule = rules[index]
            rule.position = index + 1
            return rule
        }
        return RulePage(query: RuleQuery(filter: filter, page: page), rows: rows, count: count)
    }
}
