import Foundation
import Network
import Security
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

@MainActor
final class ProxyPreferences {
    private let recovery_file: URL
    private var kept_file: URL { recovery_file.appendingPathExtension("kept") }
    private let privileged: Bool
    private var authorization: AuthorizationRef?
    var has_pending_changes: Bool { FileManager.default.fileExists(atPath: recovery_file.path) }

    private let exceptions_key = kSCPropNetProxiesExceptionsList as String
    private let keys = [
        kSCPropNetProxiesHTTPEnable, kSCPropNetProxiesHTTPProxy, kSCPropNetProxiesHTTPPort,
        kSCPropNetProxiesHTTPSEnable, kSCPropNetProxiesHTTPSProxy, kSCPropNetProxiesHTTPSPort,
        kSCPropNetProxiesSOCKSEnable, kSCPropNetProxiesSOCKSProxy, kSCPropNetProxiesSOCKSPort,
        kSCPropNetProxiesProxyAutoConfigEnable, kSCPropNetProxiesProxyAutoDiscoveryEnable,
        kSCPropNetProxiesExceptionsList,
    ].map { $0 as String }

    init(recovery_file: URL, privileged: Bool = false) {
        self.recovery_file = recovery_file
        self.privileged = privileged
    }

    func enable(_ request: ProxyRequest) throws {
        guard !has_pending_changes else { throw ClashyError("Restore the previous system proxy before applying new settings.") }
        let kept = FileManager.default.fileExists(atPath: kept_file.path) ? try read_records(kept_file) : [:]
        let applied = proxy_values(request.ports, host: request.host, bypasses: request.bypasses)
        try with_preferences { prefs in
            guard let set = SCNetworkSetCopyCurrent(prefs),
                  let services = SCNetworkSetCopyServices(set) as? [SCNetworkService] else {
                throw ClashyError("macOS has no active network location.")
            }
            var records: [String: Record] = [:]
            for service in services where SCNetworkServiceGetEnabled(service) {
                guard let proxy = SCNetworkServiceCopyProtocol(service, kSCNetworkProtocolTypeProxies),
                      let id = SCNetworkServiceGetServiceID(service) as String? else { continue }
                var config = SCNetworkProtocolGetConfiguration(proxy) as? [String: Any] ?? [:]
                let current = subset(config)
                let enabled = SCNetworkProtocolGetEnabled(proxy)
                // Carry the original settings forward only if the proxy is still exactly as we left it.
                if let previous = kept[id], enabled, same(current, previous.applied) {
                    records[id] = Record(original: previous.original, applied: applied,
                                         initially_enabled: previous.initially_enabled)
                } else {
                    records[id] = Record(original: current, applied: applied, initially_enabled: enabled)
                }
                for key in keys { config[key] = applied[key] }
                guard SCNetworkProtocolSetConfiguration(proxy, config as CFDictionary),
                      SCNetworkProtocolSetEnabled(proxy, true) else {
                    throw system_error("Couldn’t set the proxy for a network service")
                }
            }
            guard !records.isEmpty else { throw ClashyError("No enabled network service supports system proxies.") }
            let data = try PropertyListSerialization.data(
                fromPropertyList: records.mapValues(\.plist), format: .binary, options: 0
            )
            try data.write(to: recovery_file, options: .atomic)
            guard SCPreferencesCommitChanges(prefs) else {
                let error = system_error("Couldn’t save the system proxy settings")
                try? FileManager.default.removeItem(at: recovery_file)
                throw error
            }
            guard SCPreferencesApplyChanges(prefs) else {
                throw system_error("Couldn’t apply the system proxy settings")
            }
            if !kept.isEmpty { try FileManager.default.removeItem(at: kept_file) }
        }
    }

    // Kept settings are a baseline for a future enable, never a pending crash recovery.
    func leave_unchanged() throws {
        guard has_pending_changes else { return }
        try FileManager.default.moveItem(at: recovery_file, to: kept_file)
    }

    private func read_records(_ file: URL) throws -> [String: Record] {
        let data = try Data(contentsOf: file)
        guard let raw = try PropertyListSerialization.propertyList(from: data, format: nil) as? [String: [String: Any]],
              !raw.isEmpty else {
            throw ClashyError("The system proxy recovery file could not be read.")
        }
        return try raw.mapValues { try Record(plist: $0) }
    }

    func restore(including_kept: Bool = false) throws {
        guard has_pending_changes || (including_kept && FileManager.default.fileExists(atPath: kept_file.path)) else { return }
        let records = try read_records(has_pending_changes ? recovery_file : kept_file)
        try with_preferences { prefs in
            var changed = false
            for (id, record) in records {
                guard let service = SCNetworkServiceCopy(prefs, id as CFString),
                      let proxy = SCNetworkServiceCopyProtocol(service, kSCNetworkProtocolTypeProxies) else { continue }
                var config = SCNetworkProtocolGetConfiguration(proxy) as? [String: Any] ?? [:]
                // Recovery records written before bypasses were supported don't own this key.
                let managed_keys = keys.filter { $0 != exceptions_key || record.applied[$0] != nil }
                let owns_all_fields = managed_keys.allSatisfy { same(config[$0], record.applied[$0]) }
                var changed_service = false
                for key in managed_keys where same(config[key], record.applied[key]) && !same(config[key], record.original[key]) {
                    config[key] = record.original[key]
                    changed_service = true
                }
                if changed_service {
                    guard SCNetworkProtocolSetConfiguration(proxy, config as CFDictionary) else {
                        throw system_error("Couldn’t restore a network service’s proxy")
                    }
                    changed = true
                }
                if owns_all_fields && !record.initially_enabled && SCNetworkProtocolGetEnabled(proxy) {
                    guard SCNetworkProtocolSetEnabled(proxy, false) else {
                        throw system_error("Couldn’t restore a network service’s proxy state")
                    }
                    changed = true
                }
            }
            if changed {
                try commit(prefs)
            } else if !SCPreferencesApplyChanges(prefs) {
                throw system_error("Couldn’t apply the restored system proxy")
            }
        }
        if FileManager.default.fileExists(atPath: kept_file.path) {
            try FileManager.default.removeItem(at: kept_file)
        }
        if has_pending_changes { try FileManager.default.removeItem(at: recovery_file) }
    }

    func release_authorization() {
        if let authorization {
            AuthorizationFree(authorization, [])
            self.authorization = nil
        }
    }

    private func with_preferences(_ change: (SCPreferences) throws -> Void) throws {
        let name = "clashy" as CFString
        let preferences: SCPreferences?
        if privileged {
            guard geteuid() == 0 else { throw ClashyError("The proxy helper must run as root.") }
            preferences = SCPreferencesCreate(nil, name, nil)
        } else {
            if authorization == nil {
                let result = AuthorizationCreate(nil, nil, [], &authorization)
                guard result == errAuthorizationSuccess else {
                    throw ClashyError("macOS declined authorization to change proxy settings (\(result)).")
                }
            }
            preferences = SCPreferencesCreateWithAuthorization(nil, name, nil, authorization)
        }
        guard let prefs = preferences, SCPreferencesLock(prefs, false) else {
            throw system_error("Couldn’t access macOS network settings")
        }
        defer { SCPreferencesUnlock(prefs) }
        try change(prefs)
    }

    private func commit(_ prefs: SCPreferences) throws {
        guard SCPreferencesCommitChanges(prefs), SCPreferencesApplyChanges(prefs) else {
            throw system_error("Couldn’t apply the system proxy settings")
        }
    }

    private func system_error(_ reason: String) -> ClashyError {
        let code = SCError()
        let detail = String(cString: SCErrorString(code))
        return ClashyError("\(reason). \(detail)")
    }

    private func subset(_ config: [String: Any]) -> [String: Any] {
        config.filter { keys.contains($0.key) }
    }

    private func proxy_values(_ ports: ProxyPorts, host: String, bypasses: [String]) -> [String: Any] {
        var values: [String: Any] = [
            exceptions_key: bypasses,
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

    private func same(_ left: Any?, _ right: Any?) -> Bool {
        if left == nil { return right == nil }
        return (left as? NSObject)?.isEqual(right) == true
    }

    private struct Record {
        var original: [String: Any]
        var applied: [String: Any]
        var initially_enabled: Bool

        var plist: [String: Any] { ["original": original, "applied": applied, "enabled": initially_enabled] }

        init(original: [String: Any], applied: [String: Any], initially_enabled: Bool) {
            self.original = original
            self.applied = applied
            self.initially_enabled = initially_enabled
        }

        init(plist: [String: Any]) throws {
            guard let original = plist["original"] as? [String: Any],
                  let applied = plist["applied"] as? [String: Any],
                  let enabled = plist["enabled"] as? Bool else {
                throw ClashyError("The system proxy recovery file contains an invalid record.")
            }
            self.init(original: original, applied: applied, initially_enabled: enabled)
        }
    }
}
