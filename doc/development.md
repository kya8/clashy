# Clashy development

For initial setup, see [Getting started](../README.md#getting-started).
For configuration and everyday use, see the [usage guide](usage.md).

## Build and run

Install Xcode 27 or later and the build-time dependency `libyaml`
(`brew install libyaml`). Open `Clashy.xcodeproj`, select the **Clashy**
scheme, and run it on **My Mac**.

The project uses `/opt/homebrew/opt/libyaml` by default. If Homebrew uses
another prefix, set `LIBYAML_PREFIX` to the path from `brew --prefix libyaml`.

To build a Release bundle, run this command from the project root.

```sh
xcodebuild -scheme Clashy -configuration Release -derivedDataPath build build \
  LIBYAML_PREFIX="$(brew --prefix libyaml)"
```

The `clashy.app` bundle is in `build/Build/Products/Release`. It links libyaml
statically. Supply the Clash core executable separately.

## Package the optional privileged proxy helper

A normal Xcode build uses the macOS authentication dialog for system proxy
changes. To package the optional helper, use a persistent code-signing
identity. An Apple Developer certificate is optional.

To create a self-signed identity, open Keychain Access and choose
**Certificate Assistant → Create a Certificate**. Choose **Self Signed Root**
and **Code Signing**. Keep the private key and use the same
certificate for future releases. Gatekeeper checks still apply to downloaded
self-signed builds.

```sh
Scripts/package-with-proxy-helper "Clashy Release"
```

Replace `Clashy Release` with the certificate’s name or fingerprint. If the
identity lives in a separate keychain, pass its path as the second argument.

The packaged app is in `build/proxy-helper-release/clashy.app`. Follow the
[helper setup instructions](usage.md#optional-privileged-proxy-helper)
to install the helper from that app.

The helper accepts requests from the installing user’s Clashy app signed
with the same certificate. Clashy and the core run as the logged-in user.

### Helper versions

Packaging embeds the app’s `git describe` version in the helper. Maintain
two thresholds by hand in `Support/Info.plist` using an annotated release
tag or the output of `git describe --match 'v[0-9]*.[0-9]*.[0-9]*' <commit>`.

- Set `ClashyMinimumHelperVersion` to the earliest compatible helper.
  Clashy prompts at launch if the installed helper is older.
- Set `ClashyLatestHelperVersion` to the most recent helper enhancement.
  Older compatible helpers get an update indicator in System Proxy settings.

Leave both unchanged for app-only releases. For builds between tags,
Clashy compares the commit distance from the tag and ignores the hash.
