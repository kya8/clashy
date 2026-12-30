# Intro

Clashy is a native Clash client for macOS 27+, Windows 11, and GNU/Linux.

<p align="center">
  <img src="doc/image/clashy.png"
       alt="Clashy on macOS, Windows, and Linux" />
</p>

## Features

- A lightweight, focused app with no bloat whatsoever.
- Native & polished interfaces built with SwiftUI on macOS, WinUI 3 on Windows,
  and GTK 4 + Libadwaita on Linux.
  Light/dark mode and alternative app icons are available. View and manage your
  subscriptions, connections, and proxies at a glance.
- Set and restore system proxy settings automatically, with an opt-in helper
  on macOS.
- Powerful overwrite functionality to override upstream configuration with a
  series of simple YAML overlays or arbitrary JavaScript functions.
- Special care is taken to deliver snappy UI controls while keeping background
  resource usage to a minimum. CPU usage stays at __0.0%__ when the app window
  is closed.
- Highly optimized TUN implementation for the best performance, while allowing
  the Clash core process to run __unprivileged__, on all 3 platforms.

# Installation

Download Clashy from the [latest GitHub release](
https://github.com/kya8/clashy/releases/latest).

## macOS (Apple silicon)

Choose `-with-core.zip` to use the bundled
[Mihomo](https://github.com/MetaCubeX/mihomo) core or the smaller ZIP to
supply your own.
Extract the ZIP and move __Clashy.app__ into __Applications__.

> [!TIP]
> The pre-built app bundle for macOS is self-signed, meaning macOS might refuse
> to run the app by default. You may need to explicitly allow it, or simply
> remove xattrs on the downloaded bundle.

## Windows (x64 or ARM64)

Run the MSI installer for your architecture. It installs a core by default.
The portable ZIP includes a core and requires the Windows App Runtime and
Visual C++ runtime.

## Linux (AMD64 or ARM64)

The release tarball bundles a core and all dependencies, so it should work on
any Linux desktop system with recent __glibc__.
Extract it to a stable location, run `integrate.sh` to setup desktop
integration, and it should appear in your application launcher.

# Getting started

1. If no core is bundled, click **Choose Binary…** in **Overview** and
   select a Clash core executable for your system.
2. Add a subscription in **Subscriptions** using a URL or local config file.
3. Return to **Overview** and click **Start Clash**.
4. Click **Proxy On/Off** in the toolbar to toggle the system proxy.

macOS may ask you to authorize proxy changes. The
[optional proxy helper](doc/usage.md#optional-privileged-proxy-helper)
lets you skip repeated prompts.

[Usage guide](doc/usage.md) · [Build and packaging](doc/development.md)

# License

Copyright (c) 2026 kya8

Clashy is licensed under the GNU General Public License, version 3 only
([GPL-3.0-only](LICENSE)).

The bundled Mihomo core is licensed under GPLv3. Its license and dependency
notices are in `Contents/Resources/Core/` on macOS, `Core/` on Windows, and
`core/` on Linux. See the release notes for source links.
