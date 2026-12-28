# TUN mode

Use TUN to route traffic from apps that ignore the system proxy, such as
games that send UDP packets. TUN is a virtual network interface. Clashy
sets up routes that tell the operating system which IP packets to send
through this interface to the Clash core.

**TUN On** tells you the tunnel is active. The core's routing mode still
decides what happens next. **Rule** follows your rules, **Global** uses
the global selection, and **Direct** connects directly. Turning on TUN
alone doesn't guarantee that traffic goes through a remote proxy.

## TUN and System Proxy

The two switches are independent. You can use either, both or neither.

- Use **System Proxy** for apps that honor the operating system's proxy
  settings. A browser can pass a hostname to the core for domain rules.
- Use **TUN** to cover apps that open their own connections. It works
  even with the local HTTP, SOCKS and mixed listeners turned off.
- Turn on **both** to let a browser keep using the local proxy while
  TUN handles a game's UDP packets.

## Turn on TUN

1. [Choose a core and add a subscription](../README.md#getting-started).
   The bundled Mihomo core supports TUN on all three platforms.
2. In **Overview**, click **Start Clash**.
3. Turn on **TUN** next to **System Proxy**. Approve the helper
   installation or update if prompted.
4. Wait for **TUN On**. To check it, turn off System Proxy, open a new
   connection in an app with no proxy configured, and look for its
   destination in **Connections** or **Logs**.

Use the same switch to turn TUN off. You can also toggle it from the
toolbar, the macOS menu bar or the system tray where available.
On macOS and Linux, turning on TUN restarts the core. Changing tunnel
settings can also restart it and interrupt existing connections.

### Helper and startup settings

Open **Settings → TUN** to choose **Enable TUN when the Clash core starts**.
This preference defaults to off. It applies when you start the core manually
and when Clashy resumes it at launch. On Linux, click **Save**.

The TUN switch in **Overview** affects only the current session. It keeps
its state across subscription changes and refreshes. A subscription's
`tun.enable` cannot turn TUN on by itself.

TUN requires a privileged helper to manage the interface and routes.
Only the helper needs administrator privileges. Clashy and the core run
under your account. Turn TUN off before updating or removing the helper.
You can use System Proxy without it. See [How Clashy implements TUN][impl]
for details on what each helper does.

On Windows and Linux, install, update or remove the helper in
**Settings → TUN**. On macOS, click **Open System Proxy Settings** in
the TUN tab to manage the shared helper. Remove the helper before
uninstalling Clashy or deleting a portable copy.

- **macOS** requires a signed Clashy build that includes the helper.
  Move the app to **Applications**.
- **Windows** requires the bundled core or another core that supports
  Clashy TUN protocol 2. Stock Mihomo works for ordinary proxy use only.
  If you move a portable copy of Clashy, choose **Update Helper** from
  its new location.
- **Linux** needs `/dev/net/tun`, the system D-Bus and, for installation,
  `pkexec` with a graphical polkit authentication agent.

## Configure the tunnel

Open **Clash → TUN** and click **Apply** after editing. These settings
apply across subscriptions, after all YAML and JavaScript overwrites.
Choose **From configuration** or clear a text field to inherit the result
of those overwrites.

- **Stack** selects how the core handles network packets. The bundled
  core defaults to **Mips**, Mihomo's own stack. **System** uses the
  operating system's stack. **gVisor** handles packets in user space.
  **Mixed** uses System for TCP and gVisor for UDP.
- **MTU** is the maximum packet size in bytes. Leave it blank unless you
  need a specific value. For example, if an overwrite sets `1450` and you
  enter `1500`, the core uses `1500`. Clear the field to restore `1450`.
- **Auto-route** installs routes that send traffic into TUN. Leave it on
  unless you manage routes yourself. With it off, the tunnel can be active
  without receiving your app's traffic.
- **Auto-detect interface** lets the core choose its outbound interface,
  such as Wi-Fi or Ethernet. This helps keep its own connections from
  looping back into TUN.
- **Strict route** applies with Auto-route on Windows and Linux. Windows
  can restrict DNS traffic on other interfaces. Linux can block an IP
  family the tunnel doesn't support.
- **Route exclusions** keep selected destination networks out of the
  routes Clashy installs.

See [Mihomo's TUN settings][tun] for the corresponding YAML keys. Clashy
supports static route exclusions. On macOS and Linux, use CIDRs instead
of route address sets. The Linux helper also rejects `auto-redirect`
and interface, user ID and port filters.

On Linux, set `tun.gso` to `true` in the configuration or a YAML overwrite
to enable packet batching with the bundled core. Leave it off with stock
Mihomo, which expects plain IP packets on the inherited TUN descriptor.

### Keep a local network outside TUN

Enter IP ranges in CIDR notation under **Route exclusions**. For a
printer at `192.168.1.42`, use `192.168.1.42/32` for just the printer or
`192.168.1.0/24` for its entire subnet. IPv6 works too, for example
`fd12:3456:789a::/64`. Enter one range per row on macOS, one per line on
Windows, or separate them with semicolons on Linux. Click **Apply**.

A nonempty list **replaces** the static exclusions from your configuration.
Clear the list to inherit them again. To add an exclusion for just one
subscription, leave the field empty and assign this
[YAML overlay](usage.md#configuration-overwrites) to that subscription.

```yaml
append:
  /tun/route-exclude-address:
    - 192.168.1.42/32
```

An exclusion leaves [System Proxy](usage.md#system-proxy) unchanged. If
your browser still sends requests for the printer to the proxy, add its
address to the proxy bypass list too. Conversely, TUN can still capture
connections that bypass System Proxy.

## DNS

If the subscription and overwrites omit DNS settings, Clashy keeps the
system resolver and disables general DNS interception. DNS packets can
still travel through TUN. When an app resolves a name itself, the core
may see only an IP address and miss a domain rule.

Two settings control DNS in the configuration.

- `tun.dns-mode` controls whether the system uses the tunnel for DNS.
  On Linux, registering DNS servers requires `systemd-resolved`.
- `tun.dns-hijack` selects DNS requests to redirect to Mihomo's resolver.

Clashy respects explicit values even if `dns.enable` is false. Intercepted
lookups may then fail.

To keep system DNS and turn off general interception even when a
subscription requests it, use this YAML overlay.

```yaml
merge:
  tun:
    dns-mode: disabled
    dns-hijack: []
```

## Troubleshooting

**If TUN fails, apps that relied on it may connect directly.** Clashy
reports the failure and tries to keep the core and System Proxy working,
restarting the core if needed. Check **Logs** and turn TUN on again to
retry. The startup preference stays unchanged.

- **Incompatible core.** In **Clash**, choose **Use Bundled** if available
  or select a compatible executable. Restart the core to use it.
- **TUN On but no traffic.** Check **Auto-route** and **Route exclusions**.
  Open a new connection to a destination outside the excluded ranges.
- **Apply failed.** Clashy tries to restore the last working configuration.
  Check the TUN switch before resuming traffic.
- **Process rules miss on macOS 27.** [Mihomo issue #3355][process]
  affects process lookup and can also occur with TUN off.

[impl]: tun-implementation.md
[tun]: https://wiki.metacubex.one/en/config/inbound/tun/
[process]: https://github.com/MetaCubeX/mihomo/issues/3355
