import ClashyShared
import CxxStdlib
import Foundation

typealias IPPrefix = clashy.Prefix

extension clashy.Prefix {
    init?(_ text: String) {
        guard let parsed = text.withView({ clashy.parse_prefix($0).value }) else { return nil }
        self = parsed
    }

    func contains(_ host: String) -> Bool {
        host.withView { contains($0) }
    }
}

func network_list(_ text: String) -> [String] {
    text.split(whereSeparator: { $0 == "," || $0.isNewline })
        .map { $0.trimmingCharacters(in: .whitespaces) }
        .filter { !$0.isEmpty }
}
