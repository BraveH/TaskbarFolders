# Brings src\loader\places.txt up to date: where the things the program needs are, in the Taskbar.dll and the
# windows.internal.shell.broker.dll of every Windows 11 there has been, and in the explorer.exe of every Windows 10 the program
# runs on, whose taskbar is in that, with the broker DLL of those whose right-click list is made as on Windows 11. TbfLoader has
# it inside, so that a computer with one of these needs nothing from Microsoft's symbol server, which not every network lets
# through.
#
#   .\Get-Places.ps1               what is new since the last time; run it before a release
#   .\Get-Places.ps1 -All          every one again, to compare
#
# Goes on the network, and only when you run it: the list of builds is that of Winbindex, the files come from Microsoft and are
# checked against the list's SHA-256 or their signature. They are read, never run, and kept in -Cache until -Tidy.
param(
    [string]$Loader = (Join-Path $PSScriptRoot '..\build\TbfLoader.exe'),
    [string]$Cache = (Join-Path $PSScriptRoot '..\symbols\places'),
    [int]$Jobs = 6,
    [switch]$All,
    [switch]$FetchOnly,  # only the DLLs, nothing worked out yet
    [switch]$Tidy        # and take the DLLs away in the end
)
$ErrorActionPreference = 'Stop'
$table = Join-Path $PSScriptRoot '..\src\loader\places.txt'
$known = @{}
if (Test-Path $table) { foreach ($line in Get-Content $table) { if ($line -match '^(TBF\w+) (\w+) (\w+) ') { $known["$($Matches[1]) $($Matches[2]) $($Matches[3])"] = $line } } }

# As the list calls them: 11-24H2 and so on, and Windows 10's without a number in front.
$ten = '1607', '1703', '1709', '1803', '1809', '1903', '1909', '2004', '20H2', '21H1', '21H2', '22H2'
$files = foreach ($dll in @{ Name = 'taskbar.dll'; Of = , '11-*'; Make = '--make-offsets'; Kinds = 'TBF1', 'TBFL2'; Files = 'offsets.txt', 'look.txt' },
                          @{ Name = 'explorer.exe'; Of = $ten; Make = '--make-offsets'; Kinds = , 'TBF1'; Files = , 'offsets.txt' },
                          @{ Name = 'windows.internal.shell.broker.dll'; Of = @('11-*') + $ten[4..11]; Make = '--make-jump'; Kinds = , 'TBFJ1'; Files = , 'jump.txt' }) {
    $packed = (Invoke-WebRequest "https://winbindex.m417z.com/data/by_filename_compressed/$($dll.Name).json.gz" -UseBasicParsing).Content
    $reader = [IO.StreamReader]::new([IO.Compression.GZipStream]::new([IO.MemoryStream]::new([byte[]]$packed), [IO.Compression.CompressionMode]::Decompress))
    $index = $reader.ReadToEnd() | ConvertFrom-Json -AsHashtable
    foreach ($entry in $index.GetEnumerator()) {
        $info = $entry.Value.fileInfo
        # 34404: x64. Windows 10 is there for x86 too (332), which the program is not for. Without the two numbers the server has no
        # name for a file.
        if (-not ($entry.Value.windowsVersions.Keys | Where-Object { $version = $_; $dll.Of | Where-Object { $version -like $_ } })) { continue }
        if ($info.machineType -eq 332) { continue }
        if ($info.machineType -ne 34404 -or -not $info.timestamp -or -not $info.virtualSize) { Write-Host "  $($dll.Name) $($entry.Key.Substring(0, 12)): the list does not say enough about it to fetch it"; continue }
        $stamp = '{0:X}' -f [uint32]$info.timestamp; $size = '{0:X}' -f [uint32]$info.virtualSize
        if (-not $All -and $known.ContainsKey("$($dll.Kinds[0]) $stamp $size")) { continue }
        [pscustomobject]@{
            Name = $dll.Name; Make = $dll.Make; Files = $dll.Files; Version = $(if ($info.version) { ($info.version -split ' ')[0] } else { '0.0' }); Sha256 = $entry.Key
            # The server writes the date with all its eight digits, in capitals, and the size without any in front, in small letters.
            Url = 'https://msdl.microsoft.com/download/symbols/{0}/{1:X8}{2:x}/{0}' -f $dll.Name, [uint32]$info.timestamp, [uint32]$info.virtualSize
            Directory = Join-Path $Cache "$($dll.Name)\$stamp$size"
        }
    }
}
"$(@($files).Count) to look into"

$done = @($files) | ForEach-Object -ThrottleLimit $Jobs -Parallel {
    $file = $_
    $path = Join-Path $file.Directory $file.Name
    $said = ''
    try {
        New-Item -ItemType Directory -Force $file.Directory | Out-Null
        if (-not (Test-Path $path)) {
            for ($try = 1; ; $try++) {
                try { Invoke-WebRequest $file.Url -OutFile "$path.partial" -UseBasicParsing -TimeoutSec 120; break }
                catch { if ($try -ge 4 -or $_.Exception.Response.StatusCode -eq 404) { throw } Start-Sleep (5 * $try) }
            }
            # Of some the server has a copy that was signed once more: another sum, but still Microsoft's.
            if ((Get-FileHash "$path.partial" -Algorithm SHA256).Hash -ne $file.Sha256) {
                $signed = Get-AuthenticodeSignature "$path.partial"
                if ($signed.Status -ne 'Valid' -or $signed.SignerCertificate.Subject -notlike 'CN=Microsoft Windows, O=Microsoft Corporation,*') { throw 'is not the file it should be' }
            }
            Move-Item "$path.partial" $path -Force
        }
        if (-not $using:FetchOnly -and -not (Test-Path (Join-Path $file.Directory $file.Files[0]))) {
            # The program itself does it, so what the table says is what it would have found on that computer.
            for ($try = 1; $try -le 4; $try++) {
                $made = Start-Process $using:Loader -ArgumentList $file.Make, "`"$path`"", "`"$($file.Directory)`"" -Wait -PassThru -WindowStyle Hidden
                if ($made.ExitCode -eq 0) { break }
                Start-Sleep (3 * $try)
            }
            if ($made.ExitCode -ne 0) { throw 'its places could not be worked out' }
        }
    }
    catch { $said = $_.Exception.Message }
    $lines = foreach ($name in $file.Files) {
        $place = Join-Path $file.Directory $name
        if (Test-Path $place) { (Get-Content $place -Raw).Trim() } elseif (-not $said -and -not $using:FetchOnly) { "no $name" }
    }
    [pscustomobject]@{ Name = $file.Name; Version = $file.Version; Lines = @($lines); Problem = $said }
}
foreach ($one in $done | Where-Object Problem) { "  $($one.Name) $($one.Version): $($one.Problem)" }
if ($FetchOnly) { "$(@($done | Where-Object { -not $_.Problem }).Count) here"; return }

$versions = @{}
if (Test-Path $table) { $about = ''; foreach ($line in Get-Content $table) { if ($line -match '^# (\d\S+)$') { $about = $Matches[1] } elseif ($line -match '^TBF') { $versions[$line] = $about } } }
foreach ($one in $done) {
    foreach ($line in $one.Lines) {
        if ($line -notmatch '^(TBF\w+) (\w+) (\w+) ') { "  $($one.Name) $($one.Version): $line"; continue }
        $key = "$($Matches[1]) $($Matches[2]) $($Matches[3])"
        if ($known.ContainsKey($key) -and $known[$key] -ne $line) { throw "$($one.Name) $($one.Version) had other places before: '$($known[$key])', now '$line'" }
        $known[$key] = $line
        $versions[$line] = $one.Version
    }
}
$text = @('# Where the things the program needs are: in the Taskbar.dll of each Windows 11, in the explorer.exe of each Windows 10, and in',
          '# the windows.internal.shell.broker.dll of both.',
          '# Made by tools\Get-Places.ps1; inside TbfLoader.exe. The lines are those of offsets.txt (TBF1), look.txt (TBFL2) and jump.txt (TBFJ1).')
foreach ($group in $known.Values | Group-Object { $versions[$_] } | Sort-Object { [version]$_.Name }) { $text += "# $($group.Name)"; $text += $group.Group | Sort-Object }
[IO.File]::WriteAllText($table, ($text -join "`r`n") + "`r`n")
"$($known.Count) lines in $(Resolve-Path $table -Relative)"
if ($Tidy) { Remove-Item $Cache -Recurse -Force }
