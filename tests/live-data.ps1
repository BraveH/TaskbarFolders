# Puts two test subfolders into the first folder of the real configuration, for live-check.ps1, and
# takes them out again by restoring the file byte for byte.
#
#   .\live-data.ps1 -Action add       "Live test": things that leave a trace when started
#                                     "Long": 60 entries, to have something to scroll
#   .\live-data.ps1 -Action restore   the configuration as it was
#
# Run it from an ordinary terminal: it writes under %LOCALAPPDATA%. Close the editor first.
param(
    [Parameter(Mandatory)][ValidateSet('add', 'restore')][string]$Action,
    [string]$Data = (Join-Path $env:LOCALAPPDATA 'TaskbarFolders'),
    [string]$Work = (Join-Path (Split-Path $PSScriptRoot) 'build\live')
)
$ErrorActionPreference = 'Stop'
$config = Join-Path $Data 'config.json'
$backup = Join-Path $Work 'config.backup.json'
if (Get-Process TbfSettings -ErrorAction SilentlyContinue) { throw 'the editor is open: it would overwrite the change' }

if ($Action -eq 'restore') {
    if (-not (Test-Path $backup)) { throw "there is nothing to restore ($backup is not there)" }
    Copy-Item $backup $config -Force
    if ((Get-FileHash $config).Hash -ne (Get-FileHash $backup).Hash) { throw "the restore did not take: the original is at $backup" }
    Remove-Item $backup
    'restored'
    return
}

if (Test-Path $backup) { throw "$backup exists: restore first" }
New-Item -ItemType Directory -Force $Work, (Join-Path $Work 'opened-folder') | Out-Null
Get-ChildItem $Work -Filter 'marker-*.txt' | Remove-Item
Copy-Item $config $backup
$cmd = Join-Path $env:SystemRoot 'System32\cmd.exe'
$link = Join-Path $Work 'marker.lnk'
$shortcut = (New-Object -ComObject WScript.Shell).CreateShortcut($link)
$shortcut.TargetPath = $cmd
$shortcut.Arguments = "/c echo shortcut> `"$(Join-Path $Work 'marker-shortcut.txt')`""
$shortcut.WindowStyle = 7
$shortcut.Save()

$json = Get-Content $config -Raw | ConvertFrom-Json
$icons = @(Get-ChildItem (Join-Path $Data 'icons') -Filter *.png | Sort-Object Name | ForEach-Object Name)
function New-AppEntry([string]$name, [string]$target, [string]$arguments, [int]$icon) {
    [pscustomobject]@{ kind = 'app'; name = $name; target = $target; args = $arguments; workingDir = ''
        icon = $icons[$icon % $icons.Count]; runAsAdmin = $false; columns = 0 }
}
function New-FolderEntry([string]$name, $items) {
    [pscustomobject]@{ kind = 'folder'; name = $name; columns = 0; items = @($items) }
}
$live = New-FolderEntry 'Live test' @(
    (New-AppEntry 'Marker program' $cmd "/c echo program> `"$(Join-Path $Work 'marker-program.txt')`"" 0),
    (New-AppEntry 'Marker shortcut' $link '' 1),
    (New-AppEntry 'Marker folder' (Join-Path $Work 'opened-folder') '' 2),
    (New-AppEntry 'Calculator' 'shell:AppsFolder\Microsoft.WindowsCalculator_8wekyb3d8bbwe!App' '' 3))
$long = New-FolderEntry 'Long' @(1..60 | ForEach-Object { New-AppEntry ('Item {0:D2}' -f $_) $cmd '/c exit' $_ })
$json.folders[0].items = @($json.folders[0].items) + $live + $long
$json | ConvertTo-Json -Depth 32 | Set-Content $config -Encoding utf8NoBOM
"added to '$($json.folders[0].name)' (now $(@($json.folders[0].items).Count) entries); original kept at $backup"
