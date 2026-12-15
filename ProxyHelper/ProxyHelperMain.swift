import Foundation
import OSLog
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
        let directory = ProxyHelperIdentity.state_directory
        var metadata = stat()
        guard lstat(directory.path, &metadata) == 0, metadata.st_uid == 0,
              metadata.st_mode & S_IFMT == S_IFDIR, metadata.st_mode & 0o777 == 0o700 else {
            throw ClashyError("The proxy helper’s recovery directory is missing or has unsafe permissions.")
        }
        let preferences = ProxyPreferences(recovery_file: directory.appending(path: "system-proxy.plist"), privileged: true)
        if arguments == ["--restore"] {
            try preferences.restore(including_kept: true)
            return
        }
        guard arguments.count == 1, let uid = uid_t(arguments[0]), uid > 0 else {
            throw ClashyError("The proxy helper requires the installed user ID.")
        }

        let requirement = try ProxyHelperIdentity.requirement(for: ProxyHelperIdentity.app_identifier)
        try preferences.restore()
        let controller = ProxyHelperController(preferences: preferences)
        let delegate = ProxyHelperListener(uid: uid, controller: controller)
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
    private let controller: ProxyHelperController

    init(uid: uid_t, controller: ProxyHelperController) {
        self.uid = uid
        self.controller = controller
    }

    func listener(_ listener: NSXPCListener, shouldAcceptNewConnection connection: NSXPCConnection) -> Bool {
        guard connection.effectiveUserIdentifier == uid else { return false }
        let peer = ProxyHelperPeer(controller: controller)
        connection.exportedInterface = NSXPCInterface(with: ProxyHelperService.self)
        connection.exportedObject = peer
        connection.invalidationHandler = {
            peer.connection_closed()
        }
        connection.resume()
        return true
    }
}

final class ProxyHelperPeer: NSObject, ProxyHelperService, Sendable {
    private let controller: ProxyHelperController
    private let id = UUID()
    @MainActor private var closed = false

    init(controller: ProxyHelperController) {
        self.controller = controller
    }

    func check(_ reply: @escaping @Sendable (String?) -> Void) { reply(nil) }

    func enable(_ payload: Data, reply: @escaping @Sendable (String?) -> Void) {
        Task { @MainActor in
            guard !closed else { reply("The proxy helper connection closed."); return }
            do {
                try controller.enable(payload, for: id)
                reply(nil)
            } catch {
                reply(error.localizedDescription)
            }
        }
    }

    func restore(_ reply: @escaping @Sendable (String?) -> Void) {
        Task { @MainActor in
            do {
                try controller.restore(for: id)
                reply(nil)
            } catch {
                reply(error.localizedDescription)
            }
        }
    }

    func leave_unchanged(_ reply: @escaping @Sendable (String?) -> Void) {
        Task { @MainActor in
            do {
                try controller.leave_unchanged(for: id)
                reply(nil)
            } catch {
                reply(error.localizedDescription)
            }
        }
    }

    func connection_closed() {
        Task { @MainActor in
            closed = true
            controller.disconnect(id)
        }
    }
}

@MainActor
final class ProxyHelperController {
    private let preferences: ProxyPreferences
    private var owner: UUID?
    private let logger = Logger(subsystem: ProxyHelperIdentity.service_name, category: "proxy")

    init(preferences: ProxyPreferences) { self.preferences = preferences }

    func enable(_ payload: Data, for peer: UUID) throws {
        guard owner == nil else { throw ClashyError("Another Clashy session is managing the system proxy.") }
        guard payload.count <= ProxyRequest.max_encoded_size else { throw ClashyError("The proxy request is too large.") }
        let request = try JSONDecoder().decode(ProxyRequest.self, from: payload)
        try request.validate()
        try preferences.restore()
        owner = peer
        do {
            try preferences.enable(request)
        } catch {
            do {
                try restore(for: peer)
            } catch let recovery {
                throw ClashyError("\(error.localizedDescription) Proxy recovery also failed. \(recovery.localizedDescription)")
            }
            throw error
        }
    }

    func restore(for peer: UUID) throws {
        // A session whose enable failed can clean up without changing another session’s proxy.
        guard owner == nil || owner == peer else { return }
        try preferences.restore()
        owner = nil
    }

    func leave_unchanged(for peer: UUID) throws {
        guard owner == peer else { throw ClashyError("This session no longer manages the system proxy.") }
        try preferences.leave_unchanged()
        owner = nil
    }

    func disconnect(_ peer: UUID) {
        guard owner == peer else { return }
        owner = nil
        do {
            try preferences.restore()
        } catch {
            logger.error("Proxy recovery after disconnect failed: \(error.localizedDescription)")
        }
    }
}
