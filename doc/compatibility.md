# Migration and compatibility paths

**Removal policy.** We may remove or change any of these paths in any release
before v1.0.0 or whenever we increment the major version.

## Saved state

- **Named overwrites.** When `state.json` has no top-level `overwrites`
  array, [`SavedState`][files] imports the old `overwrite_overlay` and
  `overwrite_script` buffers from `settings`. It uses `overwrite_mode` if
  present, otherwise it selects a nonblank script over YAML. The selected
  buffer becomes the global `Default`. The other stays unassigned. Clashy
  skips blank buffers.

  **Downgrade limit.** The next save drops the old fields. Clashy v0.7.1
  requires `settings.overwrite_script` and cannot read the rewritten file.
- **App icons.** [`Preferences`][files] discards unknown icon names and
  falls back to Scout.
- **Sidebar changes.** [`SidebarLayout`][files] preserves the saved order
  of known sections, drops removed sections and appends new ones.
- **Listener settings.** [`CoreOverrides`][config] preserves the saved HTTP
  and SOCKS port convention. Zero disables a dedicated listener, a positive
  value sets its port and an unset value inherits the subscription setting.

## Privileged proxy helper

- **Legacy protocol.** Clashy checks the launchd plist before connecting
  to the [`.settings` service][protocol]. This avoids starting an older
  helper that would replay its recovery journal on launch.
- **Unversioned helpers.** When the version is missing or unreadable,
  [`ProxyHelperInstallation`][install] uses the highest valid version
  threshold embedded in the helper. If neither is available, it assumes
  the first `.settings` build, `v0.3.0-1-g55c7aa8`.
- **Update requirements.** A helper without `.settings` or below the
  [minimum version](development.md#helper-versions) requires an update.
  Until then, [`SystemProxy`](../macos/Clashy/Core/SystemProxy.swift) uses
  macOS authorization. Older compatible helpers remain usable.
- **Legacy journals.** On install, update or removal,
  [`manage.sh`](../macos/ProxyHelper/manage.sh) deletes `system-proxy.plist`
  and `system-proxy.plist.kept` from the old helper’s state directory without
  applying them to network settings.

[files]: ../macos/Clashy/Core/AppFiles.swift
[config]: ../macos/Clashy/Core/Configuration.swift
[protocol]: ../macos/Clashy/Core/ProxyHelperProtocol.swift
[install]: ../macos/Clashy/Core/ProxyHelperInstallation.swift
