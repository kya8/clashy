import ClashyShared
import Foundation

struct RuleQuery: Hashable, Sendable {
    var filter = ""
    var page = 1
}

struct RulePage: Sendable {
    static let capacity = clashy.rule_page_capacity
    let query: RuleQuery
    let rows: [RouteRule]
    let count: Int

    var page_count: Int { (count + Self.capacity - 1) / Self.capacity }
    var first: Int { (query.page - 1) * Self.capacity + 1 }
    var last: Int { first + rows.count - 1 }
}

// The /rules endpoint returns the entire list. Keep that snapshot and its
// search index off the main actor, only for the lifetime of the Rules page.
actor RuleBrowser {
    private let rules: [RouteRule]
    private var index: clashy.RuleIndex
    private var filter = ""

    init(_ rules: [RouteRule]) {
        self.rules = rules
        index = clashy.RuleIndex(rules.count)
    }

    func page(_ query: RuleQuery) throws -> RulePage {
        try Task.checkCancellation()
        if query.filter != filter {
            if query.filter.isEmpty {
                index.reset()
            } else {
                let complete = clashy.search_rules(&index, { i in
                    let rule = rules[i]
                    return rule.type.localizedCaseInsensitiveContains(query.filter)
                        || rule.payload.localizedCaseInsensitiveContains(query.filter)
                        || rule.proxy.localizedCaseInsensitiveContains(query.filter)
                }, { Task.isCancelled })
                if !complete { throw CancellationError() }
            }
            filter = query.filter
        }

        var rows: [RouteRule] = []
        rows.reserveCapacity(min(rules.count, RulePage.capacity))
        let info = clashy.rule_page(&index, max(1, query.page) - 1) { i in
            var rule = rules[i]
            rule.position = i + 1
            rows.append(rule)
        }
        let actual = RuleQuery(filter: filter, page: info.index + 1)
        return RulePage(query: actual, rows: rows, count: info.count)
    }
}
