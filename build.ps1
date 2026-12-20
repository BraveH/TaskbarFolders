# Builds Taskbar Folders: the DLL that goes into explorer, the loader, the pin stub, the editor and
# the tests. Offsets are generated from the local Taskbar.dll plus its symbols, so a Windows
# update is caught here (and again when the DLL loads). Never downloads anything.
#
#   .\build.ps1                 build into build\ and copy the product to dist\
#   .\build.ps1 -NoInstall      build only
#   .\build.ps1 -SkipEditor     leave the WPF editor out
param([switch]$NoInstall, [switch]$SkipEditor)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$build = Join-Path $root 'build'
$dist = Join-Path $root 'dist'
New-Item -ItemType Directory -Force $build, (Join-Path $build 'gen') | Out-Null

& (Join-Path $root 'tools\New-Offsets.ps1') -OutFile (Join-Path $build 'gen\offsets.h')

# The compiler's environment, imported once.
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -prerelease -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw 'Visual Studio with the C++ tools is not installed' }
$env:PATH += ";${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer"  # vcvars calls vswhere
# Do not trust a cl.exe or an INCLUDE already in the environment: they can belong to anything.
if ($env:VSCMD_ARG_TGT_ARCH -ne 'x64') {
    foreach ($line in (cmd /c "`"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul && set")) {
        if ($line -match '^([^=]+)=(.*)$') { Set-Item -Path "env:$($Matches[1])" -Value $Matches[2] }
    }
    if ($env:VSCMD_ARG_TGT_ARCH -ne 'x64') { throw "Could not set up the x64 compiler from $vs" }
}

# /EHa: destructors must run when a fault is caught with __except, or resources leak.
$release = '/nologo', '/std:c++17', '/W4', '/O2', '/MT', '/EHa', '/DUNICODE', '/D_UNICODE', '/guard:cf', '/guard:ehcont', '/sdl', '/MP'
$debug = '/nologo', '/std:c++17', '/W4', '/Od', '/MTd', '/Zi', '/EHa', '/DUNICODE', '/D_UNICODE', '/D_DEBUG', '/guard:cf', '/guard:ehcont', '/sdl', '/MP', '/FS'
# For what is released: its DLLs come from System32 only (not from beside the program, where one could
# be planted), and it takes the processor's shadow stack where there is one.
$hardened = '/DEPENDENTLOADFLAG:0x800', '/CETCOMPAT'
$version = (Get-Content (Join-Path $root 'VERSION') -Raw).Trim()
$libs = 'user32.lib', 'gdi32.lib', 'ole32.lib', 'shell32.lib', 'uuid.lib', 'advapi32.lib', 'd2d1.lib', 'd3d11.lib',
        'dwrite.lib', 'dcomp.lib', 'shcore.lib', 'windowscodecs.lib', 'dxgi.lib', 'ntdll.lib', 'imm32.lib', 'dwmapi.lib',
        'msi.lib', 'propsys.lib', 'runtimeobject.lib', 'oleaut32.lib'
$common = 'src\shell\log.cpp', 'src\shell\json.cpp', 'src\shell\config.cpp'
$panel = $common + @('src\shell\apps.cpp', 'src\shell\chrome.cpp', 'src\shell\draw.cpp', 'src\shell\hold.cpp', 'src\shell\launch.cpp', 'src\shell\panel.cpp', 'src\shell\pins.cpp', 'src\shell\preview.cpp', 'src\shell\theme.cpp', 'src\shell\exports.cpp')

$targets = @(
    @{ Out = 'TbfShell.dll';         Flags = $release; Sources = $panel + 'src\shell\shell.cpp'; Dll = $true; Link = $hardened; About = 'Taskbar Folders panel' }
    @{ Out = 'TbfLoader.exe';        Flags = $release; Sources = 'src\loader\loader.cpp', 'src\loader\symbols.cpp', 'src\shell\log.cpp'; Link = @('/SUBSYSTEM:WINDOWS', '/ENTRY:wmainCRTStartup') + $hardened; About = 'Taskbar Folders loader' }
    @{ Out = 'TbfOpen.exe';          Flags = $release; Sources = $common + @('src\open\open.cpp', 'src\open\jump.cpp', 'src\open\shortcut.cpp', 'src\shell\apps.cpp'); Link = @('/SUBSYSTEM:WINDOWS') + $hardened; About = 'Taskbar Folders pin' }
    @{ Out = 'TbfShellTest_d.dll';   Flags = $debug + '/DTBF_TEST'; Sources = $panel; Dll = $true }
    @{ Out = 'TbfControl.dll';       Flags = $release; Sources = , 'tests\controltest_dll.cpp'; Dll = $true }
    @{ Out = 'leaktest.exe';         Flags = $release; Sources = , 'tests\leaktest.cpp' }
    @{ Out = 'noop.exe';             Flags = $release; Sources = , 'tests\noop.cpp'; Link = , '/SUBSYSTEM:WINDOWS' }
    @{ Out = 'pictures.exe';         Flags = $release; Sources = , 'tests\pictures.cpp' }
    @{ Out = 'render.exe';           Flags = $release + '/DTBF_TEST'; Sources = $panel + 'tests\render.cpp' }
    @{ Out = 'unit.exe';             Flags = $release; Sources = $common + @('src\shell\apps.cpp', 'src\shell\theme.cpp', 'tests\unit.cpp') }
    @{ Out = 'listcheck.exe';        Flags = $release; Sources = , 'tests\listcheck.cpp' }
)

foreach ($target in $targets) {
    $objects = Join-Path $build ('obj\' + [IO.Path]::GetFileNameWithoutExtension($target.Out))
    New-Item -ItemType Directory -Force $objects | Out-Null
    $output = Join-Path $build $target.Out
    $arguments = @($target.Flags) + "/I$build\gen" + "/Fo$objects\" + "/Fd$objects\" +
        @($target.Sources | ForEach-Object { Join-Path $root $_ }) + "/Fe$output"
    if ($target.Dll) { $arguments += '/LD' }
    $arguments += @('/link', '/guard:cf', '/guard:ehcont', "/IMPLIB:$objects\import.lib") + @($target.Link) + $libs
    # What Properties and Task Manager say about what is released, and what code signing asks for.
    if ($target.About) {
        $commas = (($version -split '\.') + '0')[0..3] -join ','
        $type = if ($target.Dll) { 2 } else { 1 }
        $resource = Join-Path $objects 'version'
        Set-Content "$resource.rc" -Encoding ascii @"
1 VERSIONINFO
FILEVERSION $commas
PRODUCTVERSION $commas
FILEFLAGSMASK 0x3fL
FILEOS 0x40004L
FILETYPE $type
BEGIN
  BLOCK "StringFileInfo"
  BEGIN
    BLOCK "040904b0"
    BEGIN
      VALUE "CompanyName", "Amro Thabet"
      VALUE "FileDescription", "$($target.About)"
      VALUE "FileVersion", "$version"
      VALUE "InternalName", "$($target.Out)"
      VALUE "LegalCopyright", "MIT License"
      VALUE "OriginalFilename", "$($target.Out)"
      VALUE "ProductName", "Taskbar Folders"
      VALUE "ProductVersion", "$version"
    END
  END
  BLOCK "VarFileInfo"
  BEGIN
    VALUE "Translation", 0x409, 1200
  END
END
"@
        & rc.exe /nologo /fo "$resource.res" "$resource.rc"
        if ($LASTEXITCODE -ne 0) { throw "The version details for $($target.Out) did not compile ($LASTEXITCODE)" }
        $arguments += "$resource.res"
    }
    "-- $($target.Out)"
    & cl.exe @arguments
    if ($LASTEXITCODE -ne 0) { throw "Building $($target.Out) failed ($LASTEXITCODE)" }
}

if (-not $SkipEditor -and (Test-Path (Join-Path $root 'editor\TbfSettings.csproj'))) {
    '-- TbfSettings (editor)'
    & dotnet publish (Join-Path $root 'editor\TbfSettings.csproj') -c Release -o (Join-Path $build 'editor') --nologo -v quiet
    if ($LASTEXITCODE -ne 0) { throw "Building the editor failed ($LASTEXITCODE)" }
}

# Security software can remove a new binary a moment after it is written; say so plainly rather
# than let a later step fail in a confusing way.
Start-Sleep -Seconds 6
$missing = @($targets | ForEach-Object { $_.Out } | Where-Object { -not (Test-Path (Join-Path $build $_)) })
if ($missing) {
    throw "Built, then removed again within seconds (look in your antivirus's quarantine): $($missing -join ', ')"
}

if (-not $NoInstall) {
    New-Item -ItemType Directory -Force $dist | Out-Null
    $files = @('TbfShell.dll', 'TbfLoader.exe', 'TbfOpen.exe' | ForEach-Object { Join-Path $build $_ })
    $editor = Join-Path $build 'editor'
    if (Test-Path (Join-Path $editor 'TbfSettings.exe')) { $files += (Get-ChildItem $editor -File).FullName }
    foreach ($file in $files) {
        try { Copy-Item $file $dist -Force }
        catch { throw "Could not replace $(Split-Path $file -Leaf) in dist\ (is it loaded? run dist\TbfLoader.exe --unload first): $_" }
    }
}
"built: $build$(if (-not $NoInstall) { "; installed: $dist" })"
