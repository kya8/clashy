# Intro

Clashy is a native Clash client for macOS 27 and later.

<p align="center">
    <img src="doc/image/clashy-main-light.jxl" width="48%" alt="Light" />
    <img src="doc/image/clashy-main-dark.jxl" width="48%" alt="Dark" />
</p>

## Features

- A lightweight, focused app with no bloat whatsoever. The full release bundle
  (unpacked) is only __~7 MB__ in size.
- Sleek interface designed for macOS, made with SwiftUI.
  Light/dark mode and alternative app icons are available. View and manage your
  subscriptions, connections, and proxies at a glance.
- Special care is taken to deliver snappy UI controls, while ensuring absolutely
  minimal resource usage in the background.
  CPU usage basically stays at __0.0%__ when the app window is not shown.
- Set and restore system proxy settings automatically with an opt-in helper.
- Override upstream configuration with a simple YAML overlay or an arbitrary
  javascript function.

# Installation

Download the pre-built app bundle from [GitHub release](
https://github.com/kya8/clashy/releases/latest). Extract and move __Clashy.app__
into __Applications__.

Clashy does not come with a bundled Clash binary, so you need to bring your own.

> [!NOTE]
> The pre-built app bundle for macOS is self-signed, meaning macOS might refuse
> to run the app by default. You may need to explicitly allow it, or simply
> remove xattrs on the downloaded bundle.

# Getting started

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
