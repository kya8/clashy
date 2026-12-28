import Foundation

enum TunPhase: String {
    case off = "Off", starting = "Starting", on = "On", stopping = "Stopping"
}

struct CoreTunnel: Decodable {
    let enable: Bool
    let descriptor: Int32
    let stack: String?
    let mtu: UInt16?
    let auto_route: Bool
    let auto_detect_interface: Bool?
    let ipv4: [String]?
    let ipv6: [String]?
    let dns_mode: String?
    let routes, routes4, routes6: [String]?
    let exclusions, exclusions4, exclusions6: [String]?
    let route_sets, exclusion_sets: [String]?

    enum CodingKeys: String, CodingKey {
        case enable, mtu, stack
        case descriptor = "file-descriptor", auto_route = "auto-route"
        case auto_detect_interface = "auto-detect-interface"
        case ipv4 = "inet4-address", ipv6 = "inet6-address", dns_mode = "dns-mode"
        case routes = "route-address", routes4 = "inet4-route-address", routes6 = "inet6-route-address"
        case exclusions = "route-exclude-address", exclusions4 = "inet4-route-exclude-address"
        case exclusions6 = "inet6-route-exclude-address"
        case route_sets = "route-address-set", exclusion_sets = "route-exclude-address-set"
    }

    func network(_ overrides: CoreOverrides) throws -> TunnelNetwork {
        let addresses = (ipv4 ?? []) + (ipv6 ?? [])
        guard !addresses.isEmpty, ["", "native", "hijack", "disabled"].contains(dns_mode ?? "") else {
            throw ClashyError("The core returned incompatible TUN address or DNS settings.")
        }
        if auto_route && (route_sets?.isEmpty == false || exclusion_sets?.isEmpty == false) {
            throw ClashyError("macOS TUN supports static CIDRs. Replace route address sets with IP ranges.")
        }
        let effective_mtu = mtu.flatMap { $0 > 0 ? $0 : nil } ?? 9000
        guard overrides.tun_stack.map({ $0 == stack?.lowercased() }) != false,
              overrides.tun_mtu.map({ $0 == effective_mtu }) != false,
              overrides.tun_auto_route.map({ $0 == auto_route }) != false,
              overrides.tun_auto_detect_interface.map({ $0 == auto_detect_interface }) != false else {
            throw ClashyError("The core didn’t apply the selected TUN overrides. Check the core and your Clash settings.")
        }
        let configured = (exclusions ?? []) + (exclusions4 ?? []) + (exclusions6 ?? [])
        // Routing lives in the helper. Native exclusions must take precedence
        // even if an external core omits those fields from its API response.
        return TunnelNetwork(addresses: addresses, mtu: effective_mtu,
                             auto_route: auto_route,
                             routes: (routes ?? []) + (routes4 ?? []) + (routes6 ?? []),
                             exclusions: overrides.tun_exclusions ?? configured,
                             register_dns: dns_mode == "native" || dns_mode == "hijack")
    }
}

@MainActor
final class TunSession {
    nonisolated static let descriptor: Int32 = 3
    let id = UUID()
    private let channel: NSXPCConnection
    private var name: String?
    private var index: UInt32 = 0
    private var closing = false
    private(set) var lost = false
    private(set) var network: TunnelNetwork?
    private var overrides = CoreOverrides()

    init(on_loss: @escaping @MainActor (UUID) async -> Void) throws {
        guard ProxyHelperInstaller.script_url != nil else {
            throw ClashyError("TUN needs the signed Clashy build with its privileged helper.")
        }
        guard let installed = ProxyHelperInstallation.current, installed.is_compatible, installed.supports_tun else {
            throw ClashyError("Install or update the privileged helper in Settings → System Proxy, then turn on TUN.")
        }
        let requirement = try ProxyHelperIdentity.requirement(for: ProxyHelperIdentity.identifier)
        channel = NSXPCConnection(machServiceName: ProxyHelperIdentity.service_name, options: .privileged)
        channel.setCodeSigningRequirement(requirement)
        channel.remoteObjectInterface = NSXPCInterface(with: ProxyHelperService.self)
        let disconnect: @Sendable () -> Void = { [weak self] in
            Task { @MainActor in
                guard let self, !self.closing, !self.lost else { return }
                self.lost = true
                self.channel.invalidate()
                await on_loss(self.id)
            }
        }
        channel.invalidationHandler = disconnect
        channel.interruptionHandler = disconnect
        channel.resume()
    }

    private func call<T: Sendable>(_ request: (ProxyHelperService, ProxyHelperReply<T>) -> Void) async throws -> T {
        guard !lost else { throw ClashyError("The TUN helper disconnected.") }
        return try await withCheckedThrowingContinuation { continuation in
            let reply = ProxyHelperReply(continuation)
            let remote = channel.remoteObjectProxyWithErrorHandler { error in
                reply.finish(.failure(ClashyError("The TUN helper disconnected. \(error.localizedDescription)")))
            }
            guard let service = remote as? ProxyHelperService else {
                reply.finish(.failure(ClashyError("The TUN helper is unavailable.")))
                return
            }
            DispatchQueue.global().asyncAfter(deadline: .now() + .seconds(8)) {
                reply.finish(.failure(ClashyError("The TUN helper did not respond.")))
            }
            request(service, reply)
        }
    }

    func reserve() async throws -> FileHandle {
        let (handle, device): (FileHandle, String) = try await call { service, reply in
            service.reserveTunnel { handle, device, error in
                guard let handle, let device else {
                    reply.finish(.failure(ClashyError(error ?? "The helper didn’t return a tunnel.")))
                    return
                }
                reply.finish(.success((handle, device)))
            }
        }
        name = device
        index = if_nametoindex(device)
        guard index > 0, fcntl(handle.fileDescriptor, F_SETFD, FD_CLOEXEC) == 0 else {
            try? handle.close()
            throw ClashyError("Couldn’t receive the TUN interface.")
        }
        return handle
    }

    func activate(_ api: CoreAPI, overrides: CoreOverrides) async throws {
        let network = try await api.tunnel_network(enabled: false, overrides: overrides)
        let payload = try JSONEncoder().encode(network)
        let _: Void = try await call { service, reply in
            service.prepareTunnel(payload) { error in
                if let error { reply.finish(.failure(ClashyError(error))) }
                else { reply.finish(.success(())) }
            }
        }
        try Task.checkCancellation()
        try await api.set_tun(true)
        guard try await api.tunnel_network(enabled: true, overrides: overrides) == network else {
            throw ClashyError("The TUN addresses or routes changed during activation.")
        }
        let _: Void = try await call { service, reply in
            service.activateTunnel { error in
                if let error { reply.finish(.failure(ClashyError(error))) }
                else { reply.finish(.success(())) }
            }
        }
        guard !lost, let name, if_nametoindex(name) == index else { throw ClashyError("The tunnel closed during startup.") }
        self.network = network
        self.overrides = overrides
    }

    func verify(_ api: CoreAPI) async throws {
        guard try await api.tunnel_network(enabled: true, overrides: overrides) == network, !lost,
              let name, if_nametoindex(name) == index else {
            throw ClashyError("The active tunnel changed. Clashy needs a fresh tunnel.")
        }
    }

    // Disarm monitoring before an intentional close. Dropping a utun generates
    // multiple route deletions, indistinguishable from a real failure otherwise.
    func end() async throws {
        guard !closing else { return }
        closing = true
        defer { channel.invalidate() }
        if !lost {
            let _: Void = try await call { service, reply in
                service.endTunnel { reply.finish(.success(())) }
            }
        }
    }

    func verify_closed() async throws {
        if let name, index > 0 {
            let deadline = ContinuousClock.now + .seconds(1)
            while if_nametoindex(name) == index && ContinuousClock.now < deadline {
                try await Task.sleep(for: .milliseconds(25))
            }
            guard if_nametoindex(name) != index else {
                throw ClashyError("macOS still reports the \(name) tunnel. Check network settings before retrying.")
            }
        }
    }
}
