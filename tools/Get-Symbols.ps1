# Downloads, from Microsoft's public symbol server, the symbols that match this machine's
# Taskbar.dll. Needed after a Windows update changes it; build.ps1 says so when it does.
# This is the only script here that goes on the network, and only when you run it.
param([string]$Symbols = (Join-Path $PSScriptRoot '..\symbols'))
$ErrorActionPreference = 'Stop'

$key = & (Join-Path $PSScriptRoot 'New-Offsets.ps1') -KeyOnly
if (-not $key) { throw 'Could not read the PDB identity out of Taskbar.dll' }
$directory = Join-Path $Symbols "Taskbar.pdb\$key"
$pdb = Join-Path $directory 'Taskbar.pdb'
if (Test-Path $pdb) { "already here: $pdb"; return }

New-Item -ItemType Directory -Force $directory | Out-Null
$partial = "$pdb.partial"
Invoke-WebRequest -Uri "https://msdl.microsoft.com/download/symbols/Taskbar.pdb/$key/Taskbar.pdb" -OutFile $partial -UseBasicParsing
Move-Item $partial $pdb -Force
"downloaded: $pdb ($([math]::Round((Get-Item $pdb).Length / 1KB)) KB)"
"now run build.ps1"
