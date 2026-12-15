# clashy

A native SwiftUI desktop client for Mihomo on macOS 27 and later. Bring a Mihomo executable and a subscription that serves a YAML configuration.

For build and packaging instructions, see [Development](doc/development.md).

## Getting started

1. In Overview, choose the Mihomo executable for your Mac.
2. In Subscriptions, add your subscription URL. The first download becomes active.
3. Start Mihomo from Overview. Use the **Proxy Off** toolbar button to route
   apps that honor macOS proxy settings. It turns green and reads **Proxy On**
   when enabled. macOS may ask you to authorize the change.

While Mihomo runs, the toolbar shows its current routing mode. Select **Rule**,
**Global**, or **Direct** to apply and save an override. To use the
subscription’s mode again, choose **Mihomo → Routing mode → From
configuration** and click **Apply**.

Keep the app in a stable location, such as Applications, if you use Launch at Login.

In **Proxies**, switch between lines and cards with the layout picker. Drag the divider to resize the two columns. Each group shows its current target. Select a manual group to change its target.

**Rules** loads the active list when you open it and displays 200 rules per page. Search checks the entire list by type, value, or policy and preserves the original evaluation order. To jump to a page, enter its number and press Return.

**Connections** shows live sessions and lets you close them. **Logs** shows the newest messages at the bottom. Turn off **Follow** to read earlier messages while new ones arrive. **Settings** covers launch at login, appearance, menu bar and Dock behavior, system proxy bypasses, and configuration overwrites.

Enable **Close to menu bar** in **Settings → General** to keep Clashy and Mihomo running after closing the window. Left-click the menu bar icon to bring up the main window. Right-click or Control-click it to open the menu, where you can change settings, control Mihomo and the system proxy, or quit Clashy.

The menu bar icon has hollow nodes when Mihomo is stopped and filled nodes when it is running. A checkmark means Clashy has enabled the system proxy. An exclamation mark means the core is down and Clashy still needs to restore the proxy settings.

## Optional privileged proxy helper

If your Clashy build includes the optional helper, you can install it once to change the system proxy without repeated authentication prompts.

Move the packaged app to Applications before setup. Open **Settings → System Proxy → Helper Setup**, copy the install command, and run it in Terminal from the account that will use Clashy. Authenticate with an administrator account. Then click **Check Status** and look for **Helper ready**. This installs an on-demand system daemon for that Clashy user. Proxy toggles, bypass changes, and restoration on quit use the helper once it is installed.

If you installed an earlier helper, upgrade it before turning off **Restore
system proxy on quit**. To upgrade or remove the helper, quit Clashy and run
the corresponding command from **Helper Setup**. Removing the helper restores
its saved proxy settings before unregistering it.

## Configuration

By default, Clashy restores your previous macOS proxy settings on quit.
To leave them unchanged, turn off **Restore system proxy on quit** in
**Settings → System Proxy**. Mihomo still stops, so apps using the proxy may
lose connectivity until it starts again. The next launch follows your startup
settings. Stopping Mihomo manually still restores the proxy, and interruptions
still trigger recovery.

In **Settings → System Proxy**, edit the bypass list for macOS. The defaults
cover localhost, local IPv4 ranges, `*.local`, and `*.ts.net`. You can enter
hosts, wildcard domains, individual IP addresses, and IPv4 CIDR ranges.
Changes apply immediately while Clashy manages the system proxy. Restoring
the proxy settings also restores the previous macOS exception list.

Open **Mihomo** in the sidebar to change the executable or apply runtime overrides. A different executable takes effect on the next start. Overrides apply to the running core and persist across subscriptions.

Under **Proxy Ports**, turn off the switch beside **HTTP port** or **SOCKS port** to remove `port` or `socks-port` from the effective configuration. With a switch on, leave the field blank to inherit the configuration or enter a custom port. An enabled mixed port continues to serve both protocols independently. Enter 0 to disable the mixed port.

Under **Local Network → Allowed LAN IP ranges**, click **Add Range** for each IPv4 or IPv6 CIDR range, then click **Apply** to override `lan-allowed-ips`. Remove all rows and apply to inherit the configuration. Include the appropriate loopback range (`127.0.0.1/32` or `::1/128`) when using Clashy’s system proxy.

The effective configuration starts from the cached subscription. Clashy applies your optional overwrite, your saved Mihomo overrides, and finally its managed controller and listener defaults. The controller listens on an authenticated loopback endpoint. Clashy disables TUN and defaults to mixed port 7890 when no standard proxy port is configured and no listener was explicitly disabled.

In **Settings → Overwrite**, select **YAML Overlay**. The help button explains the syntax and shows an example.

```yaml
merge:
  dns:
    ipv6: false
prepend:
  /rules:
    - DOMAIN-SUFFIX,example.org,DIRECT
append:
  /dns/nameserver:
    - 1.1.1.1
remove:
  - /dns/fallback
```

Operations run in the order shown. `merge` updates nested mappings and replaces scalars and lists. `prepend` and `append` add items to lists, creating a list at a missing path. `remove` deletes fields and skips missing fields. Paths follow mapping keys, with `~1` for a slash and `~0` for a tilde inside a key.

For conditional changes, select **JavaScript (Advanced)** and define a synchronous function named `overwrite`. The upstream object is deeply frozen. Return a plain object containing JSON-compatible values.

```js
function overwrite(upstream) {
  return {
    ...upstream,
    rules: ["DOMAIN-SUFFIX,example.org,DIRECT", ...(upstream.rules ?? [])],
  };
}
```

Clashy runs the selected format. Clear its editor and apply to turn the overwrite off.

Clashy stores subscriptions, cached YAML, settings, and core working data in
`~/Library/Application Support/clashy`.
