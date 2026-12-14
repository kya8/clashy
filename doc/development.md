# Clashy development

For app setup and usage, see the [README](../README.md).

## Build and run

Install Xcode 27 or later and the build-time dependency `libyaml` (`brew install libyaml`). Open `Clashy.xcodeproj`, select the **Clashy** scheme and run it on **My Mac**. The Xcode project uses `/opt/homebrew/opt/libyaml` by default. Override `LIBYAML_PREFIX` with the path from `brew --prefix libyaml` if Homebrew uses another prefix.

Build a Release bundle from the project root.

```sh
xcodebuild -scheme Clashy -configuration Release -derivedDataPath build build \
  LIBYAML_PREFIX="$(brew --prefix libyaml)"
```

The `clashy.app` bundle is in `build/Build/Products/Release`. It links libyaml statically. The Mihomo binary is supplied separately.

## Package the optional privileged proxy helper

A normal Xcode build uses macOS’s built-in authentication dialog for system proxy changes. To package the optional helper, use a persistent code-signing identity. An Apple Developer certificate is optional. You can create a **Self Signed Root** certificate of type **Code Signing** in Keychain Access using **Certificate Assistant → Create a Certificate**. Keep the private key and use the same certificate for future releases. A self-signed build is still subject to macOS’s Gatekeeper controls for downloaded apps.

```sh
Scripts/package-with-proxy-helper "Clashy Release"
```

Replace `Clashy Release` with the certificate’s name or fingerprint. If the identity lives in a separate keychain, pass its path as the second argument. The packaged app is in `build/proxy-helper-release/clashy.app`. See the [helper setup instructions](../README.md#optional-privileged-proxy-helper) to install it from the packaged app.

The helper accepts requests from the installing user’s Clashy app signed with the same certificate. It configures macOS proxies for a loopback listener and keeps the previous settings in a root-owned recovery file. Mihomo and Clashy run as the logged-in user. App updates signed with the same certificate can use the installed helper.
