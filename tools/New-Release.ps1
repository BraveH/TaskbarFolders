# Makes what a release carries: the setup program, the installer inside it (which updates use) and
# their checksums, all named by the VERSION file.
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
# A build for tests\updates.ps1 can be pointed at any server; it must never be released. Its setting
# names are in the assembly as UTF-16 text, which a release build does not have.
$latin = [Text.Encoding]::GetEncoding(28591)  # one character a byte, so any alignment is found
$assembly = $latin.GetString([IO.File]::ReadAllBytes((Join-Path $root 'build\editor\TbfSettings.dll')))
if ($assembly.Contains($latin.GetString([Text.Encoding]::Unicode.GetBytes('TBF_UPDATE_')))) {
    throw 'build\editor is a test build (it has the update tests'' hooks): run build.ps1 again'
}

& (Join-Path $root 'installer\make-installer.ps1') -From $From
$installer = Join-Path $root "build\setup\TaskbarFolders-$version-x64.msi"
$setup = Join-Path $root "build\setup\TaskbarFolders-$version-x64-setup.exe"
$sums = Join-Path $root 'build\setup\SHA256SUMS.txt'
$lines = $setup, $installer | ForEach-Object {
    "$((Get-FileHash $_ -Algorithm SHA256).Hash.ToLowerInvariant())  $(Split-Path $_ -Leaf)"
}
# One line feed a line: with Windows' line ends, `sha256sum -c` looks for names that end in a return.
[IO.File]::WriteAllText($sums, ($lines -join "`n") + "`n")
Get-Content $sums

''
'To publish this release:'
"  git tag v$version"
"  git push origin main v$version"
"  gh release create v$version `"$setup`" `"$installer`" `"$sums`" --title `"Taskbar Folders $version`" --generate-notes"
