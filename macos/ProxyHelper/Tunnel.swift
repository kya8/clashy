import Foundation
import Synchronization
import SystemConfiguration

private struct Prefix: Hashable {
    let address: UInt128
    let width: Int
    let bits: Int

    var family: Int32 { width == 32 ? AF_INET : AF_INET6 }
    var mask: UInt128 { UInt128.max << (width - bits) }
    var network: Prefix { Prefix(address & mask, width, bits) }

    init(_ text: String) throws {
        let parts = text.split(separator: "/", omittingEmptySubsequences: false)
        let width = text.contains(":") ? 128 : 32
        var buffer = [UInt8](repeating: 0, count: width / 8)
        guard parts.count == 2, !text.utf8.contains(0), let bits = Int(parts[1]),
              (0...width).contains(bits), inet_pton(width == 32 ? AF_INET : AF_INET6, String(parts[0]), &buffer) == 1 else {
            throw ClashyError("The tunnel contains an invalid IP prefix.")
        }
        self.init(buffer.reduce(0) { ($0 << 8) | UInt128($1) }, width, bits)
    }

    init(_ address: UInt128, _ width: Int, _ bits: Int) {
        self.address = address
        self.width = width
        self.bits = bits
    }

    func bytes(_ value: UInt128) -> [UInt8] {
        withUnsafeBytes(of: value.bigEndian) { Array($0.suffix(width / 8)) }
    }

    func dns_server() throws -> String {
        let next = address &+ 1
        var text = [CChar](repeating: 0, count: Int(INET6_ADDRSTRLEN))
        guard next & mask == address & mask, inet_ntop(family, bytes(next), &text, socklen_t(text.count)) != nil else {
            throw ClashyError("The tunnel address has no usable DNS neighbor.")
        }
        return text.withUnsafeBufferPointer { String(cString: $0.baseAddress!) }
    }

    // Each pair of CIDRs is disjoint or one contains the other. Only split
    // when the current prefix contains a smaller excluded network.
    func subtract(_ excluded: Prefix, into result: inout [Prefix]) {
        guard width == excluded.width, (address ^ excluded.address) & mask & excluded.mask == 0 else {
            result.append(self)
            return
        }
        guard bits < excluded.bits else { return }
        Prefix(address, width, bits + 1).subtract(excluded, into: &result)
        Prefix(address | 1 << (width - bits - 1), width, bits + 1).subtract(excluded, into: &result)
    }
}

private struct Plan {
    let mtu: UInt16
    let addresses: [Prefix]
    let routes: [Prefix]
    let dns: [String]

    init(_ data: Data) throws {
        guard data.count <= 64 * 1024 else { throw ClashyError("The tunnel request is too large.") }
        let request = try JSONDecoder().decode(TunnelNetwork.self, from: data)
        guard (1...16).contains(request.addresses.count), request.routes.count + request.exclusions.count <= 1024 else {
            throw ClashyError("The tunnel has too many addresses or routes.")
        }
        let addresses = try request.addresses.map(Prefix.init)
        guard request.mtu >= (addresses.contains { $0.width == 128 } ? 1280 : 1) else {
            throw ClashyError("The tunnel MTU is too small for its IP addresses.")
        }
        for address in addresses {
            let first = address.address >> (address.width - 8)
            guard address.bits > 0, address.address > 1,
                  address.width == 32 ? (first != 0 && first != 127 && first < 224) : first != 255 else {
                throw ClashyError("The tunnel requires unicast interface addresses.")
            }
        }
        self.addresses = addresses
        mtu = request.mtu
        let includes = try request.routes.map(Prefix.init)
        let excludes = try request.exclusions.map(Prefix.init)
        var ranges = [Prefix]()
        var servers = [String]()
        for width in [32, 128] {
            let local = addresses.filter { $0.width == width }
            guard let primary = local.first else { continue }
            if request.register_dns { servers.append(try primary.dns_server()) }
            guard request.auto_route else { continue }
            let requested = includes.filter { $0.width == width }
            if requested.isEmpty {
                // Darwin uses split routes to preserve the physical default.
                for bits in 1...8 { ranges.append(Prefix(1 << (width - bits), width, bits)) }
            } else {
                // SIOCAIFADDR_IN6 already installs the connected subnet.
                // The point-to-point IPv4 alias only has its host route.
                if width == 32 { ranges += local.filter { $0.bits < width }.map(\.network) }
                for range in requested {
                    if range.bits == 0 {
                        ranges += [Prefix(0, width, 1), Prefix(1 << (width - 1), width, 1)]
                    } else {
                        ranges.append(range.network)
                    }
                }
            }
        }
        for excluded in excludes {
            var remaining = [Prefix]()
            for range in ranges { range.subtract(excluded, into: &remaining) }
            guard remaining.count <= 4096 else { throw ClashyError("The tunnel exclusions require too many routes.") }
            ranges = remaining
        }
        let connected = Set(addresses.filter { $0.width == 128 }.map(\.network))
        routes = Array(Set(ranges).subtracting(connected))
        dns = servers
    }
}

// A Tunnel is accessed only while the owning XPC peer holds its session lock.
final class Tunnel {
    let name: String
    private let index: UInt32
    let handle: FileHandle
    private var plan: Plan?
    private var dns_store: SCDynamicStore?
    private var events: DispatchSourceRead?

    init() throws {
        var buffer = [CChar](repeating: 0, count: Int(IFNAMSIZ))
        let fd = open_tunnel(&buffer)
        guard fd >= 0 else { throw POSIXError(POSIXErrorCode(rawValue: errno) ?? .EIO) }
        handle = FileHandle(fileDescriptor: fd, closeOnDealloc: true)
        name = buffer.withUnsafeBufferPointer { String(cString: $0.baseAddress!) }
        index = if_nametoindex(name)
        guard index > 0, name.hasPrefix("utun") else { throw ClashyError("macOS did not allocate a tunnel.") }
    }

    private func check(_ result: Int32, _ operation: String) throws {
        if result != 0 { throw ClashyError("Couldn’t \(operation). \(String(cString: strerror(result)))") }
    }

    func prepare(_ payload: Data) throws {
        guard plan == nil else { throw ClashyError("This tunnel is already configured.") }
        let proposed = try Plan(payload)
        let fd = socket(AF_INET, SOCK_DGRAM, 0)
        guard fd >= 0 else { throw ClashyError("Couldn’t open the interface control socket.") }
        defer { close(fd) }
        try check(set_tunnel_mtu(fd, name, Int32(proposed.mtu)), "apply the tunnel MTU")
        for address in proposed.addresses {
            let bytes = address.bytes(address.address)
            let mask = address.bytes(address.mask)
            if address.width == 32 {
                try check(set_tunnel_ipv4(fd, name, bytes, mask), "assign the IPv4 tunnel address")
            } else {
                let fd6 = socket(AF_INET6, SOCK_DGRAM, 0)
                guard fd6 >= 0 else { throw ClashyError("Couldn’t open the IPv6 control socket.") }
                defer { close(fd6) }
                try check(set_tunnel_ipv6(fd6, name, bytes, mask), "assign the IPv6 tunnel address")
            }
        }
        plan = proposed
    }

    func activate(on_loss: @escaping @Sendable () -> Void) throws {
        guard let plan, events == nil else { throw ClashyError("The tunnel isn’t ready for activation.") }
        // Only the core may retain the utun socket once it acknowledges it.
        try handle.close()
        guard if_nametoindex(name) == index else { throw ClashyError("The core released the tunnel.") }
        let fd = socket(PF_ROUTE, SOCK_RAW, 0)
        guard fd >= 0 else { throw ClashyError("Couldn’t open the routing socket.") }
        let monitor = DispatchSource.makeReadSource(fileDescriptor: fd)
        let notified = Mutex(false)
        monitor.setCancelHandler { close(fd) }
        monitor.setEventHandler { [index] in
            var event: Int32
            repeat { event = tunnel_event(fd, index) } while event > 0
            if event < 0 {
                let first = notified.withLock { value in
                    defer { value = true }
                    return !value
                }
                if first { on_loss() }
            }
        }
        events = monitor
        monitor.resume()
        for (sequence, range) in plan.routes.enumerated() {
            try check(add_tunnel_route(fd, index, name, range.family, range.bytes(range.address),
                                       range.bytes(range.mask), Int32(sequence + 1)), "install a tunnel route")
        }
        if !plan.dns.isEmpty {
            let key = "State:/Network/Service/io.kya8.clashy.\(UUID().uuidString)/DNS" as CFString
            let resolver = ["ServerAddresses": plan.dns, "SupplementalMatchDomains": [""],
                            "SupplementalMatchOrders": [1]] as CFDictionary
            guard let store = SCDynamicStoreCreate(nil, "Clashy TUN" as CFString, nil, nil),
                  SCDynamicStoreAddTemporaryValue(store, key, resolver) else {
                throw ClashyError("macOS couldn’t register the tunnel’s DNS servers.")
            }
            dns_store = store
        }
        guard if_nametoindex(name) == index else { throw ClashyError("The tunnel closed during activation.") }
    }

    deinit {
        events?.cancel()
        // The temporary resolver belongs to this store session. Interface
        // routes disappear with the last utun handle, even on an abrupt exit.
    }
}
