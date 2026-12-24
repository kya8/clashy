import CYAML
import Foundation
import JavaScriptCore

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

enum Configuration {
    static let overlay_guide = """
        # Keep the sections you need. Clashy runs them in this order.

        # Update individual keys while keeping the other subscription settings.
        # A list inside merge replaces the whole list.
        merge:
          log-level: info
          dns:
            ipv6: false
            # Uncomment to replace the bootstrap DNS servers.
            # default-nameserver: [1.1.1.1, 9.9.9.9]

        # Put these rules before the subscription's rules.
        prepend:
          /rules:
            - DOMAIN,api.example.org,DIRECT
            - DOMAIN-SUFFIX,example.net,DIRECT

        # Add a DNS server after the subscription's existing servers.
        append:
          /dns/nameserver:
            - 1.1.1.1

        # Delete a field if it exists.
        remove:
          - /hosts/legacy.example.org
          # To remove the key corp/legacy~old, use ~1 for / and ~0 for ~.
          # - /rule-providers/corp~1legacy~0old
        """

    static let example_overlays: [(title: String, source: String)] = [
        ("All Overlay Operations", overlay_guide),
        ("Route a Domain Directly", """
            prepend:
              /rules:
                - DOMAIN-SUFFIX,example.org,DIRECT
            """),
        ("Replace DNS Nameservers", """
            merge:
              dns:
                nameserver:
                  - 1.1.1.1
                  - 9.9.9.9
            """),
    ]

    static let example_scripts: [(title: String, source: String)] = [
        ("Starter Function", """
            function overwrite(upstream) {
              return { ...upstream };
            }
            """),
        ("Set Proxy Group Test URL", """
            function overwrite(upstream) {
              const groups = upstream["proxy-groups"];
              if (!Array.isArray(groups)) return { ...upstream };

              return {
                ...upstream,
                "proxy-groups": groups.map(group => ({
                  ...group,
                  url: "http://cp.cloudflare.com/generate_204",
                })),
              };
            }
            """),
        ("Remove Duplicate Rules", """
            function overwrite(upstream) {
              if (!Array.isArray(upstream.rules)) return { ...upstream };
              return { ...upstream, rules: [...new Set(upstream.rules)] };
            }
            """),
    ]

    static func validate_yaml(_ yaml: String) throws {
        var parser = try YAMLReader(yaml)
        guard case .mapping(let root) = try parser.read(), !root.isEmpty else {
            throw ClashyError("A subscription must contain a non-empty YAML mapping.")
        }
    }

    static func compile(_ request: ConfigRequest) throws -> String {
        try request.overrides.validate()
        var parser = try YAMLReader(request.upstream)
        guard case .mapping(var root) = try parser.read() else {
            throw ClashyError("The configuration must be a YAML mapping.")
        }
        for item in request.overwrites {
            do {
                switch item.mode {
                case .yaml:
                    try YAMLOverlay.apply(item.source, to: &root)
                case .javascript:
                    guard !item.source.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty else { continue }
                    guard let updated = try overwrite(.mapping(root), with: item.source).mapping else {
                        throw ClashyError("The configuration must be a YAML mapping.")
                    }
                    root = updated
                }
            } catch {
                throw ClashyError("Stopped at overwrite “\(item.name)”. \(error.localizedDescription)")
            }
        }

        let settings = request.overrides
        let overrides = [
            "mode": settings.mode.map { YAMLValue.string($0.rawValue) },
            "log-level": settings.log_level.map { YAMLValue.string($0.rawValue) },
            "mixed-port": settings.mixed_port.map { YAMLValue.plain(String($0)) },
            "allow-lan": settings.allow_lan.map { YAMLValue.plain(String($0)) },
            "lan-allowed-ips": settings.lan_allowed_ips.map { .sequence($0.map(YAMLValue.string)) },
            "ipv6": settings.ipv6.map { YAMLValue.plain(String($0)) },
            "tcp-concurrent": settings.tcp_concurrent.map { YAMLValue.plain(String($0)) },
        ]
        for (key, value) in overrides {
            if let value { root[key] = value }
        }
        for (key, port) in [("port", settings.http_port), ("socks-port", settings.socks_port)] {
            if let port { root[key] = port == 0 ? nil : .plain(String(port)) }
        }

        // An explicit disable must not open a new listener on the fallback port.
        if settings.http_port == nil, settings.socks_port == nil,
           root["mixed-port"] == nil, root["port"] == nil, root["socks-port"] == nil {
            root["mixed-port"] = .plain("7890")
        }

        // Mihomo's cache keys selections by group name across all subscriptions.
        // Clashy restores each subscription's own choices through the controller.
        var profile = root["profile"]?.mapping ?? [:]
        profile["store-selected"] = .plain("false")
        root["profile"] = .mapping(profile)

        root["external-controller"] = .string("127.0.0.1:\(request.controller_port)")
        root["secret"] = .string(request.secret)
        root["external-controller-cors"] = .mapping([
            "allow-origins": .sequence([]),
            "allow-private-network": .plain("false"),
        ])
        for key in ["external-controller-tls", "external-controller-unix", "external-controller-pipe",
                    "external-ui", "external-ui-url", "external-doh-server"] {
            root.removeValue(forKey: key)
        }
        var tun = root["tun"]?.mapping ?? [:]
        tun["enable"] = .plain("false")
        root["tun"] = .mapping(tun)
        if case .sequence(let listeners) = root["listeners"] {
            root["listeners"] = .sequence(listeners.filter { $0.mapping?["type"]?.scalar != "tun" })
        }

        return try serialize(root)
    }

    // A mode patch must keep the rest of the running configuration, including
    // the result of any JavaScript overwrite, exactly as it was.
    @concurrent static func setting_mode(_ mode: RoutingMode, in yaml: String) async throws -> String {
        var parser = try YAMLReader(yaml)
        guard case .mapping(var root) = try parser.read() else {
            throw ClashyError("The configuration must be a YAML mapping.")
        }
        root["mode"] = .string(mode.rawValue)
        return try serialize(root)
    }

    private static func serialize(_ root: [String: YAMLValue]) throws -> String {
        var writer = YAMLWriter()
        try writer.write(.mapping(root), indent: 0)
        return writer.lines.joined(separator: "\n") + "\n"
    }

    private static func overwrite(_ document: YAMLValue, with script: String) throws -> YAMLValue {
        var budget = YAMLBudget()
        let upstream = try document.json_value(budget: &budget)
        let json = try JSONSerialization.data(withJSONObject: upstream, options: [.fragmentsAllowed])
        guard let context = JSContext() else { throw ClashyError("Couldn’t create the JavaScript context.") }
        context.setObject(String(decoding: json, as: UTF8.self), forKeyedSubscript: "clashySource" as NSString)
        let runner = context.evaluateScript("""
            (() => {
              "use strict";
              const freeze = function(value) {
                if (value !== null && typeof value === "object") {
                  for (const key of Object.keys(value)) freeze(value[key]);
                  Object.freeze(value);
                }
                return value;
              };
              const upstream = freeze(JSON.parse(clashySource));
              const stringify = JSON.stringify;
              const isArray = Array.isArray;
              const getPrototypeOf = Object.getPrototypeOf;
              const objectPrototype = Object.prototype;
              const isFiniteNumber = Number.isFinite;

              const apply = function(input) {
                \(script)
                if (typeof overwrite !== "function") throw new TypeError("Define a function named overwrite(upstream).");
                return overwrite(input);
              };
              const result = apply(upstream);
              if (result === null || typeof result !== "object" || isArray(result)) {
                throw new TypeError("overwrite must return a configuration object.");
              }
              return stringify(result, (_, value) => {
                const type = typeof value;
                if (["undefined", "function", "symbol", "bigint"].includes(type)
                    || (type === "number" && !isFiniteNumber(value))) {
                  throw new TypeError("The result must contain only JSON-compatible values.");
                }
                if (value !== null && type === "object" && !isArray(value)) {
                  const prototype = getPrototypeOf(value);
                  if (prototype !== objectPrototype && prototype !== null) {
                    throw new TypeError("The result must contain plain objects.");
                  }
                }
                return value;
              });
            })()
            """, withSourceURL: URL(string: "clashy://overwrite.js"))
        if let exception = context.exception {
            throw ClashyError("JavaScript overwrite failed. \(exception.toString() ?? "Unknown error")")
        }
        guard let result = runner?.toString(), result.utf8.count <= YAMLBudget.max_bytes else {
            throw ClashyError("The JavaScript overwrite result is too large.")
        }
        var parser = try YAMLReader(result)
        return try parser.read()
    }
}

private enum YAMLOverlay {
    static func apply(_ source: String, to root: inout [String: YAMLValue]) throws {
        guard !source.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty else { return }
        var reader = try YAMLReader(source)
        guard let operations = try reader.read(allow_empty: true).mapping else {
            throw ClashyError("A YAML overlay must be a mapping of merge, prepend, append, and remove operations.")
        }
        let supported = ["merge", "prepend", "append", "remove"]
        if let unknown = operations.keys.sorted().first(where: { !supported.contains($0) }) {
            throw ClashyError("Unknown YAML overlay operation “\(unknown)”. Use merge, prepend, append, or remove.")
        }

        var budget = YAMLBudget()
        if let merge = operations["merge"] {
            guard let fields = merge.mapping else { throw ClashyError("Overlay merge must be a mapping.") }
            try Self.merge(fields, into: &root, budget: &budget, depth: 0)
        }
        for operation in ["prepend", "append"] {
            guard let value = operations[operation] else { continue }
            guard let lists = value.mapping else {
                throw ClashyError("Overlay \(operation) must map paths to lists.")
            }
            for path in lists.keys.sorted() {
                guard case .sequence(let additions) = lists[path] else {
                    throw ClashyError("Overlay \(operation) at “\(path)” requires a list.")
                }
                try edit(path, in: &root, create_parents: true) { value in
                    let existing: [YAMLValue]
                    switch value {
                    case .none: existing = []
                    case .sequence(let entries): existing = entries
                    default: throw ClashyError("Overlay path “\(path)” must point to a list.")
                    }
                    try budget.consume(depth: 0, bytes: (existing.count + additions.count) * MemoryLayout<YAMLValue>.stride)
                    return .sequence(operation == "prepend" ? additions + existing : existing + additions)
                }
            }
        }
        if let remove = operations["remove"] {
            guard case .sequence(let paths) = remove else {
                throw ClashyError("Overlay remove must be a list of paths.")
            }
            for value in paths {
                guard let path = value.scalar else { throw ClashyError("Each overlay remove entry must be a path.") }
                try edit(path, in: &root, create_parents: false) { _ in nil }
            }
        }
    }

    private static func merge(
        _ fields: [String: YAMLValue], into root: inout [String: YAMLValue], budget: inout YAMLBudget, depth: Int
    ) throws {
        for (key, value) in fields {
            try budget.consume(depth: depth)
            if let fields = value.mapping, var existing = root[key]?.mapping {
                try merge(fields, into: &existing, budget: &budget, depth: depth + 1)
                root[key] = .mapping(existing)
            } else {
                root[key] = value
            }
        }
    }

    private static func edit(
        _ path: String, in root: inout [String: YAMLValue], create_parents: Bool,
        transform: (YAMLValue?) throws -> YAMLValue?
    ) throws {
        guard path.hasPrefix("/") else { throw ClashyError("Overlay path “\(path)” must start with /.") }
        let tokens = path.dropFirst().split(separator: "/", maxSplits: 100, omittingEmptySubsequences: false)
        guard (1...100).contains(tokens.count) else { throw ClashyError("The YAML overlay path has an invalid depth.") }
        let keys = try tokens.map { token in
            guard token.split(separator: "~", omittingEmptySubsequences: false).dropFirst()
                .allSatisfy({ $0.first == "0" || $0.first == "1" }) else {
                throw ClashyError("Overlay path “\(path)” has an invalid ~ escape. Use ~0 for ~ and ~1 for /.")
            }
            return token.replacingOccurrences(of: "~1", with: "/").replacingOccurrences(of: "~0", with: "~")
        }

        func descend(_ index: Int, in fields: inout [String: YAMLValue]) throws {
            let key = keys[index]
            if index == keys.count - 1 {
                fields[key] = try transform(fields[key])
                return
            }
            var child: [String: YAMLValue]
            if let existing = fields[key] {
                guard let mapping = existing.mapping else {
                    throw ClashyError("Overlay path “\(path)” crosses “\(key)”, which must be a mapping.")
                }
                child = mapping
            } else {
                guard create_parents else { return }
                child = [:]
            }
            try descend(index + 1, in: &child)
            fields[key] = .mapping(child)
        }

        try descend(0, in: &root)
    }
}

private struct YAMLBudget {
    static let max_bytes = 32 * 1024 * 1024
    private var nodes = 0
    private var bytes = 0

    mutating func consume(depth: Int, bytes size: Int = 0) throws {
        nodes += 1
        bytes += size
        guard depth <= 100, nodes <= 500_000, bytes <= Self.max_bytes else {
            throw ClashyError("The YAML configuration is too large or deeply nested.")
        }
    }
}

private indirect enum YAMLValue {
    case mapping([String: YAMLValue])
    case sequence([YAMLValue])
    case string(String)
    case plain(String)
    case tagged(String, String)

    var mapping: [String: YAMLValue]? {
        guard case .mapping(let values) = self else { return nil }
        return values
    }

    var scalar: String? {
        switch self {
        case .string(let value), .plain(let value), .tagged(_, let value): value
        default: nil
        }
    }

    func json_value(budget: inout YAMLBudget, depth: Int = 0) throws -> Any {
        try budget.consume(depth: depth, bytes: scalar?.utf8.count ?? 0)
        switch self {
        case .mapping(let values):
            return try values.mapValues { try $0.json_value(budget: &budget, depth: depth + 1) }
        case .sequence(let values):
            return try values.map { try $0.json_value(budget: &budget, depth: depth + 1) }
        case .string(let text):
            return text
        case .plain(let text):
            return Self.resolve(text)
        case .tagged(let tag, let text):
            switch tag {
            case "tag:yaml.org,2002:null": return NSNull()
            case "tag:yaml.org,2002:bool", "tag:yaml.org,2002:int", "tag:yaml.org,2002:float":
                return Self.resolve(text)
            default: return text
            }
        }
    }

    private static func resolve(_ text: String) -> Any {
        switch text.lowercased() {
        case "", "~", "null": return NSNull()
        case "true": return true
        case "false": return false
        default: break
        }
        guard let first = text.first, first.isNumber || "+-.".contains(first) else { return text }
        let number = text.replacingOccurrences(of: "_", with: "")
        let unsigned = number.drop(while: { $0 == "+" || $0 == "-" })
        let negative = number.hasPrefix("-")
        let bases = ["0x": 16, "0o": 8, "0b": 2]
        var integer: Int64?
        if let radix = bases[String(unsigned.prefix(2))] {
            integer = Int64((negative ? "-" : "") + unsigned.dropFirst(2), radix: radix)
        } else if unsigned.count > 1, unsigned.hasPrefix("0"), !unsigned.contains(where: { !$0.isNumber }) {
            integer = Int64(number, radix: 8) ?? Int64(number)
        } else {
            integer = Int64(number)
        }
        if let integer, (-9_007_199_254_740_991...9_007_199_254_740_991).contains(integer) { return integer }
        if integer == nil, let value = Double(number), value.isFinite { return value }
        return text
    }
}

private struct YAMLReader {
    private let data: Data
    private var anchors: [String: YAMLValue] = [:]
    private var budget = YAMLBudget()

    init(_ text: String) throws {
        data = Data(text.utf8)
        guard data.count <= YAMLBudget.max_bytes else { throw ClashyError("The YAML configuration exceeds 32 MB.") }
    }

    mutating func read(allow_empty: Bool = false) throws -> YAMLValue {
        var parser = yaml_parser_t()
        guard yaml_parser_initialize(&parser) == 1 else { throw ClashyError("Couldn’t initialize the YAML parser.") }
        defer { yaml_parser_delete(&parser) }
        let bytes = data
        return try bytes.withUnsafeBytes { buffer in
            if let address = buffer.bindMemory(to: UInt8.self).baseAddress {
                yaml_parser_set_input_string(&parser, address, buffer.count)
            } else {
                throw ClashyError("The YAML configuration is empty.")
            }
            try expect(YAML_STREAM_START_EVENT, from: &parser)
            var document = try next(&parser)
            defer { yaml_event_delete(&document) }
            if allow_empty, document.type == YAML_STREAM_END_EVENT { return .mapping([:]) }
            guard document.type == YAML_DOCUMENT_START_EVENT else { throw ClashyError("Expected one YAML document.") }
            var root = try next(&parser)
            defer { yaml_event_delete(&root) }
            let value = try read_node(root, parser: &parser, depth: 0)
            try expect(YAML_DOCUMENT_END_EVENT, from: &parser)
            try expect(YAML_STREAM_END_EVENT, from: &parser)
            return value
        }
    }

    private func next(_ parser: inout yaml_parser_t) throws -> yaml_event_t {
        var event = yaml_event_t()
        guard yaml_parser_parse(&parser, &event) == 1 else {
            let line = parser.problem_mark.line + 1
            let problem = parser.problem.map { String(cString: $0) } ?? "invalid input"
            throw ClashyError("YAML line \(line). \(problem)")
        }
        return event
    }

    private func expect(_ type: yaml_event_type_t, from parser: inout yaml_parser_t) throws {
        var event = try next(&parser)
        defer { yaml_event_delete(&event) }
        guard event.type == type else { throw ClashyError("Expected one YAML document.") }
    }

    private mutating func read_node(
        _ event: yaml_event_t, parser: inout yaml_parser_t, depth: Int
    ) throws -> YAMLValue {
        try budget.consume(depth: depth)
        var anchor: UnsafeMutablePointer<UInt8>?
        let value: YAMLValue
        switch event.type {
        case YAML_SCALAR_EVENT:
            let raw = event.data.scalar
            let text = String(decoding: UnsafeBufferPointer(start: raw.value, count: raw.length), as: UTF8.self)
            anchor = raw.anchor
            if let tag = raw.tag.map({ String(cString: $0) }), tag != "!" {
                value = tag == "tag:yaml.org,2002:str" ? .string(text) : .tagged(tag, text)
            } else {
                value = raw.style == YAML_PLAIN_SCALAR_STYLE && raw.tag == nil ? .plain(text) : .string(text)
            }
        case YAML_SEQUENCE_START_EVENT:
            anchor = event.data.sequence_start.anchor
            var sequence: [YAMLValue] = []
            while true {
                var child = try next(&parser)
                defer { yaml_event_delete(&child) }
                if child.type == YAML_SEQUENCE_END_EVENT { break }
                sequence.append(try read_node(child, parser: &parser, depth: depth + 1))
            }
            value = .sequence(sequence)
        case YAML_MAPPING_START_EVENT:
            anchor = event.data.mapping_start.anchor
            var fields: [String: YAMLValue] = [:]
            var merged: [String: YAMLValue] = [:]
            while true {
                var key_event = try next(&parser)
                defer { yaml_event_delete(&key_event) }
                if key_event.type == YAML_MAPPING_END_EVENT { break }
                let key_node = try read_node(key_event, parser: &parser, depth: depth + 1)
                guard let key = key_node.scalar else { throw ClashyError("YAML mapping keys must be scalars.") }
                var child = try next(&parser)
                defer { yaml_event_delete(&child) }
                let entry = try read_node(child, parser: &parser, depth: depth + 1)
                switch key_node {
                case .plain("<<"), .tagged("tag:yaml.org,2002:merge", _):
                    try merge(entry, into: &merged, depth: depth)
                default:
                    guard fields.updateValue(entry, forKey: key) == nil else {
                        throw ClashyError("Duplicate YAML key at line \(key_event.start_mark.line + 1).")
                    }
                }
            }
            fields.merge(merged) { original, _ in original }
            value = .mapping(fields)
        case YAML_ALIAS_EVENT:
            let name = String(cString: event.data.alias.anchor)
            guard let resolved = anchors[name] else { throw ClashyError("Unknown or recursive YAML alias “\(name)”.") }
            return resolved
        default:
            throw ClashyError("Expected a YAML value.")
        }
        if let anchor { anchors[String(cString: anchor)] = value }
        return value
    }

    private mutating func merge(_ source: YAMLValue, into target: inout [String: YAMLValue], depth: Int) throws {
        let mappings: [YAMLValue]
        if case .sequence(let sequence) = source {
            mappings = sequence
        } else {
            mappings = [source]
        }
        for mapping in mappings {
            guard case .mapping(let entries) = mapping else { throw ClashyError("A YAML merge requires mappings.") }
            for (key, value) in entries {
                try budget.consume(depth: depth)
                if target[key] == nil { target[key] = value }
            }
        }
    }
}

private struct YAMLWriter {
    var lines: [String] = []
    private var budget = YAMLBudget()
    private let encoder: JSONEncoder = {
        let encoder = JSONEncoder()
        encoder.outputFormatting = [.withoutEscapingSlashes]
        return encoder
    }()

    mutating func write(_ value: YAMLValue, indent: Int, prefix: String = "") throws {
        try budget.consume(depth: indent / 2, bytes: indent + prefix.utf8.count + (value.scalar?.utf8.count ?? 0))
        let pad = String(repeating: " ", count: indent)
        if let scalar = try inline(value) {
            lines.append(pad + prefix + (prefix.isEmpty ? "" : " ") + scalar)
            return
        }
        if !prefix.isEmpty { lines.append(pad + prefix) }
        let child_indent = prefix.isEmpty ? indent : indent + 2
        switch value {
        case .mapping(let fields):
            for key in fields.keys.sorted() {
                try write(fields[key]!, indent: child_indent, prefix: quote(key) + ":")
            }
        case .sequence(let values):
            for item in values { try write(item, indent: child_indent, prefix: "-") }
        default:
            break
        }
    }

    private func inline(_ value: YAMLValue) throws -> String? {
        switch value {
        case .string(let text): return try quote(text)
        case .plain(let text): return text.isEmpty ? "null" : text
        case .tagged(let tag, let text):
            guard !tag.contains(where: { $0.isWhitespace || $0 == ">" }) else {
                throw ClashyError("The configuration contains an unsupported YAML tag.")
            }
            return try "!<" + tag + "> " + quote(text)
        case .mapping(let fields): return fields.isEmpty ? "{}" : nil
        case .sequence(let values): return values.isEmpty ? "[]" : nil
        }
    }

    private func quote(_ text: String) throws -> String {
        String(decoding: try encoder.encode(text), as: UTF8.self)
    }
}
