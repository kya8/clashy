import Foundation
import Network

struct IPPrefix {
    private let address: Data
    private let length: Int

    init?(_ text: String) {
        let parts = text.split(separator: "/", omittingEmptySubsequences: false)
        guard parts.count == 2, let address = Self.address(String(parts[0])),
              !parts[1].isEmpty, parts[1].utf8.allSatisfy({ (48...57).contains($0) }),
              let length = Int(parts[1]), (0...(address.count * 8)).contains(length) else { return nil }
        self.address = address
        self.length = length
    }

    func contains(_ host: String) -> Bool {
        guard let other = Self.address(host), other.count == address.count else { return false }
        let (bytes, remainder) = length.quotientAndRemainder(dividingBy: 8)
        guard address.prefix(bytes) == other.prefix(bytes) else { return false }
        return remainder == 0 || (address[bytes] ^ other[bytes]) >> (8 - remainder) == 0
    }

    private static func address(_ text: String) -> Data? {
        guard !text.contains("%") else { return nil }
        return IPv4Address(text)?.rawValue ?? IPv6Address(text)?.rawValue
    }
}

func network_list(_ text: String) -> [String] {
    text.split(whereSeparator: { $0 == "," || $0.isNewline })
        .map { $0.trimmingCharacters(in: .whitespaces) }
        .filter { !$0.isEmpty }
}
