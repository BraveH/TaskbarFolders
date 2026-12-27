# Makes the data directory the tests use: a folder of 200 items with nested folders and icons.
param([string]$out = (Join-Path $PSScriptRoot 'data'), [string]$Program = '')
# The identity of the windows the preview runs look for; runs side by side each have their own.
$preview = "TbfTest.Preview$env:TBF_TEST_SOURCE"
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
$icons = Join-Path $out 'icons'
New-Item -ItemType Directory -Force $icons | Out-Null

$colors = '3B82F6', '10B981', 'F59E0B', 'EF4444', '8B5CF6', '14B8A6', 'EC4899', '6366F1', '84CC16', 'F97316', '06B6D4', 'A855F7'
for ($i = 0; $i -lt $colors.Count; $i++) {
    $bitmap = New-Object System.Drawing.Bitmap 96, 96
    $g = [System.Drawing.Graphics]::FromImage($bitmap)
    $g.SmoothingMode = 'AntiAlias'
    $color = [System.Drawing.ColorTranslator]::FromHtml("#$($colors[$i])")
    $brush = New-Object System.Drawing.SolidBrush $color
    if ($i % 2) { $g.FillEllipse($brush, 4, 4, 88, 88) }
    else {
        $path = New-Object System.Drawing.Drawing2D.GraphicsPath
        foreach ($c in @(@(4, 4, 180), @(52, 4, 270), @(52, 52, 0), @(4, 52, 90))) { $path.AddArc($c[0], $c[1], 40, 40, $c[2], 90) }
        $path.CloseFigure()
        $g.FillPath($brush, $path)
        $path.Dispose()
    }
    $font = New-Object System.Drawing.Font 'Segoe UI', 40, ([System.Drawing.FontStyle]::Bold), ([System.Drawing.GraphicsUnit]::Pixel)
    $format = New-Object System.Drawing.StringFormat
    $format.Alignment = 'Center'; $format.LineAlignment = 'Center'
    $g.DrawString([string][char](65 + $i), $font, [System.Drawing.Brushes]::White, (New-Object System.Drawing.RectangleF 0, 0, 96, 96), $format)
    $g.Dispose(); $brush.Dispose(); $font.Dispose()
    $bitmap.Save((Join-Path $icons "test$i.png"), [System.Drawing.Imaging.ImageFormat]::Png)
    $bitmap.Dispose()
}

function New-App([int]$n, [string]$name) {
    $icon = if ($n % 17 -eq 5) { '' } elseif ($n % 23 -eq 7) { 'missing.png' } else { "test$($n % 12).png" }
    [ordered]@{ kind = 'app'; name = $name; target = 'C:\Windows\notepad.exe'; args = ''; icon = $icon }
}
# Made-up names, some long enough to be cut short.
$names = 'Sketchpad', 'Sculptor', 'Unwrapper', 'Motion Graphics Studio 2025', 'Material and Texture Painter', 'Phone File Transfer', 'Engine Hub', 'Painter', 'Mood Board', 'Animator'
$deeper = [ordered]@{ kind = 'folder'; name = 'Deeper'; items = @(0..4 | ForEach-Object { New-App ($_ + 40) "Deep $_" }) }
$sub = [ordered]@{ kind = 'folder'; name = 'Sub tools'; items = @($deeper) + @(1..29 | ForEach-Object { New-App ($_ + 60) "$($names[$_ % $names.Count])" }) }
$items = @()
for ($i = 0; $i -lt 200; $i++) {
    if ($i -eq 3) { $items += $sub }
    elseif ($i -eq 4) { $items += [ordered]@{ kind = 'folder'; name = 'Zebra'; items = @() } }
    else { $items += New-App $i "$($names[$i % $names.Count])$(if ($i -ge $names.Count) { " $i" })" }
}
$eight = @(0..7 | ForEach-Object { if ($_ -eq 4) { $sub } else { New-App $_ $names[$_] } })
$config = [ordered]@{
    version = 1
    folders = @(
        [ordered]@{ id = 'test'; name = 'Test folder'; items = $items }
        [ordered]@{ id = 'eight'; name = 'Design tools'; items = $eight }
        [ordered]@{ id = 'empty'; name = 'Empty'; items = @() }
    )
}
# For the runs with pages: a root folder cut into pages of four by two, a folder inside it first.
$config.folders += [ordered]@{ id = 'paged'; name = 'Paged'; view = 'pages'; sizing = 'grid'; maxColumns = 4; maxRows = 2
    items = @($sub) + @(1..29 | ForEach-Object { New-App $_ "$($names[$_ % $names.Count]) $_" }) }
# For the runs with sizes and orders: always four by two, filled from the bottom left up; in it a folder that has the same,
# one with a size and an order of its own, larger than any other there, and one as large as the screen allows.
$own = [ordered]@{ kind = 'folder'; name = 'Own'; sizing = 'grid'; maxColumns = 7; maxRows = 4; exactSize = $true; fill = 'down-left-turning'
    items = @(0..29 | ForEach-Object { New-App $_ "Own $_" }) }
$config.folders += [ordered]@{ id = 'ordered'; name = 'Ordered'; sizing = 'grid'; maxColumns = 4; maxRows = 2; exactSize = $true; fill = 'right-up'
    items = @([ordered]@{ kind = 'folder'; name = 'Same'; items = @(0..2 | ForEach-Object { New-App $_ "Same $_" }) }, $own,
        [ordered]@{ kind = 'folder'; name = 'Screen'; sizing = 'screen'; fill = 'right-down'; items = @(0..8 | ForEach-Object { New-App $_ "Screen $_" }) }) + @(3..13 | ForEach-Object { New-App $_ "Item $_" }) }
# For the pin runs: a folder under the identity of the first test pin.
$config.folders += [ordered]@{ id = 'pinned'; appId = 'TaskbarFolders.SpikeTest'; name = 'Pinned'; items = @() }
# For the preview runs: items standing for windows the leak test makes itself.
$shortcutPath = Join-Path $out 'windows.lnk'  # never read: targets.tsv says what it stands for
$config.folders += [ordered]@{ id = 'windows'; name = 'Windows'; items = @(
        [ordered]@{ kind = 'app'; name = 'By identity'; target = "shell:AppsFolder\$preview"; args = ''; icon = 'test0.png' }
        [ordered]@{ kind = 'app'; name = 'By shortcut'; target = $shortcutPath; args = ''; icon = 'test1.png' }
        [ordered]@{ kind = 'app'; name = 'Not open'; target = 'shell:AppsFolder\TbfTest.Nothing'; args = ''; icon = 'test2.png' }) }
[IO.File]::WriteAllText((Join-Path $out 'targets.tsv'), "$shortcutPath`t`t$preview`n", (New-Object Text.UnicodeEncoding $false, $false))
# For the runs with files: a live folder, with a list as TbfOpen.exe would have left it (shell\live.h). The
# directories the lists go into are named after their paths, which files.txt has worked out for the test.
function Get-LiveDirectory([string]$live) {
    $hash = [bigint]::Parse('1469598103934665603')
    foreach ($c in $live.ToLowerInvariant().ToCharArray()) { $hash = (($hash -bxor [bigint][int]$c) * 1099511628211) % [bigint]::Pow(2, 64) }
    Join-Path $out "live\$(([uint64]$hash).ToString('x16'))"
}
$config.folders += [ordered]@{ id = 'files'; kind = 'folder'; name = 'Files'; live = 'C:\TbfTest'; liveCount = 14 }
$lists = 'C:\TbfTest', 'C:\TbfTest\Inside' | ForEach-Object { Get-LiveDirectory $_ }
New-Item -ItemType Directory -Force $lists | Out-Null
[IO.File]::WriteAllLines((Join-Path $out 'files.txt'), [string[]]$lists)
if ($Program) {  # for the launch runs: the program directly, and through a shortcut
    $link = Join-Path $out 'program.lnk'
    $shortcut = (New-Object -ComObject WScript.Shell).CreateShortcut($link)
    $shortcut.TargetPath = $Program
    $shortcut.Save()
    $items = @([ordered]@{ kind = 'app'; name = 'Program'; target = $Program; args = ''; icon = 'test0.png' }
        [ordered]@{ kind = 'app'; name = 'Shortcut'; target = $link; args = ''; icon = 'test1.png' })
    $config.folders += [ordered]@{ id = 'launch'; name = 'Launch'; items = $items }
}
if ($env:TBF_TEST_LANGUAGE) { $config.settings = [ordered]@{ language = $env:TBF_TEST_LANGUAGE } }
[IO.File]::WriteAllText((Join-Path $out 'config.json'), ($config | ConvertTo-Json -Depth 12))
"test data: $out"
