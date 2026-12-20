# One load/unload leak run on a copy of the current build, apart from the matrix.
#   .\probe-reloads.ps1 -Rounds 600
param([int]$Rounds = 600, [string]$Name = 'probe', [string[]]$Options = @('--software-host'))
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$work = Join-Path $root "build\$Name"
New-Item -ItemType Directory -Force $work | Out-Null
foreach ($file in 'leaktest.exe', 'TbfShell.dll') { Copy-Item (Join-Path $root "build\$file") $work -Force }
$data = Join-Path $work 'data'
& (Join-Path $PSScriptRoot 'make-testdata.ps1') -out $data | Out-Null
& (Join-Path $work 'leaktest.exe') (Join-Path $work 'TbfShell.dll') $data 0 $Rounds @Options
"exit $LASTEXITCODE"
