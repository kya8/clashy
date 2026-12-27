import ClashyShared
import CxxStdlib
import Foundation

enum RoutingMode: String, CaseIterable, Codable, Identifiable, Sendable {
    case rule, global, direct
    var id: Self { self }
    var title: String { rawValue.capitalized }
}

enum LogLevel: String, CaseIterable, Codable, Identifiable {
    case debug, info, warning, error, silent
    var id: Self { self }
    var title: String { rawValue.capitalized }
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

    func validate() throws {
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

extension CoreOverrides {
    func change(from previous: CoreOverrides) -> clashy.ConfigChange {
        shared_options.change_from(previous.shared_options)
    }

    fileprivate var shared_options: clashy.ConfigOptions {
        func flag(_ value: Bool?) -> CInt { value.map { $0 ? 1 : 2 } ?? 0 }
        var value = clashy.ConfigOptions()
        if let mode, let index = RoutingMode.allCases.firstIndex(of: mode) { value.mode = CInt(index) }
        if let log_level { value.log_level = std.string(log_level.rawValue) }
        if let mixed_port { value.mixed = std.string(String(mixed_port)) }
        if let http_port { value.http = std.string(String(http_port)) }
        if let socks_port { value.socks = std.string(String(socks_port)) }
        value.lan = flag(allow_lan)
        value.ipv6 = flag(ipv6)
        value.tcp = flag(tcp_concurrent)
        if let lan_allowed_ips {
            value.explicit_allowed = true
            for range in lan_allowed_ips { value.allowed.push_back(std.string(range)) }
        }
        return value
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
        try request.overrides.validate()
        var steps = clashy.Overwrites()
        steps.reserve(request.overwrites.count)
        for item in request.overwrites where !item.source.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty {
            steps.push_back(item.shared_overwrite)
        }
        return try request.upstream.withView { yaml in
            try request.secret.withView { secret in
                try clashy.compile_configuration(yaml, request.overrides.shared_options, steps,
                                                 request.controller_port, secret).get()
            }
        }
    }

    // Patch the running configuration without re-evaluating JavaScript.
    @concurrent static func setting_mode(_ mode: RoutingMode, in yaml: String) async throws -> String {
        try yaml.withView { yaml in
            try mode.rawValue.withView { try clashy.checked_mode(yaml, $0).get() }
        }
    }
}
