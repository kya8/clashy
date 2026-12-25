#requires -Version 7.4
param(
    [Parameter(Mandatory)] [string] $OutputDirectory,
    [Parameter(Mandatory)] [ValidateSet('ARM64', 'x64')] [string] $Arch
)

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$out = (New-Item -ItemType Directory -Path $OutputDirectory).FullName
Set-Location "$PSScriptRoot/../third_party/mihomo"
$tag = git describe --tags --exact-match --match 'v[0-9]*'

$env:GOWORK = 'off'
$env:GOTOOLCHAIN = 'local'
$env:CGO_ENABLED = '0'
$env:GOOS = 'windows'
$env:GOARCH = if ($Arch -eq 'ARM64') { 'arm64' } else { 'amd64' }
$flags = '-mod=readonly', '-buildvcs=false', '-trimpath', '-tags', 'with_gvisor'
$ldflags = "-s -w -X github.com/metacubex/mihomo/constant.Version=$tag"
go build @flags -ldflags $ldflags -o "$out/mihomo.exe" .
Copy-Item LICENSE "$out/LICENSE.txt"
python -X utf8 "$PSScriptRoot/../scripts/mihomo-notices.py" @flags > "$out/Notices.txt"
Write-Host "Built $out/mihomo.exe"
