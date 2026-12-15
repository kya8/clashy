import Foundation
import Synchronization

@MainActor
final class SystemProxy {
    private let preferences: ProxyPreferences
    private let helper = ProxyHelperClient()
    private var helper_pending = false

    var has_pending_changes: Bool { preferences.has_pending_changes || helper_pending }

    init(recovery_file: URL) {
        preferences = ProxyPreferences(recovery_file: recovery_file)
    }

    func enable(_ ports: ProxyPorts, host: String, bypasses: [String]) async throws {
        let request = ProxyRequest(http: ports.http, socks: ports.socks, host: host, bypasses: bypasses)
        guard !has_pending_changes else {
            throw ClashyError("Restore the previous system proxy before applying new settings.")
        }
        if ProxyHelperClient.is_installed {
            try request.validate()
            let payload = try JSONEncoder().encode(request)
            try await helper.call { proxy, reply in proxy.check(reply) }
            helper_pending = true
            try await helper.call { proxy, reply in proxy.enable(payload, reply: reply) }
        } else {
            try preferences.enable(request)
        }
    }

    func restore() async throws {
        try preferences.restore()
        if helper_pending {
            do {
                try await helper.call { proxy, reply in proxy.restore(reply) }
            } catch let error as ProxyHelperConnectionError {
                // A reconnect lets launchd restart the helper and recover its journal after an interruption.
                if !ProxyHelperClient.is_installed { throw error }
                try await helper.call { proxy, reply in proxy.restore(reply) }
            }
            helper_pending = false
        }
    }

    func leave_unchanged() async throws {
        if helper_pending {
            do {
                try await helper.call { proxy, reply in proxy.leave_unchanged(reply) }
            } catch is ProxyHelperConnectionError {
                throw ClashyError("The proxy helper could not leave the proxy on. Turn off System Proxy to quit, then update the helper from Settings → System Proxy.")
            }
            helper_pending = false
        } else {
            try preferences.leave_unchanged()
        }
    }

    func release_authorization() {
        preferences.release_authorization()
        helper.disconnect()
    }
}

@MainActor
final class ProxyHelperClient {
    static var is_installed: Bool {
        var metadata = stat()
        return lstat(ProxyHelperIdentity.executable.path, &metadata) == 0 && metadata.st_uid == 0
            && metadata.st_mode & S_IFMT == S_IFREG && metadata.st_mode & 0o022 == 0
    }

    static var setup_script: URL? {
        Bundle.main.url(forResource: "manage", withExtension: nil, subdirectory: "ProxyHelper")
    }

    private var connection: NSXPCConnection?

    func disconnect() {
        connection?.invalidate()
        connection = nil
    }

    func call(_ operation: (ProxyHelperService, @escaping @Sendable (String?) -> Void) -> Void) async throws {
        let channel = try open()
        let response: String?
        do {
            response = try await withCheckedThrowingContinuation { continuation in
                let reply = ProxyHelperReply(continuation)
                let on_error: @Sendable (any Error) -> Void = { error in
                    reply.finish(.failure(ProxyHelperConnectionError(message: "Couldn’t reach the proxy helper. \(error.localizedDescription)")))
                }
                let remote = channel.remoteObjectProxyWithErrorHandler(on_error)
                guard let proxy = remote as? ProxyHelperService else {
                    reply.finish(.failure(ProxyHelperConnectionError(message: "The proxy helper did not provide a connection.")))
                    return
                }
                DispatchQueue.global().asyncAfter(deadline: .now() + .seconds(5)) {
                    reply.finish(.failure(ProxyHelperConnectionError(message: "The proxy helper did not respond.")))
                }
                operation(proxy) { reply.finish(.success($0)) }
            }
        } catch {
            if connection === channel { disconnect() }
            throw error
        }
        if let response { throw ClashyError(response) }
    }

    private func open() throws -> NSXPCConnection {
        if let connection { return connection }
        let requirement = try ProxyHelperIdentity.requirement(for: ProxyHelperIdentity.service_name)
        let connection = NSXPCConnection(machServiceName: ProxyHelperIdentity.service_name, options: .privileged)
        connection.setCodeSigningRequirement(requirement)
        connection.remoteObjectInterface = NSXPCInterface(with: ProxyHelperService.self)
        connection.resume()
        self.connection = connection
        return connection
    }
}

private struct ProxyHelperConnectionError: LocalizedError {
    let message: String
    var errorDescription: String? { message }
}

private final class ProxyHelperReply: Sendable {
    private let continuation: Mutex<CheckedContinuation<String?, any Error>?>

    init(_ continuation: CheckedContinuation<String?, any Error>) {
        self.continuation = Mutex(continuation)
    }

    func finish(_ result: Result<String?, any Error>) {
        let pending = continuation.withLock { current in
            let pending = current
            current = nil
            return pending
        }
        pending?.resume(with: result)
    }
}
