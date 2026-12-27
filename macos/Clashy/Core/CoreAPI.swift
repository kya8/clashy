import ClashyShared
import CxxStdlib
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
        return clashy.local_proxy_host(std.wstring(bind_address)).value.map { String($0) }
    }

    func validate_listener_overrides(_ overrides: CoreOverrides) throws {
        let ports = [
            ("mixed", overrides.mixed_port, mixed_port),
            ("HTTP", overrides.http_port, http_port),
            ("SOCKS", overrides.socks_port, socks_port),
        ]
        for (label, requested, running) in ports {
            if let requested, requested != running {
                throw ClashyError("The Clash core could not apply the \(label) port \(requested). Check the Logs view for details.")
            }
        }
    }

    func validate_local_proxy_access() throws {
        guard ports != nil else {
            throw ClashyError("Turn off the system proxy before disabling the last proxy port, or keep a mixed port enabled.")
        }
        guard let host = local_proxy_host else { return }
        let loopback = host.contains(":") ? "::1" : "127.0.0.1"
        let allowed = lan_allowed_ips?.contains { IPPrefix($0)?.contains(loopback) == true } ?? true
        let denied = lan_disallowed_ips?.contains { IPPrefix($0)?.contains(loopback) == true } ?? false
        guard allowed && !denied else {
            let prefix = loopback == "::1" ? "::1/128" : "127.0.0.1/32"
            throw ClashyError("The configured LAN ranges block the system proxy. Allow \(prefix) to use the local listener.")
        }
    }
}

struct ProxyGroup: Identifiable, Equatable {
    var id: String { name }
    let name: String
    let type: String
    var now: String?
    let all: [String]
    let test_url: String
    let expected_status: String?

    var is_selector: Bool { type == "Selector" }
    var is_primary: Bool { is_selector && name.caseInsensitiveCompare("Proxies") == .orderedSame }
}

struct ProxyTarget: Equatable {
    let type: String
    let provider: String?
    let is_endpoint: Bool
    var delay: Int?
    var delays_by_url: [String: Int]

    func latency(in group: ProxyGroup) -> Int? {
        delays_by_url[group.test_url] ?? delay
    }

    mutating func record(_ result: Int?, in group: ProxyGroup) {
        // Mihomo records failed checks as zero in both histories.
        delay = result ?? 0
        delays_by_url[group.test_url] = delay
    }
}

struct ProxyCatalog {
    let groups: [ProxyGroup]
    let targets: [String: ProxyTarget]
}

private struct ProxyRecord: Decodable {
    struct Sample: Decodable { let delay: Int }
    struct Check: Decodable { let history: [Sample]? }

    let name: String
    let type: String
    let now: String?
    let all: [String]?
    let testUrl: String?
    let expectedStatus: String?
    let history: [Sample]?
    let extra: [String: Check]?

    var group: ProxyGroup? {
        guard let all else { return nil }
        let url = testUrl ?? ""
        return ProxyGroup(name: name, type: type, now: now, all: all,
                          test_url: url.isEmpty ? "https://www.gstatic.com/generate_204" : url,
                          expected_status: expectedStatus)
    }

    func target(provider: String? = nil) -> ProxyTarget {
        let is_endpoint = switch type {
        case "Direct", "Reject", "RejectDrop", "Compatible", "Pass", "PassRule", "Rematch", "Dns": false
        default: all == nil
        }
        return ProxyTarget(type: type, provider: provider, is_endpoint: is_endpoint,
                           delay: history?.last?.delay,
                           delays_by_url: extra?.compactMapValues { $0.history?.last?.delay } ?? [:])
    }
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

    static func measure_rates(_ rows: inout [Self], since previous: [Self], over seconds: Double) {
        let indices = Dictionary(previous.indices.lazy.map { (previous[$0].id, $0) },
                                 uniquingKeysWith: { first, _ in first })
        for i in rows.indices {
            guard let j = indices[rows[i].id] else { continue }
            rows[i].download_rate = clashy.bytes_per_second(rows[i].download, previous[j].download, seconds)
            rows[i].upload_rate = clashy.bytes_per_second(rows[i].upload, previous[j].upload, seconds)
        }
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

private final class NoRedirects: NSObject, URLSessionTaskDelegate {
    func urlSession(
        _ session: URLSession, task: URLSessionTask, willPerformHTTPRedirection response: HTTPURLResponse,
        newRequest request: URLRequest, completionHandler: @escaping @Sendable (URLRequest?) -> Void
    ) {
        completionHandler(nil)
    }
}

extension URLSessionConfiguration {
    func disable_proxies() {
        connectionProxyDictionary = [
            "HTTPEnable": 0, "HTTPSEnable": 0, "SOCKSEnable": 0,
            "ProxyAutoConfigEnable": 0, "ProxyAutoDiscoveryEnable": 0,
            "ExceptionsList": ["127.0.0.1", "localhost"],
        ]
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
        settings.disable_proxies()
        settings.timeoutIntervalForRequest = 30
        settings.timeoutIntervalForResource = 36
        session = URLSession(configuration: settings, delegate: NoRedirects(), delegateQueue: nil)
    }

    func invalidate() { session.invalidateAndCancel() }

    func version() async throws -> CoreVersion { try await get("version", timeout: 1) }
    func status() async throws -> CoreStatus { try await get("configs") }

    @concurrent func proxies() async throws -> ProxyCatalog {
        struct ProxyResponse: Decodable { let proxies: [String: ProxyRecord] }
        struct ProviderResponse: Decodable {
            struct Provider: Decodable { let proxies: [ProxyRecord]? }
            let providers: [String: Provider]
        }
        let response: ProxyResponse = try await get("proxies")
        let groups = response.proxies.values.compactMap(\.group).sorted {
            if $0.is_primary != $1.is_primary { return $0.is_primary }
            return $0.name.localizedStandardCompare($1.name) == .orderedAscending
        }
        var targets = response.proxies.mapValues { $0.target() }
        // Provider-only endpoints appear by name in a group but have no /proxies entry.
        if groups.contains(where: { $0.all.contains { targets[$0] == nil } }),
           let response: ProviderResponse = try? await get("providers/proxies") {
            for (provider, info) in response.providers.sorted(by: { $0.key < $1.key }) {
                for proxy in info.proxies ?? [] where targets[proxy.name] == nil {
                    targets[proxy.name] = proxy.target(provider: provider)
                }
            }
        }
        return ProxyCatalog(groups: groups, targets: targets)
    }

    func test_latency(_ name: String, provider: String?, in group: ProxyGroup) async throws -> Int {
        struct Result: Decodable { let delay: Int }
        var query = [URLQueryItem(name: "url", value: group.test_url), URLQueryItem(name: "timeout", value: "5000")]
        if let expected = group.expected_status {
            query.append(URLQueryItem(name: "expected", value: expected))
        }
        var url = if let provider {
            request("providers/proxies", provider, name, "healthcheck", query: query)
        } else {
            request("proxies", name, "delay", query: query)
        }
        url.timeoutInterval = 10
        return try JSONDecoder().decode(Result.self, from: try await send(url)).delay
    }

    @concurrent func rules() async throws -> [RouteRule] {
        let response: RulesResponse = try await get("rules")
        return response.rules
    }

    func connections() async throws -> ConnectionSnapshot { try await get("connections", timeout: 5) }

    func select(_ name: String, in group: String) async throws {
        var url = request("proxies", group)
        url.httpMethod = "PUT"
        try set_body(["name": name], on: &url)
        _ = try await send(url)
    }

    func close(_ id: String) async throws {
        var url = request("connections", id)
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

    private func request(_ path: String, _ segments: String..., query: [URLQueryItem] = []) -> URLRequest {
        var address = URLComponents()
        address.scheme = "http"
        address.host = "127.0.0.1"
        address.port = Int(port)
        address.percentEncodedPath = "/" + path
        let unreserved = CharacterSet(charactersIn: "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_~")
        for segment in segments {
            address.percentEncodedPath += "/" + (segment.addingPercentEncoding(withAllowedCharacters: unreserved) ?? "")
        }
        if !query.isEmpty {
            address.queryItems = query
            // Go decodes a literal + in a query value as a space.
            address.percentEncodedQuery = address.percentEncodedQuery?.replacingOccurrences(of: "+", with: "%2B")
        }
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
