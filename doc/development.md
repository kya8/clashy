# Clashy development

For initial setup, see [Getting started](../README.md#getting-started).
For configuration and everyday use, see the [usage guide](usage.md).
The [migration and compatibility guide](compatibility.md) lists the paths
Clashy supports and explains when we may remove them.

## Build and run

Install Xcode 27 or later and run these commands from the project root.

```sh
git submodule update --init -- third_party/libyaml
./build.sh
```

The script builds static libyaml with CMake, falling back to Xcode's C
compiler. Xcode can then use the library in `build/macos/deps/libyaml`. Set
`LIBYAML_PREFIX` to use an existing static installation instead.

Run `./build.sh` for Debug or `./build.sh release` for Release. Both put
`clashy.app` in `build/macos/Build/Products/<configuration>`, link libyaml
statically and use a separately supplied core.

Run `./build.sh unsigned` to reproduce the CI archive in `build/macos/ci/`.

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
./build.sh full "Clashy Release"
```

Replace `Clashy Release` with the certificate’s name or fingerprint. If the
identity lives in a separate keychain, pass its path after the identity.

The packaged app is in `build/macos/proxy-helper-release/clashy.app`.
Follow the
[helper setup instructions](usage.md#optional-privileged-proxy-helper)
to install the helper from that app.

The helper accepts requests from the installing user’s Clashy app signed
with the same certificate. Clashy and the core run as the logged-in user.

### Bundled core

Leave `MIHOMO_BINARY` unset to omit the core. To bundle it, install Go
and prepare the executable and its notices in a fresh directory.

```sh
git submodule update --init -- third_party/mihomo
./build.sh mihomo local/core-release
MIHOMO_BINARY=local/core-release/mihomo ./build.sh full "Clashy Release"
```

This produces signed ZIPs with and without Mihomo alongside the bundled app.

To update a pin, check out a release tag in the submodule and stage the
submodule path in Clashy. Mihomo preparation reads the tag from Git.
Keep the linked source, dependencies and build script available for as
long as the binary is offered.

### Helper versions

Packaging embeds the app’s `git describe` version in the helper. Maintain
two thresholds by hand in `macos/Support/Info.plist` using an annotated release
tag or the output of `git describe --match 'v[0-9]*.[0-9]*.[0-9]*' <commit>`.

- Set `ClashyMinimumHelperVersion` to the earliest compatible helper.
  Clashy prompts at launch if the installed helper is older.
- Set `ClashyLatestHelperVersion` to the most recent helper enhancement.
  Older compatible helpers get an update indicator in System Proxy settings.

Leave both unchanged for app-only releases. For builds between tags,
Clashy compares the commit distance from the tag and ignores the hash.
