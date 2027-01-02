#requires -Version 7.4
param(
    [Parameter(Position = 0)]
    [ValidateSet('debug', 'release', 'unsigned', 'mihomo', 'help')]
    [string] $Mode = 'debug',
    [Parameter(Position = 1)]
    [string] $OutputDirectory,
    [ValidateSet('ARM64', 'x64')]
    [string] $Arch = [System.Runtime.InteropServices.RuntimeInformation]::OSArchitecture.ToString(),
    [ValidateSet('both', 'zip', 'msi')]
    [string] $Format = $(if ($env:MIHOMO_BINARY) { 'both' } else { 'zip' }),
    [switch] $WithCoreOnly
)

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$Arch = if ($Arch -eq 'ARM64') { 'ARM64' } else { 'x64' }

function Assert-Submodule([string] $Name) {
    $path = "third_party/$Name"
    if (Test-Path "$PSScriptRoot/$path/.git") {
        $PSNativeCommandUseErrorActionPreference = $false
        git -C $PSScriptRoot diff --quiet --ignore-submodules=none -- $path
        if ($LASTEXITCODE -eq 0) { return }
    }
    throw "Expected a clean, pinned $path. Check local changes and run git submodule update --init -- $path"
}

function Get-Revision {
    $PSNativeCommandUseErrorActionPreference = $false
    git -C $PSScriptRoot rev-parse -q --verify HEAD | Out-Null
    if ($LASTEXITCODE) { return 'Local' }
    $version = git -C $PSScriptRoot describe --always --match 'v[0-9]*.[0-9]*.[0-9]*'
    # Keep the MSI version prefix when a tag contains unsafe MSBuild characters.
    $version = $version -replace '[^a-zA-Z0-9.+_-]', '-'
    $date = git -C $PSScriptRoot log -1 --format=%cs
    return "$version ($date)"
}

function Find-MSBuild {
    $command = Get-Command MSBuild.exe -ErrorAction SilentlyContinue
    if ($command) { return $command.Source }
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    $vs = & $vswhere -latest -products '*' -requires Microsoft.Component.MSBuild -property installationPath
    if (!$vs) { throw 'Install Visual Studio with C++ build tools.' }
    $bin = Join-Path $vs 'MSBuild\Current\Bin'
    $hostArch = [System.Runtime.InteropServices.RuntimeInformation]::OSArchitecture
    if ("$hostArch" -eq 'ARM64') { return "$bin\arm64\MSBuild.exe" }
    return "$bin\amd64\MSBuild.exe"
}

function Write-AppArchive([string] $AppDir, [string] $Destination, [string[]] $Files) {
    # Never include other files left in a local build or core directory.
    $temp = "$Destination.$([guid]::NewGuid()).tmp"
    try {
        $zip = [IO.Compression.ZipFile]::Open($temp, 'Create')
        try {
            foreach ($file in $Files) {
                [IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip, (Join-Path $AppDir $file), $file) | Out-Null
            }
        } finally {
            $zip.Dispose()
        }
        Move-Item -LiteralPath $temp -Destination $Destination -Force
        Write-Host "Packaged $Destination"
    } finally {
        if (Test-Path -LiteralPath $temp) { Remove-Item -LiteralPath $temp }
    }
}

if ($Mode -eq 'help') {
    @'
Usage: ./build.ps1 [debug|release] [-Arch ARM64|x64]    Build Clashy (default debug)
       ./build.ps1 unsigned [-Arch ARM64|x64] [-Format both|zip|msi] [-WithCoreOnly]
                                                       Package Clashy for distribution
       ./build.ps1 mihomo OUTPUT_DIR [-Arch ARM64|x64]  Build the pinned core in a new directory

Initialize third_party/libyaml, third_party/quickjs and third_party/mihomo
with git submodule update --init. The TUN helper requires Go and Python.

Unsigned builds produce a portable ZIP. Set MIHOMO_BINARY to a matching core
executable next to LICENSE.txt and Notices.txt to also build a -with-core ZIP
and an MSI. Use -WithCoreOnly to skip the ZIP without the core.
Local app builds include the core when set.
The MSI requires MIHOMO_BINARY and restores WiX via NuGet. It includes WinUI
and the C++ runtime. The MSI installs for the current user by default.
For silent installs, pass ALLUSERS=1 to install for everyone, INSTALLCORE=0
to skip the Clash core or DESKTOPSHORTCUT=1 to add a desktop shortcut.
'@
    return
}

if ($Mode -ne 'unsigned' -and ($PSBoundParameters.ContainsKey('Format') -or $WithCoreOnly)) {
    throw 'Only unsigned accepts -Format or -WithCoreOnly.'
}
if ($Mode -eq 'mihomo') {
    if (!$OutputDirectory) { throw 'Specify a new output directory for mihomo.' }
    Assert-Submodule mihomo
    # Run the Go build in its own environment.
    & "$PSHOME/pwsh.exe" -NoProfile -File "$PSScriptRoot/windows/prepare-core.ps1" $OutputDirectory $Arch
    return
}
if ($OutputDirectory) { throw 'Only mihomo accepts an output directory.' }
if ($Mode -eq 'unsigned' -and ($Format -ne 'zip' -or $WithCoreOnly) -and !$env:MIHOMO_BINARY) {
    throw 'Set MIHOMO_BINARY to the prepared Clash core, or use -Format zip without -WithCoreOnly.'
}

Assert-Submodule libyaml
Assert-Submodule quickjs
Assert-Submodule mihomo
$config = if ($Mode -eq 'debug') { 'Debug' } else { 'Release' }
$msbuild = Find-MSBuild
$revision = Get-Revision
$version = if ($revision -match '^v(\d+\.\d+\.\d+)') { $Matches[1] } else { '0.0.0' }

function Copy-Core([IO.FileInfo] $Core, [string] $AppDir) {
    $reader = [System.Reflection.PortableExecutable.PEReader]::new($Core.OpenRead())
    try {
        $machine = $reader.PEHeaders.CoffHeader.Machine
        $expected = if ($Arch -eq 'ARM64') { 'Arm64' } else { 'Amd64' }
        if ("$machine" -ne $expected) { throw "Expected a $Arch core, got $machine." }
    } finally {
        $reader.Dispose()
    }
    $bundle = "$AppDir/Core"
    New-Item -ItemType Directory -Force $bundle | Out-Null
    foreach ($file in 'LICENSE.txt', 'Notices.txt') {
        Copy-Item -LiteralPath (Join-Path $Core.DirectoryName $file) -Destination $bundle
    }
    Copy-Item -LiteralPath $Core.FullName -Destination "$bundle/mihomo.exe"
}

function Build-App([switch] $Installer) {
    $root = "$PSScriptRoot/build/windows"
    $out = if ($Installer) { "$root/installer/$Arch/$config" } else { "$root/$Arch/$config" }
    & $msbuild "$PSScriptRoot/windows/Clashy.vcxproj" -restore "-p:Platform=$Arch" "-p:Configuration=$config" `
        "-p:ClashyRevision=$revision" "-p:WindowsAppSDKSelfContained=$($Installer.IsPresent)" -v:minimal -nologo
    Write-Host "Built $out/Clashy.exe"
    New-Item -ItemType Directory -Force "$out/Tun" | Out-Null
    foreach ($file in 'ClashyTun.exe', 'Notices.txt') {
        Copy-Item -LiteralPath "$helper/$file" -Destination "$out/Tun"
    }
    if ($env:MIHOMO_BINARY) { Copy-Core (Get-Item -LiteralPath $env:MIHOMO_BINARY) $out }
    if ($Mode -ne 'unsigned') { return }

    $ci = "$root/ci"
    New-Item -ItemType Directory -Force $ci | Out-Null
    $base = "$ci/clashy-windows-$($Arch.ToLowerInvariant())-unsigned"
    $files = 'Clashy.exe', 'Clashy.pri', 'App.xbf', 'MainWindow.xbf', 'WorkspaceView.xbf',
        'Tun/ClashyTun.exe', 'Tun/Notices.txt',
        'Scout.png', 'Summit.png', 'Swift.png', 'Relay.png', 'LICENSE.txt', 'libyaml-LICENSE.txt', 'quickjs-LICENSE.txt'
    if ($Installer) {
        & "$PSScriptRoot/windows/installer/build.ps1" -MSBuild $msbuild -AppDir $out -Arch $Arch `
            -Version $version -Destination "$base.msi" -Files $files
        return
    }

    $files += 'Microsoft.WindowsAppRuntime.Bootstrap.dll'
    if (!$WithCoreOnly) { Write-AppArchive $out "$base.zip" $files }
    if ($env:MIHOMO_BINARY) {
        $files += 'Core/mihomo.exe', 'Core/LICENSE.txt', 'Core/Notices.txt'
        Write-AppArchive $out "$base-with-core.zip" $files
    }
}

$helper = "$PSScriptRoot/build/windows/tun/$Arch-$([guid]::NewGuid())"
try {
    & "$PSHOME/pwsh.exe" -NoProfile -File "$PSScriptRoot/windows/prepare-core.ps1" $helper $Arch `
        -HelperVersion ($revision.Split(' ')[0])
    if ($Mode -ne 'unsigned' -or $Format -ne 'msi') { Build-App }
    if ($Mode -eq 'unsigned' -and $Format -ne 'zip') { Build-App -Installer }
} finally {
    if (Test-Path -LiteralPath $helper) { Remove-Item -LiteralPath $helper -Recurse -Force }
}
