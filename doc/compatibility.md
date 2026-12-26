# Compatibility and migration paths

Compatibility paths are subject to removal at any release before 1.0 or at a
later major release.

## Saved state

If you might return to v0.7.1, back up `~/Library/Application Support/clashy`
before upgrading. That version cannot read the new `state.json` format.

Clashy imports the selected legacy overwrite as the global **Default**.
It keeps the other as an unassigned overwrite and skips blank entries.

Clashy preserves the order of known sidebar sections and appends new
ones. Unknown app icons fall back to Scout.

## Proxy helper (macOS)

Clashy uses macOS authorization if the installed helper lacks the
`.settings` service or falls below the
[minimum version](development.md#helper-versions). Update it in
**Settings → System Proxy**. Older compatible helpers keep working.

Installing, updating or removing the helper discards legacy recovery
journals without applying them to your network settings.
