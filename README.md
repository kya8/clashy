# Intro

Clashy is a native Clash client for macOS 27 and later.

<p align="center">
    <img src="doc/image/clashy-main-light.jxl" width="48%" alt="Light" />
    <img src="doc/image/clashy-main-dark.jxl" width="48%" alt="Dark" />
</p>

## Features

- A lightweight, focused app with no bloat whatsoever. The full release bundle
  (without a core) is only __~6 MB__ unpacked.
- Sleek interface designed for macOS, made with SwiftUI.
  Light/dark mode and alternative app icons are available. View and manage your
  subscriptions, connections, and proxies at a glance.
- Set and restore system proxy settings automatically with an opt-in helper.
- Powerful overwrite functionality to override upstream configuration with a
  series of simple YAML overlays or arbitrary javascript functions.
- Special care is taken to deliver snappy UI controls while keeping background
  resource usage to absolute minimum.
  CPU usage basically stays at __0.0%__ when the app window is not shown.

# Installation

Download Clashy from the [latest GitHub release](
https://github.com/kya8/clashy/releases/latest). Choose `-with-core.zip`
to use the bundled [Mihomo](https://github.com/MetaCubeX/mihomo) core or
the smaller ZIP to supply your own.
Extract the ZIP and move __Clashy.app__ into __Applications__.

> [!TIP]
> The pre-built app bundle for macOS is self-signed, meaning macOS might refuse
> to run the app by default. You may need to explicitly allow it, or simply
> remove xattrs on the downloaded bundle.

> [!NOTE]
> Clashy is MIT-licensed. The bundled Mihomo core is licensed under GPLv3.
> See `Contents/Resources/Core/` for its license and dependency notices,
> and the release notes for source links.

# Getting started

1. If no core is bundled, click **Choose Binary…** in **Overview** and
   select a Clash core executable for your system.
2. Add a subscription in **Subscriptions**.
3. Return to **Overview** and start the Clash core.
4. Click the **Proxy On/Off** button in the toolbar to set/unset the system
   proxy.

macOS may ask you to authorize proxy changes. The
[optional proxy helper](doc/usage.md#optional-privileged-proxy-helper)
lets you skip repeated prompts.

[Usage guide](doc/usage.md) · [Build and packaging](doc/development.md)
