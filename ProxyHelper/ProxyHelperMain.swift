import Foundation
import Security

@main
enum ProxyHelperMain {
    @MainActor static func main() {
        umask(0o077)
        do {
            try run()
        } catch {
            FileHandle.standardError.write(Data((error.localizedDescription + "\n").utf8))
            exit(1)
        }
    }

    @MainActor private static func run() throws {
        let arguments = Array(CommandLine.arguments.dropFirst())
        if arguments.count == 2, arguments[0] == "--verify-app" {
            try verify_app(at: URL(filePath: arguments[1]))
            return
        }

        guard geteuid() == 0 else { throw ClashyError("The proxy helper must run as root.") }
        guard arguments.count == 1, let uid = uid_t(arguments[0]), uid > 0 else {
            throw ClashyError("The proxy helper requires the installed user ID.")
        }

        let requirement = try ProxyHelperIdentity.requirement(for: ProxyHelperIdentity.app_identifier)
        let delegate = ProxyHelperListener(uid: uid)
        let listener = NSXPCListener(machServiceName: ProxyHelperIdentity.service_name)
        listener.setConnectionCodeSigningRequirement(requirement)
        listener.delegate = delegate
        listener.resume()
        withExtendedLifetime((listener, delegate)) { RunLoop.main.run() }
    }

    private static func verify_app(at url: URL) throws {
        let expression = try ProxyHelperIdentity.requirement(for: ProxyHelperIdentity.app_identifier)
        var requirement: SecRequirement?
        var code: SecStaticCode?
        let checks = SecCSFlags(rawValue: kSecCSStrictValidate | kSecCSCheckAllArchitectures)
        guard SecRequirementCreateWithString(expression as CFString, [], &requirement) == errSecSuccess,
              SecStaticCodeCreateWithPath(url as CFURL, [], &code) == errSecSuccess, let code,
              SecStaticCodeCheckValidity(code, checks, requirement) == errSecSuccess else {
            throw ClashyError("The Clashy app and proxy helper must have intact signatures from the same certificate.")
        }
    }
}

final class ProxyHelperListener: NSObject, NSXPCListenerDelegate {
    private let uid: uid_t

    init(uid: uid_t) { self.uid = uid }

    func listener(_ listener: NSXPCListener, shouldAcceptNewConnection connection: NSXPCConnection) -> Bool {
        guard connection.effectiveUserIdentifier == uid else { return false }
        connection.exportedInterface = NSXPCInterface(with: ProxyHelperService.self)
        connection.exportedObject = ProxyHelperPeer()
        connection.resume()
        return true
    }
}

final class ProxyHelperPeer: NSObject, ProxyHelperService {
    func check(_ reply: @escaping @Sendable (String?) -> Void) { reply(nil) }

    func apply(_ payload: Data, reply: @escaping @Sendable (String?, Bool) -> Void) {
        do {
            try ProxyChange.apply(ProxyChange.decode(payload))
            reply(nil, true)
        } catch {
            reply(error.localizedDescription, error is ProxyCommitError)
        }
    }
}
