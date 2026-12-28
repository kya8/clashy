import Foundation

struct ProxyHelperInstallation {
    enum Update { case required, available }

    let version: String?
    let update: Update?
    let supports_tun: Bool
    var is_compatible: Bool { update != .required }

    static var current: Self? {
        let executable = ProxyHelperIdentity.executable
        var metadata = stat()
        guard lstat(executable.path, &metadata) == 0, metadata.st_uid == 0,
              metadata.st_mode & S_IFMT == S_IFREG, metadata.st_mode & 0o022 == 0 else { return nil }

        let info = CFBundleCopyInfoDictionaryForURL(executable as CFURL) as? [String: Any] ?? [:]
        return Self(info: info, supports_settings: supports_settings)
    }

    private static var supports_settings: Bool {
        guard let data = try? Data(contentsOf: ProxyHelperIdentity.plist),
              let plist = try? PropertyListSerialization.propertyList(from: data, options: .init(), format: nil) as? [String: Any],
              let services = plist["MachServices"] as? [String: Bool] else { return false }
        return services[ProxyHelperIdentity.service_name] == true
    }

    private init(info: [String: Any], supports_settings: Bool) {
        let minimum_key = "ClashyMinimumHelperVersion"
        let latest_key = "ClashyLatestHelperVersion"
        let app = Bundle.main.infoDictionary
        version = info["ClashyVersion"] as? String
        supports_tun = info["ClashyTunnelProtocol"] as? String == "1"

        // Hash-only builds still advertise the milestones they include. Older
        // unversioned helpers can only guarantee the first .settings protocol.
        let installed = HelperVersion(version)
            ?? [minimum_key, latest_key].compactMap { HelperVersion(info[$0] as? String) }.max()
            ?? HelperVersion("v0.3.0-1-g55c7aa8")
        guard supports_settings, let installed,
              let minimum = HelperVersion(app?[minimum_key] as? String), installed >= minimum else {
            update = .required
            return
        }
        if !supports_tun || HelperVersion(app?[latest_key] as? String).map({ installed < $0 }) == true {
            update = .available
        } else {
            update = nil
        }
    }
}

// A git describe distance orders builds after their tag. The abbreviated
// commit hash identifies the build but carries no ordering information.
private struct HelperVersion: Comparable {
    let release: String
    let suffix: String
    let distance: Int

    init?(_ name: String?) {
        guard let name,
              let match = name.wholeMatch(of: /v([0-9]+\.[0-9]+\.[0-9]+)(.*?)(?:-([0-9]+)-g[0-9a-f]+)?/) else {
            return nil
        }
        release = String(match.1)
        suffix = String(match.2.prefix { $0 != "+" })
        distance = match.3.flatMap { Int($0) } ?? 0
    }

    static func < (lhs: Self, rhs: Self) -> Bool {
        if lhs.release != rhs.release {
            return lhs.release.compare(rhs.release, options: .numeric) == .orderedAscending
        }
        if lhs.suffix != rhs.suffix {
            if lhs.suffix.isEmpty || rhs.suffix.isEmpty { return rhs.suffix.isEmpty }
            return lhs.suffix.compare(rhs.suffix, options: .numeric) == .orderedAscending
        }
        return lhs.distance < rhs.distance
    }
}
