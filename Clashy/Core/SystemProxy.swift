import Foundation
import Security
import Synchronization

@MainActor
final class SystemProxy {
    private let preferences = ProxyPreferences()
    private var authorization: AuthorizationRef?
    private var changing = false

    var has_pending_changes: Bool { preferences.has_pending_changes }

    func enable(_ ports: ProxyPorts, host: String, bypasses: [String]) async throws {
        changing = true
        defer { changing = false }
        let request = ProxyRequest(http: ports.http, socks: ports.socks, host: host, bypasses: bypasses)
        if use_helper { try await ProxyHelperClient.call() }
        try await preferences.enable(request, apply: apply)
    }

    func restore() async throws {
        changing = true
        defer { changing = false }
        try await preferences.restore(apply: apply)
    }

    func restore_on_quit() async throws {
        // Finish any outstanding proxy request before using its snapshot.
        let deadline = ContinuousClock.now + .seconds(2)
        while changing && ContinuousClock.now < deadline {
            try await Task.sleep(for: .milliseconds(50))
        }
        guard !changing else { throw ClashyError("A system proxy change is still in progress.") }
        if has_pending_changes { try await restore() }
    }

    private var use_helper: Bool {
        ProxyHelperInstaller.script_url != nil && ProxyHelperClient.is_compatible
    }

    // Select a writer for each operation. Installing or removing the helper
    // does not transfer ownership of the app's active proxy session.
    private func apply(_ changes: [String: ProxyChange]) async throws {
        if use_helper {
            try await ProxyHelperClient.call(payload: ProxyChange.encode(changes))
            return
        }
        if authorization == nil {
            let result = AuthorizationCreate(nil, nil, [], &authorization)
            guard result == errAuthorizationSuccess else {
                throw ClashyError("macOS declined authorization to change proxy settings (\(result)).")
            }
        }
        try ProxyChange.apply(changes, authorization: authorization)
    }

    func release_authorization() {
        if let authorization {
            AuthorizationFree(authorization, [])
            self.authorization = nil
        }
    }
}

enum ProxyHelperClient {
    static var is_installed: Bool {
        var metadata = stat()
        return lstat(ProxyHelperIdentity.executable.path, &metadata) == 0 && metadata.st_uid == 0
            && metadata.st_mode & S_IFMT == S_IFREG && metadata.st_mode & 0o022 == 0
    }

    static var is_compatible: Bool {
        guard is_installed, let data = try? Data(contentsOf: ProxyHelperIdentity.plist),
              let plist = try? PropertyListSerialization.propertyList(from: data, format: nil) as? [String: Any],
              let services = plist["MachServices"] as? [String: Bool] else { return false }
        return services[ProxyHelperIdentity.service_name] == true
    }

    // A connection lasts for a single write or status check.
    static func call(payload: Data? = nil) async throws {
        let requirement = try ProxyHelperIdentity.requirement(for: ProxyHelperIdentity.identifier)
        let channel = NSXPCConnection(machServiceName: ProxyHelperIdentity.service_name, options: .privileged)
        channel.setCodeSigningRequirement(requirement)
        channel.remoteObjectInterface = NSXPCInterface(with: ProxyHelperService.self)
        channel.resume()
        defer { channel.invalidate() }

        try await withCheckedThrowingContinuation { continuation in
            let reply = ProxyHelperReply(continuation)
            let remote = channel.remoteObjectProxyWithErrorHandler { error in
                // A lost reply cannot tell us whether a write reached disk.
                reply.finish(.failure(ProxyCommitError(message: "Couldn’t reach the proxy helper. \(error.localizedDescription)")))
            }
            guard let proxy = remote as? ProxyHelperService else {
                reply.finish(.failure(ClashyError("The proxy helper did not provide a connection.")))
                return
            }
            DispatchQueue.global().asyncAfter(deadline: .now() + .seconds(5)) {
                reply.finish(.failure(ProxyCommitError(message: "The proxy helper did not respond.")))
            }
            if let payload {
                proxy.apply(payload) { message, committed in
                    if let message {
                        if committed { reply.finish(.failure(ProxyCommitError(message: message))) }
                        else { reply.finish(.failure(ClashyError(message))) }
                    } else {
                        reply.finish(.success(()))
                    }
                }
            } else {
                proxy.check { message in
                    if let message { reply.finish(.failure(ClashyError(message))) }
                    else { reply.finish(.success(())) }
                }
            }
        }
    }
}

private final class ProxyHelperReply: Sendable {
    private let continuation: Mutex<CheckedContinuation<Void, any Error>?>

    init(_ continuation: CheckedContinuation<Void, any Error>) {
        self.continuation = Mutex(continuation)
    }

    func finish(_ result: Result<Void, any Error>) {
        let pending = continuation.withLock { current in
            let pending = current
            current = nil
            return pending
        }
        pending?.resume(with: result)
    }
}
