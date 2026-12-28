# How Clashy implements TUN

For setup, routing examples and DNS settings, see [TUN mode](tun.md).
This guide describes who owns the tunnel and how packets reach Mihomo.

Clashy launches the core as the desktop user. A privileged helper owns
network configuration. It receives a bounded set of interface settings
and never runs the selected core or interprets the subscription. Once
the tunnel is active, packets travel directly between the OS and the core.

| Platform | Helper connection | What the core receives |
| --- | --- | --- |
| Windows | Two local named pipes | Shared packet rings and two events |
| Linux | System D-Bus and a socket pair | A TUN file descriptor |
| macOS | XPC with the proxy helper | A `utun` socket descriptor |

## Session lifecycle

The [configuration compiler][config] applies the subscription overwrites
and then the native TUN overrides. It clears supplied descriptors, forces
`tun.enable` off and removes extra TUN listeners. The app alone decides
when to create a session. The startup preference and the live switch are
independent of each other and of System Proxy.

Activation separates **preparing the interface** from **committing the
routes**. The core needs a working interface to start its listener.
Installing capture routes before that listener is ready could send traffic
into an unread tunnel. Clashy checks the running core before asking the
helper to commit routes and system DNS settings.

On reload, `same_tun` compares the compiled `tun` mapping, `ipv6` and
`dns.fake-ip-range`. The latter two can change interface addresses. A
healthy session can survive unrelated edits. A change to these inputs
requires fresh setup.

If activation fails or an active session is lost, Clashy reports the
failure and tries to restore ordinary proxy service. It can restart the
core with the last accepted configuration. Recovery leaves the startup
preference alone. **Traffic may go direct after a failure.**

## Windows

### Why share memory?

On Unix, passing an open descriptor gives the core a packet reader and
writer. Wintun's [public session handle][api] is a pointer to state in
the process that called `WintunStartSession`. Duplicating a device handle
would leave the packet buffers and session state in the service.

Clashy uses Wintun's public API to create the adapter. For the managed
session, the service allocates shared memory and registers it directly
with the [Wintun driver][driver]. The core maps the same pages. This
removes the service's per-packet copies and named-pipe relay.

```text
 Clashy ─────── control pipe ───────┐
                                    ├── ClashyTun service ── device handle
 Mihomo ─────── session pipe ───────┘
    │
    ├── reads  ◀── send ring    ◀── Wintun ◀── Windows IP stack
    └── writes ──▶ receive ring ──▶ Wintun ──▶ Windows IP stack
```

### Installation and trust

Clashy elevates [`Tun\ClashyTun.exe`][installer] through UAC for helper
management. The installer copies its own image to
`%ProgramFiles%\Clashy\ClashyTunService.exe` and registers `ClashyTun`
as an on-demand LocalSystem service. It checks the directory's ownership
and permissions, rejects reparse points and removes the directory on
uninstall only if empty. It refuses to manage an existing service whose
executable path differs. If an earlier build installed the service
directly under Program Files, remove it with that build first.

The service records the installing app's user SID and executable path.
The user can query and start the service. The [service][service] checks
the control pipe client's SID and path, then verifies that the supplied
core PID belongs to a live, same-user child of that client. It holds the
process handle while setting up the session. Both clients check the pipe
server PID against the Service Control Manager. The service does not
verify the selected core's signature.

### Protocol 2

[`Core::TunSession`][windows] controls activation without restarting
Mihomo. `CLASHY_TUN=1` selects managed mode in the patched core. The
protocol version comes separately from `GET /version`, which must report
`"clashy-tun": 2`. Without the environment flag the patched core uses
the ordinary Wintun session API. Neither pipe carries IP packets.

1. Clashy starts the service and writes the core PID as a little-endian
   32-bit integer to `\\.\pipe\Clashy.Tun.2`. After authorization the
   service opens a second pipe with `.<pid>` appended and replies with
   byte `1` on the control pipe.
2. Clashy enables TUN via `PATCH /configs`. The core connects to the
   [session pipe][pipe]. The service checks its PID against the pinned
   child. The core sends a little-endian 16-bit length followed by JSON
   containing the device name, MTU, addresses, routes, exclusions, DNS
   mode and routing flags.
3. The service validates the request, creates a fresh adapter, registers
   the rings and prepares the addresses and MTU. It uses `DuplicateHandle`
   to give the child two auto-reset events, first send, then receive.
   After the core acknowledges them with byte `1`, the service duplicates
   the section handle. This avoids handing off a large mapping if the
   core timed out during setup. Each handle value on the pipe is a
   little-endian 64-bit integer valid in the child. The device handle
   stays in the service.
4. The core maps the section and starts its stack. Clashy reads back
   `tun.enable` and the actual stack from `GET /configs`. It writes
   byte `3` for System or Mixed and `2` otherwise on the control pipe.
   The service applies DNS, routes and firewall policy, then replies
   with byte `2`. Both pipes stay open to detect disconnection.

System and Mixed forward TCP through a local listener. Command `3`
requests a Windows Filtering Platform (WFP) permit for inbound TCP
scoped to the core's executable path and this interface. The service
derives that path from the child process. The permit applies even when
strict routing is off. With both auto-route and strict routing enabled,
the service also installs sing-tun's strict filters. When the effective
DNS mode is `hijack`, these can block DNS on port 53 outside the tunnel.
The filters belong to a dynamic WFP session.

### Packet layout and lifetime

The service resolves the adapter's device path from its Wintun GUID.
[`rings_windows.go`][rings] maps one unnamed section and registers both
rings with the driver via `TUN_IOCTL_REGISTER_RINGS`. The driver receives
addresses in the service's view. The core can map the section elsewhere
because ring positions are byte offsets.

Each ring has three atomic 32-bit fields (`head`, `tail`, `alertable`),
8 MiB of capacity and 64 KiB of trailing space. The extra space keeps
a packet contiguous when it crosses the logical end.
A record holds a 32-bit length and up to 65,535 payload bytes, rounded
up to a four-byte boundary. Ring names follow the driver's perspective.

- **Send** carries packets from Windows to Mihomo. The core waits on
  the send event when empty. `ReadPacket` lends the caller a slice of
  the mapped bytes. Exactly one packet can be borrowed at a time. The
  caller must release it once and discard the slice. Release advances
  the head so the driver can reuse that storage.
- **Receive** carries packets from Mihomo to Windows. The core serializes
  writers, copies all segments into the record, then publishes the tail.
  It signals the receive event if the driver is waiting. A full ring
  drops the packet immediately.

[`shared_windows.go`][shared] checks offsets, alignment and packet lengths
before exposing data. An invalid ring or a driver disconnect closes the
session pipe. During shutdown the core wakes any blocked reader, waits
for the outstanding borrow, then takes the writer lock before unmapping.
This order matters because System and Mixed can write while holding a
borrowed packet.

Loss of either pipe ends the service session. Closing the device
unregisters the rings before the service unmaps its view. Closing the
adapter and WFP session releases the associated network state. Clashy
monitors the control pipe with a pending overlapped read. The service
exits after a minute without a new client.

## Linux

The [D-Bus helper][linux-helper] checks the caller's UID and binds one
session to the caller's unique bus name. `Prepare` requires helper
protocol 2. D-Bus returns a monitor socket. The helper sends the actual
`/dev/net/tun` descriptor over that socket with `SCM_RIGHTS`, so the
system bus never needs access to the device. The helper retains a raw
nonblocking descriptor to keep the device alive without registering it
with Go's event loop.

The [Linux client][linux] reads the effective TUN settings from the
running core, then relaunches it with TUN enabled on descriptor 3.
Before `Commit`, it checks the controller and the interface recorded
in `/proc/<pid>/fdinfo/3`. The [network helper][network] installs peer
routes and, with auto-route enabled, a dedicated routing table and policy
rules. It journals the rules for crash recovery because they can outlive
the link. It also handles per-link DNS through `systemd-resolved`. The
live core sees `dns-mode: disabled` to avoid duplicate registration.
The separate `dns-hijack` setting still applies.

The helper tears down the session if the app loses its bus name, the
link disappears or a committed link goes down. Clashy watches the
monitor socket for the end of the session, including helper failure.

### Optional segmentation and receive offload

Ordinary descriptors carry plain IP packets. With `tun.gso: true`, Clashy
requires `"clashy-tun-gso": true` from the core's `/version` endpoint.
The helper creates the device with `IFF_VNET_HDR`, adding a virtio header
to each record. Both sides must agree on this framing before routing.

The [Linux patch][linux-patch] checks the inherited descriptor's flags
and header size, enables segmentation offload (GSO) and initializes
the core's batching buffers. Generic receive offload (GRO) can merge
packets on writes. If the GRO probe fails, the core disables merging.
The gVisor endpoint discards virtio headers, so the kernel must split
UDP datagrams before delivering them to that stack.

## macOS

The signed app reserves a fresh `utun` socket over XPC with the existing
[proxy helper][mac-helper]. An unprivileged [supervisor][launcher] maps
the socket from stdin to descriptor 3 in the new core and watches the
app and child with `kqueue`. If the app exits, it terminates the child
so the tunnel cannot outlive the app.

The [session][mac-session] starts with TUN disabled. Clashy reads the
core's effective network settings, asks the helper to prepare the link,
enables TUN and checks the settings again. The [helper][mac-network]
closes its copy of the socket before installing interface routes and
temporary DNS state. It monitors routing events for interface loss.
The core owns the remaining socket and uses sing-tun's normal receive
batching. Closing the last descriptor removes the interface and routes.

## Updating the bundled core

The [build script][build] stages a copy of the pinned sing-tun module
and applies the platform patch. A separate Go module file selects that
copy. A Go overlay adds the matching capability to Mihomo's `/version`.
The submodule and Go cache stay unchanged. Both Windows binaries use the
same [Windows patch][windows-patch]. macOS uses upstream Mihomo directly.

The Windows transport depends on the **Wintun 0.14.1 driver ABI**.
When upgrading, check the registration request, structure alignment,
ring padding, event semantics and disconnect markers against the driver.
Exercise wraparound and shutdown with a reader blocked or a packet on
loan. Verify that stopping either process removes routes and filters.
On Linux, check both packet formats and segmented UDP on all four stacks.

[config]: ../clashy/configuration.cpp
[api]: https://github.com/WireGuard/wintun/blob/0.14.1/api/wintun.h#L148
[driver]: https://github.com/WireGuard/wintun/blob/0.14.1/driver/wintun.c
[installer]: ../windows/tun/helper/install_windows.go
[service]: ../windows/tun/helper/service_windows.go
[windows]: ../windows/Core.cpp
[pipe]: ../windows/tun/pipe_windows.go
[rings]: ../windows/tun/rings_windows.go
[shared]: ../windows/tun/shared_windows.go
[linux-helper]: ../linux/helper/main.go
[linux]: ../linux/src/core.cpp
[network]: ../linux/helper/network.go
[linux-patch]: ../linux/packaging/sing-tun.patch
[mac-helper]: ../macos/ProxyHelper/ProxyHelperMain.swift
[launcher]: ../macos/Support/ClashyShared/CoreLauncher.hpp
[mac-session]: ../macos/Clashy/Core/TunSession.swift
[mac-network]: ../macos/ProxyHelper/Tunnel.swift
[build]: ../scripts/prepare-mihomo.py
[windows-patch]: ../windows/tun/sing-tun.patch
