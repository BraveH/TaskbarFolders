# Writes offsets.h from this machine's Taskbar.dll and the public symbols that match it.
# Never downloads anything: tools\Get-Symbols.ps1 does that, and only when asked.
param(
    [string]$OutFile,
    [string]$Symbols = (Join-Path $PSScriptRoot '..\symbols'),
    [switch]$KeyOnly    # only say which PDB this Taskbar.dll needs
)
$ErrorActionPreference = 'Stop'

$dllPath = Join-Path $env:WINDIR 'System32\Taskbar.dll'
$bytes = [IO.File]::ReadAllBytes($dllPath)
$pe = [BitConverter]::ToInt32($bytes, 0x3C)
$sectionCount = [BitConverter]::ToUInt16($bytes, $pe + 6)
$optionalSize = [BitConverter]::ToUInt16($bytes, $pe + 20)
$timestamp = [BitConverter]::ToUInt32($bytes, $pe + 8)
$imageBase = [BitConverter]::ToUInt64($bytes, $pe + 48)
$sizeOfImage = [BitConverter]::ToUInt32($bytes, $pe + 80)
$sections = for ($i = 0; $i -lt $sectionCount; $i++) {
    $o = $pe + 24 + $optionalSize + $i * 40
    [pscustomobject]@{
        Va  = [BitConverter]::ToUInt32($bytes, $o + 12)
        Len = [BitConverter]::ToUInt32($bytes, $o + 16)
        Raw = [BitConverter]::ToUInt32($bytes, $o + 20)
    }
}
function Get-FileOffset([long]$Rva) {
    foreach ($s in $sections) { if ($Rva -ge $s.Va -and $Rva -lt $s.Va + $s.Len) { return [int]($Rva - $s.Va + $s.Raw) } }
    throw "RVA 0x$($Rva.ToString('X')) is not inside any section"
}

# The PDB identity recorded in the DLL must have matching symbols.
$debugRva = [BitConverter]::ToUInt32($bytes, $pe + 24 + 112 + 6 * 8)
$debugSize = [BitConverter]::ToUInt32($bytes, $pe + 24 + 112 + 6 * 8 + 4)
$debugOffset = Get-FileOffset $debugRva
$pdbKey = $null
for ($i = 0; $i -lt $debugSize / 28; $i++) {
    $entry = $debugOffset + $i * 28
    if ([BitConverter]::ToUInt32($bytes, $entry + 12) -ne 2) { continue }
    $codeView = [BitConverter]::ToInt32($bytes, $entry + 24)
    $guid = [Guid]::new([byte[]]$bytes[($codeView + 4)..($codeView + 19)])
    $pdbKey = $guid.ToString('N').ToUpper() + ('{0:X}' -f [BitConverter]::ToUInt32($bytes, $codeView + 20))
}
if ($KeyOnly) { return $pdbKey }
if (-not $OutFile) { throw '-OutFile is needed' }
$pdbDirectory = Join-Path $Symbols "Taskbar.pdb\$pdbKey"
$tsv = Join-Path $pdbDirectory 'Taskbar.publics.tsv'
if (-not (Test-Path $tsv)) {
    if (-not (Test-Path (Join-Path $pdbDirectory 'Taskbar.pdb'))) {
        throw "No symbols for this Taskbar.dll (PDB key $pdbKey; did Windows update?). tools\Get-Symbols.ps1 downloads them from Microsoft."
    }
    & (Join-Path $PSScriptRoot 'Get-PublicSymbols.ps1') -Binary $dllPath -PdbDirectory $pdbDirectory -OutFile $tsv
}

$table = @{}
foreach ($line in [IO.File]::ReadAllLines($tsv)) {
    $p = $line.Split("`t")
    $table[$p[1]] = [Convert]::ToInt64($p[0], 16)
}
function Find-Symbol([string]$Pattern) {
    $names = @($table.Keys | Where-Object { $_ -match $Pattern })
    if ($names.Count -ne 1) { throw "Expected exactly one symbol for /$Pattern/, found $($names.Count)" }
    $table[$names[0]]
}
function Find-Slot([long]$TableRva, [long]$FunctionRva) {
    $offset = Get-FileOffset $TableRva
    for ($slot = 0; $slot -lt 200; $slot++) {
        if ([BitConverter]::ToUInt64($bytes, $offset + 8 * $slot) -eq $imageBase + [uint64]$FunctionRva) { return $slot }
    }
    throw "Function 0x$($FunctionRva.ToString('X')) is not in the table at 0x$($TableRva.ToString('X'))"
}

$launch = Find-Symbol 'CTaskBand::Launch\('
$getAppId = Find-Symbol 'CTaskGroup::GetAppID\('
$taskBandTable = Find-Symbol "const CTaskBand::``vftable'\{for ``ITaskListManager'\}"
$taskGroupTable = Find-Symbol "const CTaskGroup::``vftable'\{for ``ITaskGroup'\}"

$header = @"
#pragma once
// Generated from Taskbar.dll (PDB $pdbKey). Do not edit.
namespace offsets {
constexpr unsigned kTimeDateStamp = 0x$($timestamp.ToString('X8'));
constexpr unsigned kSizeOfImage = 0x$($sizeOfImage.ToString('X'));
constexpr unsigned kTaskBandVftable = 0x$($taskBandTable.ToString('X8'));
constexpr int kLaunchSlot = $(Find-Slot $taskBandTable $launch);
constexpr unsigned kLaunch = 0x$($launch.ToString('X8'));
constexpr unsigned kTaskGroupVftable = 0x$($taskGroupTable.ToString('X8'));
constexpr int kGetAppIdSlot = $(Find-Slot $taskGroupTable $getAppId);
constexpr unsigned kGetAppId = 0x$($getAppId.ToString('X8'));
}
"@
[IO.File]::WriteAllText($OutFile, $header)
