# Intro

Clashy is a native SwiftUI client for Clash on macOS 27 and later.

## Features

- A native, focused app with no bloat whatsoever. The full release bundle
  (unpacked) is only ~7 MB in size.
- A sleek, functional interface designed for macOS, made with SwiftUI.
  Light/dark mode and alternative app icons are available. View and manage your
  subscriptions, connections, and proxies at a glance.
- Set and restore system proxy settings automatically with an opt-in helper.
- Override upstream configuration with a simple YAML overlay or an arbitrary
  javascript function.
- Special care is taken to deliver snappy UI visuals, while ensuring absolutely
  minimal resource usage at background.
  CPU usage basically stays at 0.0% when the app window is not shown.

<p align="center">
    <img src="doc/image/clashy-main-light.jxl" width="48%" alt="Light" />
    <img src="doc/image/clashy-main-dark.jxl" width="48%" alt="Dark" />
</p>

# Download

Download pre-built app bundle from [GitHub release](
https://github.com/kya8/clashy/releases/latest).

# Getting started

Clashy does not come with a bundled clash core, so you need to bring your own.

1. In **Overview**, click **Choose Binary…** and select a Clash core
   executable for your system.
2. Add a subscription in **Subscriptions**.
3. Return to **Overview** and start the Clash core.
4. Click the **Proxy On/Off** button in the toolbar to set/unset the system
   proxy.

macOS may ask you to authorize proxy changes. The
[optional proxy helper](doc/usage.md#optional-privileged-proxy-helper)
lets you skip repeated prompts.

[Usage guide](doc/usage.md) · [Build and packaging](doc/development.md)

> [!NOTE]
> The pre-built app bundle for macOS is self-signed, meaning macOS might refuse
> to run the app by default. You may need to explicitly allow it, or simply
> remove xattrs on the downloaded bundle.

