# Makes what a release carries: the installer and its checksum, both named by the VERSION file.
# It publishes nothing; it prints the commands that would.
#
#   .\New-Release.ps1                              from build\
#   .\New-Release.ps1 -From build\bank\<hash>      with the DLL, loader and stub kept from a tested build
param([string]$From = 'build')
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$version = (Get-Content (Join-Path $root 'VERSION') -Raw).Trim()
# The editor compares release tags of this shape with its own version.
if ($version -notmatch '^\d+\.\d+\.\d+$') { throw "VERSION must be like 1.2.3, not '$version'" }

$editor = Join-Path $root 'build\editor\TbfSettings.exe'
if (-not (Test-Path $editor)) { throw 'The editor is not built: run build.ps1' }
$built = (Get-Item $editor).VersionInfo.FileVersion
if ($built -notlike "$version*") { throw "The editor built says $built, VERSION says $version`: run build.ps1 again" }

& (Join-Path $root 'installer\make-installer.ps1') -From $From
$name = "TaskbarFolders-$version-x64.msi"
$installer = Join-Path $root "build\setup\$name"
$sums = Join-Path $root 'build\setup\SHA256SUMS.txt'
"$((Get-FileHash $installer -Algorithm SHA256).Hash.ToLowerInvariant())  $name" | Set-Content $sums -Encoding ascii
Get-Content $sums

''
'To publish this release:'
"  git tag v$version"
"  git push origin main v$version"
"  gh release create v$version `"$installer`" `"$sums`" --title `"Taskbar Folders $version`" --generate-notes"
