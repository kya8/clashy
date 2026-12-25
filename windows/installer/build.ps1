#requires -Version 7.4
param(
    [Parameter(Mandatory)] [string] $MSBuild,
    [Parameter(Mandatory)] [string] $AppDir,
    [Parameter(Mandatory)] [string] $Destination,
    [Parameter(Mandatory)] [string] $Arch,
    [Parameter(Mandatory)] [string] $Version,
    [Parameter(Mandatory)] [string[]] $Files
)

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$name = [IO.Path]::GetFileNameWithoutExtension($Destination)
$root = Split-Path -Parent $AppDir
$payload = "$root/$name"
New-Item -ItemType Directory -Force $payload | Out-Null

# Use the app icon in both sizes of the standard Windows Installer artwork.
function Write-SetupBitmap($Name, $Height, $X, $Y, $Size) {
    $image = [Drawing.Bitmap]::new(493, $Height)
    $graphics = [Drawing.Graphics]::FromImage($image)
    $icon = [Drawing.Image]::FromFile("$AppDir/Scout.png")
    try {
        $graphics.Clear([Drawing.Color]::White)
        $graphics.InterpolationMode = [Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
        $graphics.DrawImage($icon, $X, $Y, $Size, $Size)
        $image.Save("$payload/$Name.bmp", [Drawing.Imaging.ImageFormat]::Bmp)
    } finally {
        $icon.Dispose()
        $graphics.Dispose()
        $image.Dispose()
    }
}

Write-SetupBitmap Banner 58 435 5 48
Write-SetupBitmap Dialog 312 23 30 112

# Limit harvesting to the files MSBuild deployed for this build. The output
# directory may also contain an old core, debug symbols or local files.
$runtime = foreach ($path in Get-Content -LiteralPath "$AppDir/runtime.txt") {
    $file = [IO.Path]::GetRelativePath($AppDir, $path)
    if ($file.StartsWith('..\') -or [IO.Path]::IsPathRooted($file)) { continue }
    if ($file -match '\.(dll|mui|pri|winmd)$|^RestartAgent\.exe$|^Microsoft\.UI\.Xaml\\Assets\\') {
        $file
    }
}
foreach ($required in 'Microsoft.UI.Xaml.dll', 'Microsoft.WindowsAppRuntime.dll', 'msvcp140.dll', 'vcruntime140.dll') {
    if ($required -notin $runtime) { throw "Missing Windows runtime file $required" }
}

function Write-FileElements([string[]] $Paths) {
    foreach ($path in $Paths) {
        $escaped = [Security.SecurityElement]::Escape($path)
        '<File Source="$(AppDir)\' + $escaped + '" />'
    }
}

# Windows Installer needs a stable component and per-user registry key path
# for each directory, including WinUI's localized resource directories.
function Write-DirectoryElements([string] $Parent, [string[]] $Paths) {
    $groups = $Paths | Group-Object { $_.Substring($Parent.Length).Split('\')[0] }
    foreach ($group in $groups) {
        $leaf = $group.Name
        $folder = "$Parent$leaf\"
        $id = 'Dir_' + ($folder -replace '[^a-zA-Z0-9]', '_')
        $hash = [Security.Cryptography.SHA256]::HashData([Text.Encoding]::UTF8.GetBytes("Clashy\$folder"))
        $guid = [guid]::new([byte[]]$hash[0..15])
        $children = $group.Group.Where({ $_.Substring($folder.Length).Contains('\') }, 'Split')
        '<Directory Id="{0}" Name="{1}">' -f $id, [Security.SecurityElement]::Escape($leaf)
        '<Component Id="{0}" Guid="{1}">' -f $id, $guid
        '<RegistryValue Root="HKCU" Key="Software\Clashy\Installer" Name="{0}" Type="integer" Value="1" KeyPath="yes" />' -f $id
        '<RemoveFolder Id="{0}" On="uninstall" />' -f $id
        Write-FileElements $children[1]
        '</Component>'
        if ($children[0].Count) { Write-DirectoryElements $folder $children[0] }
        '</Directory>'
    }
}

$paths = @(($Files -replace '/', '\') + $runtime | Sort-Object -Unique |
    Where-Object { $_ -notin 'Clashy.exe', 'Clashy.winmd' })
$folders, $top = $paths.Where({ $_.Contains('\') }, 'Split')
$start = '<Include xmlns="http://wixtoolset.org/schemas/v4/wxs">'
@($start; Write-FileElements $top; '</Include>') | Set-Content "$payload/AppFiles.wxi"
@($start; Write-DirectoryElements '' $folders; '</Include>') | Set-Content "$payload/Subfolders.wxi"

& $MSBuild "$PSScriptRoot/Clashy.wixproj" -restore -nologo -v:minimal -p:Configuration=Release `
    "-p:BaseIntermediateOutputPath=$root/wix/" `
    "-p:Platform=$Arch" "-p:OutputName=$name" "-p:AppDir=$AppDir" "-p:AppVersion=$Version" "-p:Payload=$payload"
Move-Item -LiteralPath "$root/packages/$name.msi" -Destination $Destination -Force
Write-Host "Packaged $Destination"
