import ClashyShared
import CxxStdlib
import Foundation

enum RoutingMode: String, CaseIterable, Codable, Identifiable, Sendable {
    case rule, global, direct
    var id: Self { self }
    var title: String { rawValue.capitalized }
    fileprivate var shared: clashy.RoutingMode {
        switch self {
        case .rule: .rule
        case .global: .global
        case .direct: .direct
        }
    }
}

enum LogLevel: String, CaseIterable, Codable, Identifiable {
    case debug, info, warning, error, silent
    var id: Self { self }
    var title: String { rawValue.capitalized }
    fileprivate var shared: clashy.LogLevel {
        switch self {
        case .debug: .debug
        case .info: .info
        case .warning: .warning
        case .error: .error
        case .silent: .silent
        }
    }
}

struct CoreOverrides: Codable, Equatable {
    var mode: RoutingMode?
    var log_level: LogLevel?
    var mixed_port: Int?
    // Keep the existing saved representation. nil inherits, 0 removes the
    // dedicated listener, and a positive value sets its port.
    var http_port: Int?
    var socks_port: Int?
    var allow_lan: Bool?
    var lan_allowed_ips: [String]?
    var ipv6: Bool?
    var tcp_concurrent: Bool?

    func change(from previous: CoreOverrides) -> clashy.ConfigChange {
        guard let current = try? shared_options(), let prior = try? previous.shared_options() else { return .reload }
        return current.change_from(prior)
    }

    fileprivate func shared_options() throws -> clashy.ConfigOptions {
        if let invalid = lan_allowed_ips?.first(where: { IPPrefix($0) == nil }) {
            throw ClashyError("“\(invalid)” is not a valid IPv4 or IPv6 CIDR range.")
        }
        let ports = [mixed_port, http_port, socks_port].compactMap { $0 }
        guard ports.allSatisfy({ (0...65_535).contains($0) }) else {
            throw ClashyError("Proxy ports must be between 0 and 65535.")
        }
        let listeners = ports.filter { $0 != 0 }
        guard Set(listeners).count == listeners.count else {
            throw ClashyError("Use a different port for each proxy listener.")
        }
        var value = clashy.ConfigOptions()
        if let mode { value.mode = .init(mode.shared) }
        if let log_level { value.log_level = .init(log_level.shared) }
        if let mixed_port { value.mixed = .init(UInt16(mixed_port)) }
        if let http_port { value.http = .init(UInt16(http_port)) }
        if let socks_port { value.socks = .init(UInt16(socks_port)) }
        if let allow_lan { value.lan = .init(allow_lan) }
        if let ipv6 { value.ipv6 = .init(ipv6) }
        if let tcp_concurrent { value.tcp = .init(tcp_concurrent) }
        if let lan_allowed_ips {
            value.allowed = .init(.init(lan_allowed_ips.map { std.string($0) }))
        }
        return value
    }
}

struct ConfigRequest: Codable {
    var upstream: String
    var overwrites: [ConfigOverwrite]
    var overrides: CoreOverrides
    var controller_port: UInt16
    var secret: String
}

extension String {
    func withView<T>(_ body: (std.string_view) throws -> T) rethrows -> T {
        try withCString { try body(std.string_view($0, $0.advanced(by: utf8.count))) }
    }
}

extension ConfigOverwrite {
    fileprivate var shared_overwrite: clashy.Overwrite {
        var value = clashy.Overwrite()
        let trimmed = name.trimmingCharacters(in: .whitespacesAndNewlines)
        value.name = std.string(trimmed.precomposedStringWithCanonicalMapping)
        value.priority = UInt64(priority)
        value.global = is_global
        value.mode = mode == .javascript ? .javascript : .yaml
        value.source = std.string(source)
        return value
    }
}

private extension clashy.ConfigurationResult {
    func get() throws -> String {
        if !error.empty() { throw ClashyError(String(error)) }
        return String(value)
    }
}

enum Configuration {
    private static func examples(javascript: Bool) -> [(title: String, source: String)] {
        func text(_ literal: UnsafePointer<CWideChar>) -> String {
            String(std.wstring(literal, wcslen(literal)))
        }
        return clashy.overwrite_examples(javascript).map { (text($0.name), text($0.source)) }
    }

    static let example_overlays = examples(javascript: false)
    static let example_scripts = examples(javascript: true)
    static let overlay_guide = example_overlays[0].source

    static func validate_yaml(_ yaml: String) throws {
        _ = try yaml.withView { try clashy.checked_yaml($0).get() }
    }

    static func compile(_ request: ConfigRequest) throws -> String {
        let options = try request.overrides.shared_options()
        var steps = clashy.Overwrites()
        steps.reserve(request.overwrites.count)
        for item in request.overwrites where !item.source.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty {
            steps.push_back(item.shared_overwrite)
        }
        return try request.upstream.withView { yaml in
            try request.secret.withView { secret in
                try clashy.compile_configuration(yaml, options, steps,
                                                 request.controller_port, secret).get()
            }
        }
    }

    // Patch the running configuration without re-evaluating JavaScript.
    @concurrent static func setting_mode(_ mode: RoutingMode, in yaml: String) async throws -> String {
        try yaml.withView { try clashy.checked_mode($0, mode.shared).get() }
    }
}
