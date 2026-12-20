# Tests the settings window's updates against tests\fake-github.py, a stand-in for GitHub on this
# computer: what it downloads, what it refuses, and what it says after an update. Nothing is installed.
#
#   .\updates.ps1 -Installer build\setup\TaskbarFolders-1.1.0-x64.msi -Older <an installer of another version>
#
# The editor tested (build\editor unless -Editor says) must be older than -Installer. Needs Python.
param(
    [Parameter(Mandatory)][string]$Installer,
    [Parameter(Mandatory)][string]$Older,
    [string]$Editor = 'build\editor'
)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
function Resolve-Here([string]$path) { if ([IO.Path]::IsPathRooted($path)) { $path } else { Join-Path $root $path } }
$Installer = Resolve-Here $Installer
$Older = Resolve-Here $Older
$settings = Join-Path (Resolve-Here $Editor) 'TbfSettings.exe'
foreach ($file in $Installer, $Older, $settings) { if (-not (Test-Path $file)) { throw "missing: $file" } }

$name = Split-Path $Installer -Leaf
if ($name -notmatch '^TaskbarFolders-(\d+\.\d+\.\d+)-x64\.msi$') { throw "$name is not named as a release names it" }
$tag = "v$($Matches[1])"
$work = Join-Path ([IO.Path]::GetTempPath()) "tbf-updates-$([guid]::NewGuid().ToString('N').Substring(0, 8))"

# Three releases of that tag: the real installer, another version's installer under its name, and a
# file that is no installer at all. Each with its SHA256SUMS.txt, as tools\New-Release.ps1 writes it.
function New-Release([string]$folder, [string]$from, [byte[]]$bytes) {
    New-Item -ItemType Directory -Force $folder | Out-Null
    $to = Join-Path $folder $name
    if ($from) { Copy-Item $from $to } else { [IO.File]::WriteAllBytes($to, $bytes) }
    "$((Get-FileHash $to -Algorithm SHA256).Hash.ToLowerInvariant())  $name" | Set-Content (Join-Path $folder 'SHA256SUMS.txt') -Encoding ascii
    $folder
}
$good = New-Release (Join-Path $work 'good') $Installer $null
$other = New-Release (Join-Path $work 'other') $Older $null
$junk = New-Release (Join-Path $work 'junk') $null ([Text.Encoding]::ASCII.GetBytes('not an installer ' * 200))

$servers = @{}
$port = 18600
function Start-Server([string]$folder) {
    if (-not $servers[$folder]) {
        $script:port++
        $process = Start-Process python -ArgumentList '-I', "`"$(Join-Path $PSScriptRoot 'fake-github.py')`"", $port, $tag, "`"$folder`"" `
            -PassThru -WindowStyle Hidden
        $servers[$folder] = @{ Port = $port; Process = $process }
        Start-Sleep -Milliseconds 600
    }
    $servers[$folder].Port
}

$failures = 0
function Run([string]$label, [string]$folder, [string]$mode, [string[]]$extra, [int]$code, [string]$expect,
             [string]$data = (Join-Path $work ([guid]::NewGuid().ToString('N')))) {
    $port = Start-Server $folder
    $env:TBF_UPDATE_API = "http://127.0.0.1:$port/$mode"
    $env:TBF_UPDATE_WEB = "http://127.0.0.1:$port/$mode"
    $report = Join-Path $work "report-$([guid]::NewGuid().ToString('N')).txt"
    $arguments = @('--data', "`"$data`"") + $extra + @('--report', "`"$report`"")
    $process = Start-Process $settings -ArgumentList $arguments -PassThru -Wait
    $text = if (Test-Path $report) { (Get-Content $report) -join ' / ' } else { '(no report)' }
    $ok = $process.ExitCode -eq $code -and $text -match $expect
    if (-not $ok) { $script:failures++ }
    Write-Host ('{0,-4} {1,-42} exit {2,-3} {3}' -f $(if ($ok) { 'ok' } else { 'FAIL' }), $label, $process.ExitCode, $text)
    $data
}

try {
    $hash = (Get-FileHash $Installer -Algorithm SHA256).Hash.ToLowerInvariant()
    $data = Run 'digest from the API' $good 'ok' @('--update', '--download-only') 10 "sha256=$hash.*downloaded"
    $kept = Join-Path $data "updates\$name"
    if ((Get-FileHash $kept -Algorithm SHA256).Hash.ToLowerInvariant() -ne $hash) { $failures++; 'FAIL the kept installer differs' }
    if (Test-Path "$kept.part") { $failures++; 'FAIL a .part file was left' }
    # Again: GitHub says nothing changed (304), the digest is remembered, the download is used again.
    Run 'nothing changed: remembered, used again' $good 'ok' @('--update', '--download-only') 10 "sha256=$hash.*downloaded" $data | Out-Null
    Run 'no digest: SHA256SUMS.txt' $good 'nodigest' @('--update', '--download-only') 10 'sha256=none.*downloaded' | Out-Null
    Run 'over the API limit: from the page' $good 'limited' @('--update', '--download-only') 10 "check Newer $tag sha256=none.*downloaded" | Out-Null
    $bad = Run 'wrong digest' $good 'badsum' @('--update', '--download-only') 1 'does not match the checksum'
    if (Get-ChildItem (Join-Path $bad 'updates') -Filter '*.msi*' -ErrorAction SilentlyContinue) { $failures++; 'FAIL a refused download was kept' }
    Run 'no checksum anywhere' $good 'nosums' @('--update', '--download-only') 1 'publishes no checksum' | Out-Null
    Run 'no installer on the release' $good 'missing' @('--update', '--download-only') 1 "the release has no $name" | Out-Null
    Run 'another version under the name' $other 'ok' @('--update', '--download-only') 1 'the installer is for version' | Out-Null
    Run 'not an installer' $junk 'ok' @('--update', '--download-only') 1 'not an installer' | Out-Null
    Run 'a copy the installer did not put there' $good 'ok' @('--update') 1 'not the installed copy' | Out-Null

    # What Settings says after the update's waiter opens it.
    $data = Join-Path $work 'outcome'
    New-Item -ItemType Directory -Force (Join-Path $data 'updates') | Out-Null
    $log = Join-Path $data 'updates\install-9.9.9.log'
    Set-Content $log 'MSI (c) ... Installation failed.'
    $version = (Get-Item $settings).VersionInfo.ProductVersion -replace '\+.*$', ''
    function Set-Marker([string]$to) {
        @{ From = $version; To = $to; Log = $log; Started = (Get-Date).ToUniversalTime().ToString('o') } | ConvertTo-Json |
            Set-Content (Join-Path $data 'updates\pending.json') -Encoding utf8
    }
    Set-Marker '9.9.9'
    Run 'after an update that did not install' $good 'ok' @('--update-outcome') 1 "failed \| Version 9\.9\.9 did not install.*\| .*install-9\.9\.9\.log" $data | Out-Null
    if (Test-Path (Join-Path $data 'updates\pending.json')) { $failures++; 'FAIL the marker was left' }
    Copy-Item $Installer (Join-Path $data "updates\$name")
    Set-Marker $version
    Run 'after an update that did' $good 'ok' @('--update-outcome') 0 "updated \| Updated to version $([regex]::Escape($version))" $data | Out-Null
    if (Get-ChildItem (Join-Path $data 'updates') -Filter '*.msi*') { $failures++; 'FAIL the installer was kept after updating' }
    Run 'nothing was installing' $good 'ok' @('--update-outcome') 0 '^none$' $data | Out-Null
}
finally {
    foreach ($server in $servers.Values) { Stop-Process -Id $server.Process.Id -ErrorAction SilentlyContinue }
    Remove-Item Env:TBF_UPDATE_API, Env:TBF_UPDATE_WEB -ErrorAction SilentlyContinue
    Remove-Item $work -Recurse -Force -ErrorAction SilentlyContinue
}
''
if ($failures) { "$failures failed"; exit 1 } else { 'all passed' }
