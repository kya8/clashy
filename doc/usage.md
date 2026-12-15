# Using Clashy

See [Getting started](../README.md#getting-started) to select a Clash core,
add your first subscription, and start the proxy.

## Subscriptions

In **Subscriptions**, click **Add Subscription** and enter a name. Paste an
HTTP or HTTPS URL, enter a local URL such as `file:///Users/me/config.yaml`,
or click **Choose File…**. Click **Add** to save a copy. Clashy activates
your first subscription automatically. Click **Activate** to switch to
another subscription.

Clashy uses the saved copy until you refresh it. Click the refresh icon to
download the configuration again or copy the latest version of a local
file. Clashy leaves the original file untouched.

Set **Auto-refresh** when adding a subscription or choose **Edit…** from
its menu. Enter a whole number of hours. The default of `0` disables
automatic refresh. Clashy refreshes each subscription while the app is
running, even with the window closed, and checks for overdue updates on
launch. If a refresh fails, Clashy keeps the previous copy. Hover over
**Auto-refresh failed** for details. Clashy tries again after the interval.

## Routing

While the Clash core is running, the toolbar shows the current routing mode.
Select **Rule**, **Global**, or **Direct** to apply and save an override.
To use the subscription’s mode again, open the
[core settings](#clash-core-settings), set **Routing mode** to
**From configuration**, and click **Apply**.

In **Proxies**, each group shows its current target. Select a manual group
and choose a target to change it. Use the layout picker to switch between
lines and cards. Drag the divider to resize the two columns.

Open **Rules** to load the active rules, 200 per page. Search by type, value,
or policy across all pages. Results stay in evaluation order. To jump to a
page, enter its number and press Return.

## Connections and logs

In **Connections**, search by destination, process, or route. The heading
shows how many active connections match your search.

- Select a row and click **Close Connection** to close one session.
- With a search active, click **Close filtered** to close the sessions that
  match when you click.
- **Close All** closes every active connection, including those hidden by
  the filter.

In **Logs**, the newest messages appear at the bottom. Turn off **Follow**
to read earlier messages while new ones arrive.

## Startup and menu bar

In **Settings → General**, choose a theme and set whether Clashy launches at
login, starts the Clash core on launch, or enables the system proxy when the
core starts. For launch at login, keep the app in a stable location such as
Applications.

Under **App icon**, choose **Summit** (the default), **Scout**, or **Split**.
The choice applies to the Dock while Clashy is running, the menu bar, and
the icons inside Clashy. The app in Finder always uses Summit.

Enable **Show menu bar icon** and **Close to menu bar** to keep Clashy and
the Clash core running when you close the window. You can also hide the Dock
icon when all windows are closed.

Click the menu bar icon to reopen the main window. Right-click or Control-click
it to open Settings, start or stop the core, toggle the system proxy, or quit.

![Summit, Scout, and Split menu bar states](image/menu-bar-icons.jxl)

- With the system proxy off, Summit and Split show hollow nodes when the
  core is stopped and filled nodes when it runs. Scout closes its eyes
  when the core stops and opens them when it runs.
- A checkmark at the bottom right means the core is running and Clashy
  has enabled the system proxy.
- An exclamation mark in the same spot means the core is down and Clashy
  still needs to restore the proxy settings.

## System proxy

Click **Proxy Off** in the toolbar to route apps that use the macOS system
proxy through Clash. The button turns green and reads **Proxy On**. Click it
again to restore your previous proxy settings.

### Bypass list

In **Settings → System Proxy**, enter hosts, wildcard domains, individual IP
addresses, or IPv4 CIDR ranges. Separate entries with commas or new lines.
The defaults cover localhost, local IPv4 ranges, `*.local`, and `*.ts.net`.

Click **Apply** to update the list. Changes take effect immediately if Clashy
manages the system proxy. Restoring the proxy settings also restores the
previous macOS exception list.

### Quitting Clashy

By default, Clashy restores your previous macOS proxy settings on quit.
To leave the current settings in place, open **Settings → System Proxy**
and turn off **Restore system proxy on quit**.

The Clash core still stops when you quit. Apps using the proxy may lose
connectivity until the core starts again. The next launch follows your
startup settings. Stopping the core manually still restores the proxy.
If Clashy exits unexpectedly, it attempts to recover the previous settings.

### Optional privileged proxy helper

If your build includes the helper, you can install it once to change the
system proxy without repeated authentication prompts.

1. Move Clashy to Applications.
2. Open **Settings → System Proxy**. Under **Privileged Proxy Helper**,
   click **Helper Setup…** and copy the install command.
3. Run the command in Terminal from the account that will use Clashy.
   Authenticate with an administrator account.
4. Click **Check Status** in Clashy and look for **Helper ready**.

The helper runs on demand for the installing user. Clashy uses it to toggle
the proxy, update bypasses, and restore settings.

If you installed an earlier helper, upgrade it before turning off
**Restore system proxy on quit**. To upgrade or remove the helper, copy
the install or remove command from **Helper Setup…**, quit Clashy, then run
the command in Terminal. Removing the helper restores its saved proxy
settings first.

## Clash core settings

Click the sliders icon between **Subscriptions** and **Rules** in the
sidebar. Use **Choose…** to switch executables on the next start. Click
**Apply** to update the running core with your overrides. Clashy keeps
these overrides when you switch subscriptions.

### Proxy ports

Under **Proxy Ports**, configure each listener independently.

- Turn off **HTTP port** or **SOCKS port** to remove `port` or `socks-port`
  from the effective configuration. With the switch on, leave the field
  blank to inherit the configured port or enter a custom port.
- The mixed port serves both protocols even if you turn off the dedicated
  listeners. Enter `0` in **Mixed port** to disable it.

### Local network

Under **Local Network → Allowed LAN IP ranges**, click **Add Range** for
each IPv4 or IPv6 CIDR range. Click **Apply** to override `lan-allowed-ips`.
Remove all rows and apply to inherit the configured ranges.

When using the system proxy, include the loopback range for your listener
(`127.0.0.1/32` or `::1/128`).

## Configuration overwrites

Clashy starts with the cached subscription, applies your optional overwrite,
then applies your saved Clash core overrides. Finally, Clashy configures the
controller and listener defaults. The controller requires authentication and
listens on a loopback address. Clashy disables TUN and uses mixed port
`7890` if no standard proxy port is configured and you have not explicitly
disabled a listener.

In **Settings → Overwrite**, choose a format and click **Apply** to use it.
Clashy runs only the selected format. To turn it off, clear the editor and
click **Apply**.

### YAML overlay

Choose **YAML Overlay**. The help button opens a syntax guide and an example.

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

Operations run in the order shown.

1. `merge` updates nested mappings and replaces scalars and lists.
2. `prepend` inserts items at the start of a list.
3. `append` adds items at the end of a list.
4. `remove` deletes fields and skips missing paths.

Both `prepend` and `append` create a list if the path is missing. Paths start
with `/` and follow mapping keys. Inside a key, use `~1` for a slash and `~0`
for a tilde.

### JavaScript

For conditional changes, choose **JavaScript (Advanced)** and define a
synchronous function named `overwrite`. Clashy freezes the upstream object and
all its nested values. Return a new plain object with JSON-compatible values.

```js
function overwrite(upstream) {
  return {
    ...upstream,
    rules: ["DOMAIN-SUFFIX,example.org,DIRECT", ...(upstream.rules ?? [])],
  };
}
```

## Data location

Clashy stores subscriptions, cached YAML, settings, and core working data in
`~/Library/Application Support/clashy`.
