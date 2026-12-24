# Builds TaskbarFolders-<version>-x64.msi with WiX from binaries already built (and leak tested), and
# TaskbarFolders-<version>-x64-setup.exe around it, which installs .NET first where it is missing.
#
#   .\make-installer.ps1                            from build\
#   .\make-installer.ps1 -From build\bank\<hash>    with the DLL, loader and stub kept from a build
#
# Needs WiX 5 and its dialogs, installed once:
#   dotnet tool install --global wix --version 5.0.2
#   wix extension add --global WixToolset.UI.wixext/5.0.2
#   wix extension add --global WixToolset.BootstrapperApplications.wixext/5.0.2
#   wix extension add --global WixToolset.Netfx.wixext/5.0.2
param([string]$From = 'build')
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$wix = (Get-Command wix -ErrorAction SilentlyContinue).Source
if (-not $wix) { $wix = Join-Path $env:USERPROFILE '.dotnet\tools\wix.exe' }
if (-not (Test-Path $wix)) { throw 'WiX is not installed: dotnet tool install --global wix --version 5.0.2' }

$stage = Join-Path $root 'build\stage'
Remove-Item $stage -Recurse -Force -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $stage | Out-Null
$from = if ([IO.Path]::IsPathRooted($From)) { $From } else { Join-Path $root $From }
foreach ($file in 'TbfShell.dll', 'TbfLoader.exe', 'TbfOpen.exe') { Copy-Item (Join-Path $from $file) $stage }
$editor = Join-Path $root 'build\editor'
if (-not (Test-Path (Join-Path $editor 'TbfSettings.exe'))) { throw 'The editor is not built: run build.ps1' }
Copy-Item $editor (Join-Path $stage 'editor') -Recurse
# The editor's folder lands beside the three above when installed: a copy of one left in it (from
# build.ps1, or from trying the editor out) would replace the one asked for. A debug file left by an
# older build would name the folder it was built in.
foreach ($file in 'TbfShell.dll', 'TbfLoader.exe', 'TbfOpen.exe', '*.pdb') {
    Remove-Item (Join-Path $stage "editor\$file") -ErrorAction SilentlyContinue
}

$version = (Get-Content (Join-Path $root 'VERSION') -Raw).Trim()
$output = Join-Path $root 'build\setup'
New-Item -ItemType Directory -Force $output | Out-Null

# What the installer shows before anything happens: what it does on this computer, then the licence.
# The files are wrapped by hand; the dialog wraps for itself, so lines of one paragraph are joined.
function Get-Paragraphs([string]$file) {
    $paragraph = ''
    foreach ($line in Get-Content $file) {
        $text = $line.Trim()
        if (-not $text -or $text.StartsWith('- ')) {
            if ($paragraph) { $paragraph }
            $paragraph = $text
            if (-not $text) { '' }
        }
        elseif ($paragraph) { $paragraph += " $text" }
        else { $paragraph = $text }
    }
    if ($paragraph) { $paragraph }
}
$paragraphs = @(Get-Paragraphs (Join-Path $PSScriptRoot 'before-install.txt')) + '' + 'Licence' + '' +
    @(Get-Paragraphs (Join-Path $root 'LICENSE')) + '' + 'Lucide, some of the signs in the lists' + '' +
    @(Get-Paragraphs (Join-Path $root 'src\shell\LICENSE-LUCIDE'))
$body = ($paragraphs | ForEach-Object {
        $escaped = $_.Replace('\', '\\').Replace('{', '\{').Replace('}', '\}')
        [regex]::Replace($escaped, '[^\x00-\x7F]', { param($m) "\u$([int][char]$m.Value)?" }) + '\par'
    }) -join "`r`n"
$license = Join-Path $output 'license.rtf'
Set-Content $license "{\rtf1\ansi\deff0{\fonttbl{\f0 Segoe UI;}}\f0\fs18`r`n$body`r`n}" -Encoding ascii

$msi = Join-Path $output "TaskbarFolders-$version-x64.msi"
& $wix build (Join-Path $PSScriptRoot 'TaskbarFolders.wxs') -arch x64 -ext WixToolset.UI.wixext -pdbtype none `
    -intermediatefolder (Join-Path $root 'build\obj\msi') `
    -d "Source=$stage" -d "Version=$version" -d "Root=$root" -d "License=$license" -o $msi
if ($LASTEXITCODE -ne 0) { throw "WiX failed ($LASTEXITCODE)" }
"$msi  ($([math]::Round((Get-Item $msi).Length / 1KB)) KB)"

$setup = Join-Path $output "TaskbarFolders-$version-x64-setup.exe"
& $wix build (Join-Path $PSScriptRoot 'Bundle.wxs') -arch x64 -ext WixToolset.BootstrapperApplications.wixext `
    -ext WixToolset.Netfx.wixext -pdbtype none -intermediatefolder (Join-Path $root 'build\obj\setup') `
    -d "Msi=$msi" -d "Version=$version" -d "Root=$root" -d "License=$license" -o $setup
if ($LASTEXITCODE -ne 0) { throw "WiX failed ($LASTEXITCODE)" }
"$setup  ($([math]::Round((Get-Item $setup).Length / 1KB)) KB)"
