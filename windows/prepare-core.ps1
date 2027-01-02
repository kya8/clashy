#requires -Version 7.4
param(
    [Parameter(Mandatory)] [string] $OutputDirectory,
    [Parameter(Mandatory)] [ValidateSet('ARM64', 'x64')] [string] $Arch,
    [string] $HelperVersion
)

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$out = (New-Item -ItemType Directory -Path $OutputDirectory).FullName
Set-Location "$PSScriptRoot/../third_party/mihomo"

$env:GOWORK = 'off'
$env:GOTOOLCHAIN = 'local'
$env:CGO_ENABLED = '0'
$env:GOOS = 'windows'
$env:GOARCH = if ($Arch -eq 'ARM64') { 'arm64' } else { 'amd64' }
$flags = '-mod=readonly', '-buildvcs=false', '-trimpath', '-tags', 'with_gvisor'
$stage = "$PSScriptRoot/../build/windows/tun/$Arch-$([guid]::NewGuid())"
try {
    python -X utf8 "$PSScriptRoot/../scripts/prepare-mihomo.py" $stage
    $flags += "-modfile=$stage/go.mod", "-overlay=$stage/overlay.json"
    $notices = "$PSScriptRoot/../scripts/mihomo-notices.py"
    if ($HelperVersion) {
        $sources = (Get-ChildItem -LiteralPath "$PSScriptRoot/tun/helper" -Filter '*_windows.go').FullName
        go build @flags -ldflags "-s -w -X main.version=$HelperVersion" -o "$out/ClashyTun.exe" @sources
        python -X utf8 $notices @flags '--' @sources > "$out/Notices.txt"
        Write-Host "Built $out/ClashyTun.exe"
    } else {
        $tag = git describe --tags --exact-match --match 'v[0-9]*'
        $ldflags = "-s -w -X github.com/metacubex/mihomo/constant.Version=$tag"
        go build @flags -ldflags $ldflags -o "$out/mihomo.exe" .
        Copy-Item LICENSE "$out/LICENSE.txt"
        python -X utf8 $notices @flags > "$out/Notices.txt"
        Write-Host "Built $out/mihomo.exe"
    }
} finally {
    if (Test-Path -LiteralPath $stage) { Remove-Item -LiteralPath $stage -Recurse -Force }
}
