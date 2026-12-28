import Foundation
import Security
import Synchronization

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

final class ProxyHelperListener: NSObject, NSXPCListenerDelegate, Sendable {
    private struct Activity {
        var connections = 0
        var idle_timer: Task<Void, Error>?
    }

    private let uid: uid_t
    private let activity = Mutex(Activity())

    init(uid: uid_t) {
        self.uid = uid
        super.init()
        activity.withLock { $0.idle_timer = schedule_exit() }
    }

    private func schedule_exit() -> Task<Void, Error> {
        Task { [weak self] in
            try await Task.sleep(for: .seconds(60))
            // A connection may have cancelled the timer just as it woke up.
            self?.activity.withLock { _ in
                if !Task.isCancelled { exit(EXIT_SUCCESS) }
            }
        }
    }

    func listener(_ listener: NSXPCListener, shouldAcceptNewConnection connection: NSXPCConnection) -> Bool {
        guard connection.effectiveUserIdentifier == uid else { return false }
        let peer = ProxyHelperPeer(connection: connection)
        activity.withLock { state in
            state.idle_timer?.cancel()
            state.idle_timer = nil
            state.connections += 1
        }
        connection.invalidationHandler = { [self] in
            peer.invalidate()
            activity.withLock { state in
                state.connections -= 1
                if state.connections == 0 { state.idle_timer = schedule_exit() }
            }
        }
        connection.exportedInterface = NSXPCInterface(with: ProxyHelperService.self)
        connection.exportedObject = peer
        connection.resume()
        return true
    }
}

// The only operation on the weak connection across queues is invalidate().
final class ProxyHelperPeer: NSObject, ProxyHelperService, @unchecked Sendable {
    private struct State {
        var owner: UUID?
        var tunnel: Tunnel?
    }

    private static let session = Mutex(State())
    private let id = UUID()
    private weak var connection: NSXPCConnection?

    init(connection: NSXPCConnection) {
        self.connection = connection
    }

    func invalidate() {
        Self.session.withLock { state in
            if state.owner == id { state = State() }
        }
    }

    func reserveTunnel(_ reply: @escaping @Sendable (FileHandle?, String?, String?) -> Void) {
        do {
            try Self.session.withLock { state in
                guard state.owner == nil else { throw ClashyError("Another Clashy tunnel is active.") }
                let tunnel = try Tunnel()
                state.owner = id
                state.tunnel = tunnel
                reply(tunnel.handle, tunnel.name, nil)
            }
        } catch { reply(nil, nil, error.localizedDescription) }
    }

    private func change(_ reply: @escaping @Sendable (String?) -> Void, _ work: (Tunnel) throws -> Void) {
        do {
            try Self.session.withLock { state in
                guard state.owner == id, let tunnel = state.tunnel else { throw ClashyError("The TUN session ended.") }
                try work(tunnel)
            }
            reply(nil)
        } catch {
            invalidate()
            reply(error.localizedDescription)
        }
    }

    func prepareTunnel(_ payload: Data, reply: @escaping @Sendable (String?) -> Void) {
        change(reply) { try $0.prepare(payload) }
    }

    func activateTunnel(_ reply: @escaping @Sendable (String?) -> Void) {
        change(reply) { tunnel in
            try tunnel.activate { [weak self] in self?.connection?.invalidate() }
        }
    }

    func endTunnel(_ reply: @escaping @Sendable () -> Void) {
        invalidate()
        reply()
    }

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
