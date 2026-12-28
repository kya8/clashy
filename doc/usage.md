# Using Clashy

[Getting started](../README.md#getting-started) covers the first launch.

## Subscriptions

Click **Add Subscription**, then paste a URL or choose a local YAML file.
Clashy activates the first subscription automatically. Click **Activate**
on another subscription to switch.

**Refresh** updates the cached copy and leaves the source untouched.
If a refresh fails, Clashy keeps the previous copy. Set **Auto-refresh**
to a whole number of hours, or `0` to turn it off. Refreshes continue
while the window is closed.

## Configuration overwrites

Use **Overwrites → Add Overwrite** to keep local changes across refreshes.
Give it a name and choose **YAML Overlay** or **JavaScript**.
Set **Priority** to a whole number of zero or higher.

- For specific subscriptions, edit each one and select the overwrite
  under **Overwrites**.
- For a global overwrite, select **Apply to all subscriptions**. Saving
  it clears individual assignments.

Clashy runs global and selected overwrites together, lowest priority first.
It sorts ties by name and passes each result to the next overwrite.
Settings on the **Clash** page take precedence.

### YAML overlay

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

Operations run in the order shown. `merge` combines nested mappings and
replaces lists and scalars. `prepend` and `append` create missing lists.
`remove` skips missing paths. In a path, separate keys with `/` and escape
a literal slash as `~1` or a tilde as `~0`.

### JavaScript

Define a synchronous `overwrite(upstream)` function. The input is read-only,
including nested values. Return a new plain object with JSON-compatible
values.

```js
function overwrite(upstream) {
  return {
    ...upstream,
    rules: ["DOMAIN-SUFFIX,example.org,DIRECT", ...(upstream.rules ?? [])],
  }
}
```

## Routing and connections

Choose **Rule**, **Global** or **Direct** in the toolbar. To follow the
subscription again, set **Clash → Routing mode** to **From configuration**
and click **Apply**.

- In **Proxies**, pick a target for each manual group.
- In **Rules**, search across all pages. Results stay in evaluation order.
- In **Connections**, close one session or all filtered matches.
  **Close All** also closes sessions hidden by the filter.
- In **Logs**, turn off **Follow** to read earlier messages.

## System proxy

The toolbar button shows the current state. Click **Proxy Off** to enable
the proxy and **Proxy On** to restore the previous settings.

In **Settings → General**, you can enable the proxy whenever the core starts.
By default, Clashy restores your proxy settings when you stop the core or
quit. If you disable restoration, apps may lose connectivity while the core
is stopped. Clashy still tries to restore the settings if the core crashes.

Under **Settings → System Proxy**, enter hosts, wildcard domains, IP
addresses or IPv4 CIDR ranges to bypass the proxy. Separate entries with
commas or new lines and click **Apply**.

### Optional privileged proxy helper

On macOS, the helper avoids repeated authorization prompts. Move Clashy
to **Applications**, then choose **Settings → System Proxy → Install…**
if your build includes the helper. You can update or remove it there too.

## Clash core settings

In **Clash**, choose an executable or select **Use Bundled**. The change
takes effect the next time the core starts. Other settings apply across
subscriptions when you click **Apply**.

Leave a port blank to inherit it. Turn off a dedicated HTTP or SOCKS
listener to remove it. The mixed port still serves both protocols unless
you set it to `0`. If no ports are configured or explicitly disabled,
Clashy uses mixed port `7890`.

If you restrict LAN access while using the system proxy, include the
listener’s loopback address (`127.0.0.1/32` or `::1/128`). Clashy manages
the local controller.

To route traffic from apps that ignore the system proxy, see
[TUN mode](tun.md). You can use TUN and System Proxy independently.

## Background operation

By default, closing the window leaves Clashy in the
[macOS menu bar](image/menu-bar-icons.jxl) or Windows system tray.
Right-click the icon to reopen the window, control the core or quit.
A checkmark means the core and system proxy are on. An exclamation mark
means the proxy is still on with the core stopped.

Clashy restarts the core at launch if it was running when you quit.
In **Settings → General**, you can change the close behavior, launch at
login and choose which sidebar sections to show.

## Automation

On macOS, use **Set Routing Mode** and **Set System Proxy** in Shortcuts.
On Windows, run `Clashy.exe` with one of these options.

```text
--mode rule|global|direct
--system-proxy on|off
--minimized
```

## Data location

Clashy stores settings, cached subscriptions and core data in
`~/Library/Application Support/clashy` on macOS and `%LOCALAPPDATA%\Clashy`
on Windows.
