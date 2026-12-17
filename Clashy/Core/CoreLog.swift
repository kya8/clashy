import Foundation
import Observation
import Synchronization

// The pipe reader maintains history even when no view observes it.
@Observable
final class CoreLog: Sendable {
    private let storage = Mutex<[LogEntry]>([])

    var entries: [LogEntry] {
        access(keyPath: \.entries)
        return storage.withLock { $0 }
    }

    func append(_ batch: [LogEntry]) {
        guard !batch.isEmpty else { return }
        withMutation(keyPath: \.entries) {
            storage.withLock { entries in
                entries.append(contentsOf: batch)
                if entries.count > 1_000 { entries.removeFirst(entries.count - 1_000) }
            }
        }
    }

    func clear() {
        withMutation(keyPath: \.entries) {
            storage.withLock { $0.removeAll() }
        }
    }
}

// A partial line belongs to one process, even when the history spans restarts.
struct LogReader {
    private var partial = Data()

    mutating func read(_ bytes: Data) -> [LogEntry] {
        partial.append(bytes)
        var entries: [LogEntry] = []
        while let end = partial.firstIndex(of: 10) {
            let line = String(decoding: partial[..<end], as: UTF8.self)
                .trimmingCharacters(in: .whitespacesAndNewlines)
            if !line.isEmpty { entries.append(LogEntry(output: line)) }
            partial.removeSubrange(...end)
        }
        if bytes.isEmpty, !partial.isEmpty {
            entries.append(LogEntry(output: String(decoding: partial, as: UTF8.self)))
            partial.removeAll()
        }
        if partial.count > 65_536 { partial.removeAll() }
        return entries
    }
}

@MainActor
final class LogEntry: Identifiable {
    let id = UUID()
    let time = Date.now
    private let output: String

    nonisolated init(output: String) { self.output = output }

    var level: String { decoded.level }
    var message: String { decoded.message }

    // Most lines collected in the background may never be displayed.
    private lazy var decoded: (level: String, message: String) = {
        guard let level_start = output.range(of: " level=")?.upperBound,
              let message_field = output.range(of: " msg="),
              level_start <= message_field.lowerBound else {
            return ("core", output)
        }
        let output_level = String(output[level_start..<message_field.lowerBound])
        let level = switch output_level {
        case "warn": "warning"
        case "fatal", "panic": "error"
        default: output_level
        }
        let text = String(output[message_field.upperBound...])
        let message = (try? JSONDecoder().decode(String.self, from: Data(text.utf8))) ?? text
        return (level, message)
    }()
}
