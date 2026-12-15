import CryptoKit
import Foundation
import Network
import Security

struct ProxyRequest: Codable {
    static let max_encoded_size = 131_072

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

@objc protocol ProxyHelperService {
    func check(_ reply: @escaping @Sendable (String?) -> Void)
    func enable(_ payload: Data, reply: @escaping @Sendable (String?) -> Void)
    func leave_unchanged(_ reply: @escaping @Sendable (String?) -> Void)
    func restore(_ reply: @escaping @Sendable (String?) -> Void)
}

enum ProxyHelperIdentity {
    static let app_identifier = "io.kya8.clashy"
    static let service_name = "io.kya8.clashy.proxy-helper"
    static let install_root = URL(filePath: "/Library/PrivilegedHelperTools", directoryHint: .isDirectory)
    static let executable = install_root.appending(path: service_name)
    static let state_directory = install_root.appending(path: service_name + ".state", directoryHint: .isDirectory)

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
