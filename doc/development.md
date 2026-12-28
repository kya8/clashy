# Building Clashy

Run the commands from the repository root. Both scripts build Debug by
default. Pass `release` for an optimized build.

## macOS

Use Xcode 27 or later on Apple silicon.

```sh
git submodule update --init -- third_party/libyaml
./build.sh
```

Open `build/macos/Build/Products/Debug/clashy.app`. The script builds
libyaml for you. To use an existing static build, set `LIBYAML_PREFIX`.

- `./build.sh unsigned` creates a ZIP in `build/macos/ci/`.
- `./build.sh full "Clashy Release"` signs the app and its optional proxy
  helper in `build/macos/proxy-helper-release/`. Replace `Clashy Release`
  with your signing identity. Keep the same certificate across builds
  so the installed helper recognizes the app.

### Helper versions

When the helper changes, update [Info.plist](../macos/Support/Info.plist).
Set `ClashyMinimumHelperVersion` to the oldest compatible build and
`ClashyLatestHelperVersion` to the last build with a helper change.
Use an annotated release tag or its `git describe` version.

## Windows

Use PowerShell 7.4 or later, Visual Studio 2026 with the C++ desktop tools
(v145), Windows SDK 10.0.26100.0 and CMake with the Visual Studio 2026
generator. The TUN helper also requires Go, Python 3 and the pinned Mihomo
source. MSBuild restores the NuGet packages.

```powershell
git submodule update --init -- third_party/libyaml third_party/quickjs `
    third_party/mihomo
.\build.ps1
```

Run `Clashy.exe` from `build/windows/<arch>/Debug/`. The default target
matches the host. Use `-Arch x64` or `-Arch ARM64` to select a target.

`.\build.ps1 unsigned` writes a portable ZIP to `build/windows/ci/`.
Set `MIHOMO_BINARY` to also build a ZIP with Mihomo and an MSI that
supports per-user and all-users installations.
Use `-Format zip` or `-Format msi` to select one format.

## Bundling Mihomo

Install Go and Python 3, then run
`git submodule update --init -- third_party/mihomo`. Choose a new output
directory and keep the license and notices alongside the executable.

The Windows and Linux builds patch sing-tun. Before updating Mihomo,
review the [TUN implementation guide](tun-implementation.md) for the
driver and helper requirements.

On macOS, the full build produces ZIPs with and without the core.

```sh
mkdir -p local
./build.sh mihomo local/core
MIHOMO_BINARY=local/core/mihomo ./build.sh full "Clashy Release"
```

On Windows, use the same architecture for the core and app.

```powershell
.\build.ps1 mihomo local\core
$env:MIHOMO_BINARY = "$PWD\local\core\mihomo.exe"
.\build.ps1 unsigned -WithCoreOnly
```

See [compatibility notes](compatibility.md) and [known quirks](quirks.md).
