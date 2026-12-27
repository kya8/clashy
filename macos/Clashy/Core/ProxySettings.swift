import Foundation
import Security
import SystemConfiguration

// Only these fields of a service's proxy protocol can cross the XPC boundary.
struct ProxySettings: Equatable {
    static let exceptions_key = kSCPropNetProxiesExceptionsList as String
    // Each proxy's switch, host, and port form one setting. An external edit
    // to any of them makes the entire endpoint ineligible for restoration.
    static let groups = [
        [kSCPropNetProxiesHTTPEnable, kSCPropNetProxiesHTTPProxy, kSCPropNetProxiesHTTPPort],
        [kSCPropNetProxiesHTTPSEnable, kSCPropNetProxiesHTTPSProxy, kSCPropNetProxiesHTTPSPort],
        [kSCPropNetProxiesSOCKSEnable, kSCPropNetProxiesSOCKSProxy, kSCPropNetProxiesSOCKSPort],
        [kSCPropNetProxiesProxyAutoConfigEnable],
        [kSCPropNetProxiesProxyAutoDiscoveryEnable],
    ].map { $0.map { $0 as String } }
    static let keys = groups.flatMap { $0 } + [exceptions_key]

    var values: [String: Any]
    var enabled: Bool

    init(values: [String: Any], enabled: Bool) {
        self.values = values
        self.enabled = enabled
    }

    init(_ proxy: SCNetworkProtocol) {
        let config = SCNetworkProtocolGetConfiguration(proxy) as? [String: Any] ?? [:]
        values = config.filter { Self.keys.contains($0.key) }
        enabled = SCNetworkProtocolGetEnabled(proxy)
    }

    static func == (lhs: Self, rhs: Self) -> Bool {
        lhs.enabled == rhs.enabled && (lhs.values as NSDictionary).isEqual(to: rhs.values)
    }

    var plist: [String: Any] { ["values": values, "enabled": enabled] }

    init(plist: Any?) throws {
        guard let fields = plist as? [String: Any], let enabled = fields["enabled"] as? Bool,
              let values = fields["values"] as? [String: Any] else {
            throw ClashyError("Invalid proxy settings.")
        }
        for (key, value) in values {
            guard Self.keys.contains(key) else { throw ClashyError("Unknown proxy setting.") }
            let valid: Bool
            switch key {
            case Self.exceptions_key: valid = value is [String]
            case _ where key.hasSuffix("Proxy"): valid = value is String
            case _ where key.hasSuffix("Port"): valid = (value as? Int).map { (0...65535).contains($0) } == true
            default: valid = value as? Int == 0 || value as? Int == 1
            }
            guard valid else { throw ClashyError("Invalid value for \(key).") }
        }
        self.init(values: values, enabled: enabled)
    }
}

// The write may have taken effect, so keep the previous settings for rollback.
struct ProxyCommitError: LocalizedError {
    let message: String
    var errorDescription: String? { message }
}

struct ProxyChange {
    let expected: ProxySettings
    let target: ProxySettings

    static let max_payload = 4 * 1024 * 1024

    static func encode(_ changes: [String: Self]) throws -> Data {
        let plist = changes.mapValues { ["expected": $0.expected.plist, "target": $0.target.plist] }
        return try PropertyListSerialization.data(fromPropertyList: plist, format: .binary, options: 0)
    }

    static func decode(_ payload: Data) throws -> [String: Self] {
        guard payload.count <= max_payload,
              let plist = try PropertyListSerialization.propertyList(from: payload, options: .init(), format: nil)
                as? [String: [String: Any]],
              !plist.isEmpty else { throw ClashyError("Invalid proxy settings request.") }
        return try plist.mapValues {
            try Self(expected: ProxySettings(plist: $0["expected"]), target: ProxySettings(plist: $0["target"]))
        }
    }

    // The app reads the settings before requesting a write. Recheck under the
    // system lock so an intervening edit cannot be overwritten by a stale request.
    static func apply(_ changes: [String: Self], authorization: AuthorizationRef? = nil) throws {
        let name = "Clashy" as CFString
        let preferences: SCPreferences?
        if let authorization {
            preferences = SCPreferencesCreateWithAuthorization(nil, name, nil, authorization)
        } else {
            guard geteuid() == 0 else { throw ClashyError("The proxy helper must run as root.") }
            preferences = SCPreferencesCreate(nil, name, nil)
        }
        guard let prefs = preferences, SCPreferencesLock(prefs, false) else {
            throw system_error("Couldn’t access macOS network settings")
        }
        defer { SCPreferencesUnlock(prefs) }
        var changed = false
        for (id, change) in changes {
            guard let service = SCNetworkServiceCopy(prefs, id as CFString),
                  let proxy = SCNetworkServiceCopyProtocol(service, kSCNetworkProtocolTypeProxies),
                  ProxySettings(proxy) == change.expected else {
                throw ClashyError("Network settings changed. Try again.")
            }
            guard change.target != change.expected else { continue }
            var config = SCNetworkProtocolGetConfiguration(proxy) as? [String: Any] ?? [:]
            for key in ProxySettings.keys { config[key] = change.target.values[key] }
            guard SCNetworkProtocolSetConfiguration(proxy, config as CFDictionary),
                  SCNetworkProtocolSetEnabled(proxy, change.target.enabled) else {
                throw system_error("Couldn’t set the proxy for a network service")
            }
            changed = true
        }
        if changed && !SCPreferencesCommitChanges(prefs) {
            throw system_error("Couldn’t save the system proxy settings")
        }
        guard SCPreferencesApplyChanges(prefs) else {
            throw ProxyCommitError(message: system_error("Couldn’t apply the system proxy settings").message)
        }
    }

    private static func system_error(_ reason: String) -> ClashyError {
        let code = SCError()
        return ClashyError("\(reason). \(String(cString: SCErrorString(code)))")
    }
}
