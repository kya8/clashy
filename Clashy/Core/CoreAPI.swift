import Foundation

struct CoreVersion: Decodable {
    let version: String
}

struct CoreStatus: Decodable {
    var mode: RoutingMode
    var http_port: Int
    var socks_port: Int
    var mixed_port: Int
    var authentication: [String]?
    var allow_lan: Bool?
    var lan_allowed_ips: [String]?
    var lan_disallowed_ips: [String]?
    var bind_address: String?

    enum CodingKeys: String, CodingKey {
        case mode, authentication
        case http_port = "port"
        case socks_port = "socks-port"
        case mixed_port = "mixed-port"
        case allow_lan = "allow-lan"
        case lan_allowed_ips = "lan-allowed-ips"
        case lan_disallowed_ips = "lan-disallowed-ips"
        case bind_address = "bind-address"
    }

    var ports: ProxyPorts? {
        let http = http_port == 0 ? mixed_port : http_port
        let socks = socks_port == 0 ? mixed_port : socks_port
        guard http != 0 || socks != 0 else { return nil }
        return ProxyPorts(http: http, socks: socks)
    }

    var local_proxy_host: String? {
        guard allow_lan == true, let bind_address else { return "127.0.0.1" }
        switch bind_address {
        case "", "*", "0.0.0.0", "::", "[::]": return "127.0.0.1"
        case "::1", "[::1]": return "::1"
        default: return bind_address.hasPrefix("127.") ? bind_address : nil
        }
    }
}

struct ProxyGroup: Decodable, Identifiable {
    var id: String { name }
    let name: String
    let type: String
    var now: String?
    let all: [String]?

    var is_selector: Bool { type == "Selector" }
    var is_primary: Bool { is_selector && name.caseInsensitiveCompare("Proxies") == .orderedSame }
}

struct ProxyResponse: Decodable {
    let proxies: [String: ProxyGroup]
}

struct ProxyCatalog {
    let groups: [ProxyGroup]
    let types: [String: String]
}

struct RouteRule: Decodable, Identifiable {
    var id: Int { position }
    var position = 0
    let type: String
    let payload: String
    let proxy: String

    enum CodingKeys: CodingKey { case type, payload, proxy }
}

struct RulesResponse: Decodable {
    let rules: [RouteRule]
}

struct Connection: Decodable, Identifiable {
    let id: String
    let metadata: Metadata
    let upload: Int64
    let download: Int64
    let chains: [String]?
    let rule: String
    let rulePayload: String
    var download_rate: Int64 = 0
    var upload_rate: Int64 = 0

    enum CodingKeys: CodingKey {
        case id, metadata, upload, download, chains, rule, rulePayload
    }

    mutating func measure_rates(since previous: Self, over seconds: Double) {
        download_rate = Self.bytes_per_second(download, since: previous.download, over: seconds)
        upload_rate = Self.bytes_per_second(upload, since: previous.upload, over: seconds)
    }

    private static func bytes_per_second(_ total: Int64, since previous: Int64, over seconds: Double) -> Int64 {
        guard seconds > 0, previous >= 0, total >= previous else { return 0 }
        return Int64(exactly: (Double(total - previous) / seconds).rounded(.down)) ?? Int64.max
    }

    struct Metadata: Decodable {
        let network: String
        let host: String
        let destinationIP: String
        let destinationPort: String
        let process: String?
        let processPath: String?
    }

    var destination: String {
        if !metadata.host.isEmpty { return metadata.host }
        if !metadata.destinationIP.isEmpty { return metadata.destinationIP }
        return "Unknown destination"
    }

    var route: String { chains?.reversed().joined(separator: " › ") ?? "" }
    var process: String {
        if let name = metadata.process, !name.isEmpty { return name }
        if let path = metadata.processPath, !path.isEmpty { return URL(filePath: path).lastPathComponent }
        return ""
    }
}

struct ConnectionSnapshot: Decodable {
    let downloadTotal: Int64
    let uploadTotal: Int64
    let connections: [Connection]?
}

struct TrafficSample: Decodable {
    let up: Int64
    let down: Int64
}

struct LogEntry: Identifiable {
    let id = UUID()
    let time = Date.now
    let level: String
    let message: String

    init(output: String) {
        guard let level_start = output.range(of: " level=")?.upperBound,
              let message_field = output.range(of: " msg="),
              level_start <= message_field.lowerBound else {
            level = "core"
            message = output
            return
        }
        let output_level = String(output[level_start..<message_field.lowerBound])
        switch output_level {
        case "warn": level = "warning"
        case "fatal", "panic": level = "error"
        default: level = output_level
        }
        let text = String(output[message_field.upperBound...])
        message = (try? JSONDecoder().decode(String.self, from: Data(text.utf8))) ?? text
    }
}

private final class NoRedirects: NSObject, URLSessionTaskDelegate {
    func urlSession(
        _ session: URLSession, task: URLSessionTask, willPerformHTTPRedirection response: HTTPURLResponse,
        newRequest request: URLRequest, completionHandler: @escaping @Sendable (URLRequest?) -> Void
    ) {
        completionHandler(nil)
    }
}

struct CoreAPI: Sendable {
    let port: UInt16
    let secret: String
    private let session: URLSession

    init(port: UInt16, secret: String) {
        self.port = port
        self.secret = secret
        let settings = URLSessionConfiguration.ephemeral
        settings.connectionProxyDictionary = [
            "HTTPEnable": 0, "HTTPSEnable": 0, "SOCKSEnable": 0,
            "ProxyAutoConfigEnable": 0, "ProxyAutoDiscoveryEnable": 0,
            "ExceptionsList": ["127.0.0.1", "localhost"],
        ]
        settings.timeoutIntervalForRequest = 30
        settings.timeoutIntervalForResource = 36
        session = URLSession(configuration: settings, delegate: NoRedirects(), delegateQueue: nil)
    }

    func invalidate() { session.invalidateAndCancel() }

    func version() async throws -> CoreVersion { try await get("version", timeout: 1) }
    func status() async throws -> CoreStatus { try await get("configs") }
    func proxies() async throws -> ProxyCatalog {
        let response: ProxyResponse = try await get("proxies")
        let groups = response.proxies.values.filter { $0.all != nil }.sorted {
            if $0.is_primary != $1.is_primary { return $0.is_primary }
            return $0.name.localizedStandardCompare($1.name) == .orderedAscending
        }
        return ProxyCatalog(groups: groups, types: response.proxies.mapValues(\.type))
    }

    @concurrent func rules() async throws -> [RouteRule] {
        let response: RulesResponse = try await get("rules")
        return response.rules
    }

    func connections() async throws -> ConnectionSnapshot { try await get("connections", timeout: 5) }

    func select(_ name: String, in group: String) async throws {
        var url = request("proxies", segment: group)
        url.httpMethod = "PUT"
        try set_body(["name": name], on: &url)
        _ = try await send(url)
    }

    func close(_ id: String) async throws {
        var url = request("connections", segment: id)
        url.httpMethod = "DELETE"
        _ = try await send(url)
    }

    func close_all_connections() async throws {
        var url = request("connections")
        url.httpMethod = "DELETE"
        _ = try await send(url)
    }

    func set_mode(_ mode: RoutingMode) async throws {
        var url = request("configs")
        url.httpMethod = "PATCH"
        try set_body(["mode": mode.rawValue], on: &url)
        _ = try await send(url)
    }

    func reload(_ yaml: String) async throws {
        var url = request("configs", query: [URLQueryItem(name: "force", value: "true")])
        url.httpMethod = "PUT"
        try set_body(["payload": yaml], on: &url)
        _ = try await send(url)
    }

    func traffic_stream() async throws -> URLSession.AsyncBytes {
        let (bytes, response) = try await session.bytes(for: request("traffic"))
        try validate(response, data: Data())
        return bytes
    }

    private func get<T: Decodable>(_ path: String, timeout: TimeInterval = 15) async throws -> T {
        var url = request(path)
        url.timeoutInterval = timeout
        return try JSONDecoder().decode(T.self, from: try await send(url))
    }

    private func request(_ path: String, segment: String? = nil, query: [URLQueryItem] = []) -> URLRequest {
        var address = URLComponents()
        address.scheme = "http"
        address.host = "127.0.0.1"
        address.port = Int(port)
        address.percentEncodedPath = "/" + path
        if let segment {
            let unreserved = CharacterSet(charactersIn: "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_~")
            address.percentEncodedPath += "/" + (segment.addingPercentEncoding(withAllowedCharacters: unreserved) ?? "")
        }
        if !query.isEmpty { address.queryItems = query }
        var url = URLRequest(url: address.url!)
        url.setValue("Bearer \(secret)", forHTTPHeaderField: "Authorization")
        return url
    }

    private func set_body(_ body: [String: String], on url: inout URLRequest) throws {
        url.setValue("application/json", forHTTPHeaderField: "Content-Type")
        url.httpBody = try JSONEncoder().encode(body)
    }

    private func send(_ request: URLRequest) async throws -> Data {
        let (data, response) = try await session.data(for: request)
        try validate(response, data: data)
        return data
    }

    private func validate(_ response: URLResponse, data: Data) throws {
        guard let http = response as? HTTPURLResponse else {
            throw ClashyError("The Clash controller returned an invalid response.")
        }
        guard (200..<300).contains(http.statusCode) else {
            struct Failure: Decodable { let message: String }
            if let error = try? JSONDecoder().decode(Failure.self, from: data) {
                throw ClashyError(error.message)
            }
            throw ClashyError("The Clash controller returned HTTP \(http.statusCode).")
        }
    }
}
