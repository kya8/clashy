import Foundation
import Network
import SystemConfiguration

struct ProxyPorts: Equatable {
    let http: Int
    let socks: Int
}

enum ProxyBypasses {
    static let defaults = [
        "localhost", "*.localhost", "*.local", "*.ts.net", "::1",
        "127.0.0.0/8", "10.0.0.0/8", "172.16.0.0/12", "192.168.0.0/16",
        "169.254.0.0/16", "100.64.0.0/10",
    ]

    static func validate(_ bypasses: [String]) throws {
        for entry in bypasses {
            let valid: Bool
            if entry.contains("/") {
                valid = entry.contains(":") == false && IPPrefix(entry) != nil
            } else if entry.contains(":") {
                valid = IPv6Address(entry) != nil
            } else {
                valid = !entry.isEmpty && entry.allSatisfy {
                    $0.isLetter || $0.isNumber || ".-_*".contains($0)
                }
            }
            guard valid else {
                throw ClashyError("“\(entry)” is not a valid host, domain pattern, IP address, or IPv4 CIDR range.")
            }
        }
    }
}

struct ProxyRequest {
    let http: Int
    let socks: Int
    let host: String
    let bypasses: [String]

    var ports: ProxyPorts { ProxyPorts(http: http, socks: socks) }

    func validate() throws {
        guard (0...65_535).contains(http), (0...65_535).contains(socks), http != 0 || socks != 0 else {
            throw ClashyError("Provide at least one valid proxy port.")
        }
        guard IPv4Address(host)?.rawValue.first == 127 || IPv6Address(host) == IPv6Address.loopback else {
            throw ClashyError("The system proxy server must use a loopback address.")
        }
        guard bypasses.count <= 256, bypasses.allSatisfy({ $0.utf8.count <= 253 }) else {
            throw ClashyError("The bypass list supports up to 256 entries of 253 bytes each.")
        }
        try ProxyBypasses.validate(bypasses)
    }
}

@MainActor
final class ProxyPreferences {
    private var active_changes: [String: ProxyChange] = [:]
    var has_pending_changes: Bool { !active_changes.isEmpty }

    func enable(_ request: ProxyRequest, apply: @MainActor ([String: ProxyChange]) async throws -> Void) async throws {
        try request.validate()
        let applied = proxy_values(request.ports, host: request.host, bypasses: request.bypasses)
        let target = ProxySettings(values: applied, enabled: true)
        // A manual stop can leave the proxy on. Keep the original settings
        // across restarts unless the new core needs a different configuration.
        if let previous = active_changes.values.first {
            if previous.target == target { return }
            try await restore(apply: apply)
        }
        guard let prefs = SCPreferencesCreate(nil, "Clashy" as CFString, nil),
              let set = SCNetworkSetCopyCurrent(prefs),
              let services = SCNetworkSetCopyServices(set) as? [SCNetworkService] else {
            throw ClashyError("macOS has no active network location.")
        }
        var changes: [String: ProxyChange] = [:]
        for service in services where SCNetworkServiceGetEnabled(service) {
            guard let proxy = SCNetworkServiceCopyProtocol(service, kSCNetworkProtocolTypeProxies),
                  let id = SCNetworkServiceGetServiceID(service) as String? else { continue }
            changes[id] = ProxyChange(expected: ProxySettings(proxy), target: target)
        }
        guard !changes.isEmpty else { throw ClashyError("No enabled network service supports system proxies.") }
        do {
            try await apply(changes)
        } catch let error as ProxyCommitError {
            active_changes = changes
            throw error
        }
        active_changes = changes
    }

    func restore(apply: @MainActor ([String: ProxyChange]) async throws -> Void) async throws {
        guard has_pending_changes else { return }
        guard let prefs = SCPreferencesCreate(nil, "Clashy" as CFString, nil) else {
            throw ClashyError("Couldn’t read macOS network settings.")
        }
        var changes: [String: ProxyChange] = [:]
        for (id, change) in active_changes {
            guard let service = SCNetworkServiceCopy(prefs, id as CFString),
                  let proxy = SCNetworkServiceCopyProtocol(service, kSCNetworkProtocolTypeProxies) else { continue }
            let current = ProxySettings(proxy)
            changes[id] = ProxyChange(expected: current, target: change.restored(current))
        }
        if !changes.isEmpty { try await apply(changes) }
        active_changes.removeAll()
    }

    private func proxy_values(_ ports: ProxyPorts, host: String, bypasses: [String]) -> [String: Any] {
        var values: [String: Any] = [
            ProxySettings.exceptions_key: bypasses,
            kSCPropNetProxiesHTTPEnable as String: ports.http == 0 ? 0 : 1,
            kSCPropNetProxiesHTTPSEnable as String: ports.http == 0 ? 0 : 1,
            kSCPropNetProxiesSOCKSEnable as String: ports.socks == 0 ? 0 : 1,
            kSCPropNetProxiesProxyAutoConfigEnable as String: 0,
            kSCPropNetProxiesProxyAutoDiscoveryEnable as String: 0,
        ]
        if ports.http != 0 {
            values[kSCPropNetProxiesHTTPProxy as String] = host
            values[kSCPropNetProxiesHTTPSProxy as String] = host
            values[kSCPropNetProxiesHTTPPort as String] = ports.http
            values[kSCPropNetProxiesHTTPSPort as String] = ports.http
        }
        if ports.socks != 0 {
            values[kSCPropNetProxiesSOCKSProxy as String] = host
            values[kSCPropNetProxiesSOCKSPort as String] = ports.socks
        }
        return values
    }
}

private extension ProxyChange {
    func restored(_ current: ProxySettings) -> ProxySettings {
        let original = expected.values
        let applied = target.values
        func same(_ left: Any?, _ right: Any?) -> Bool {
            if left == nil { return right == nil }
            return (left as? NSObject)?.isEqual(right) == true
        }

        // A previous run may have left our endpoint in place without a baseline.
        // Restoring it would leave traffic pointed at a stopped core.
        let same_proxy = ProxySettings.groups.allSatisfy { keys in
            let original_on = original[keys[0]] as? Int == 1
            let applied_on = applied[keys[0]] as? Int == 1
            return original_on == applied_on && (!applied_on || keys.allSatisfy { same(original[$0], applied[$0]) })
        }
        var restored = current
        var owns_all_fields = true
        for keys in ProxySettings.groups {
            guard keys.allSatisfy({ same(current.values[$0], applied[$0]) }) else {
                owns_all_fields = false
                continue
            }
            if original.isEmpty || same_proxy {
                restored.values[keys[0]] = 0
                for key in keys.dropFirst() { restored.values[key] = nil }
            } else {
                for key in keys { restored.values[key] = original[key] }
            }
        }
        let exceptions = ProxySettings.exceptions_key
        if same(current.values[exceptions], applied[exceptions]) {
            restored.values[exceptions] = original[exceptions]
        } else {
            owns_all_fields = false
        }
        if owns_all_fields && !expected.enabled { restored.enabled = false }
        return restored
    }
}
