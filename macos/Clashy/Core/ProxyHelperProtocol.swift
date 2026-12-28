import CryptoKit
import Foundation
import Security

@objc protocol ProxyHelperService {
    func check(_ reply: @escaping @Sendable (String?) -> Void)
    // Return the error, if any, and whether the settings were committed.
    func apply(_ payload: Data, reply: @escaping @Sendable (String?, Bool) -> Void)
    // The connection owns a single utun, from reservation through teardown.
    func reserveTunnel(_ reply: @escaping @Sendable (FileHandle?, String?, String?) -> Void)
    func prepareTunnel(_ payload: Data, reply: @escaping @Sendable (String?) -> Void)
    func activateTunnel(_ reply: @escaping @Sendable (String?) -> Void)
    func endTunnel(_ reply: @escaping @Sendable () -> Void)
}

// Only normalized network parameters cross the privilege boundary.
struct TunnelNetwork: Codable, Equatable, Sendable {
    let addresses: [String]
    let mtu: UInt16
    let auto_route: Bool
    let routes: [String]
    let exclusions: [String]
    let register_dns: Bool
}

enum ProxyHelperIdentity {
    static let app_identifier = "io.kya8.clashy"
    static let identifier = "io.kya8.clashy.proxy-helper"
    // A distinct endpoint prevents status checks from starting a legacy helper
    // that would restore its own saved settings on launch.
    static let service_name = identifier + ".settings"
    static let install_root = URL(filePath: "/Library/PrivilegedHelperTools", directoryHint: .isDirectory)
    static let executable = install_root.appending(path: identifier)
    static let plist = URL(filePath: "/Library/LaunchDaemons/\(identifier).plist")

    static func requirement(for identifier: String) throws -> String {
        var running: SecCode?
        var code: SecStaticCode?
        var info: CFDictionary?
        guard SecCodeCopySelf([], &running) == errSecSuccess, let running,
              SecCodeCopyStaticCode(running, [], &code) == errSecSuccess, let code,
              SecCodeCopySigningInformation(code, SecCSFlags(rawValue: kSecCSSigningInformation), &info) == errSecSuccess,
              let fields = info as? [String: Any],
              let leaf = (fields[kSecCodeInfoCertificates as String] as? [SecCertificate])?.first else {
            throw ClashyError("The proxy helper requires a Clashy build signed with a code-signing certificate.")
        }
        // The requirement language identifies a certificate by the SHA-1 digest of its DER encoding.
        let digest = Insecure.SHA1.hash(data: SecCertificateCopyData(leaf) as Data)
        let fingerprint = digest.map { String(format: "%02x", $0) }.joined()
        return "identifier \"\(identifier)\" and certificate leaf = H\"\(fingerprint)\""
    }
}
