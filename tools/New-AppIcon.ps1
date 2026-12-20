# Draws the app's icon (a plain folder with four rounded squares on its front) into editor\app.ico.
# Run it again only to change the picture: the file is kept in the repository.
#   -Preview <dir>  also writes each size as a PNG there, to look at.
param([string]$Out = (Join-Path $PSScriptRoot '..\editor\app.ico'), [string]$Preview)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing

function New-RoundedPath([float]$x, [float]$y, [float]$width, [float]$height, [float]$radius) {
    $path = New-Object System.Drawing.Drawing2D.GraphicsPath
    $d = [math]::Max(0.1, 2 * $radius)
    $path.AddArc($x, $y, $d, $d, 180, 90)
    $path.AddArc($x + $width - $d, $y, $d, $d, 270, 90)
    $path.AddArc($x + $width - $d, $y + $height - $d, $d, $d, 0, 90)
    $path.AddArc($x, $y + $height - $d, $d, $d, 90, 90)
    $path.CloseFigure()
    , $path
}

# Fills and disposes of the path, shading from one colour at $from to another at $to.
function Set-Filled($g, $path, [string]$top, [string]$bottom, [float]$from, [float]$to) {
    $brush = New-Object System.Drawing.Drawing2D.LinearGradientBrush (New-Object System.Drawing.PointF 0, ($from - 1)),
        (New-Object System.Drawing.PointF 0, ($to + 1)), ([System.Drawing.ColorTranslator]::FromHtml($top)),
        ([System.Drawing.ColorTranslator]::FromHtml($bottom))
    $g.FillPath($brush, $path)
    $brush.Dispose(); $path.Dispose()
}

# A length in whole pixels, so that the small sizes stay sharp.
function Get-Pixels([float]$size, [float]$share) { [float][math]::Floor($size * $share + 0.5) }

function Get-Png([int]$size) {
    $bitmap = New-Object System.Drawing.Bitmap $size, $size
    $g = [System.Drawing.Graphics]::FromImage($bitmap)
    $g.SmoothingMode = 'AntiAlias'
    $g.PixelOffsetMode = 'HighQuality'

    $left = Get-Pixels $size 0.05; $width = $size - 2 * $left
    $top = Get-Pixels $size 0.11; $front = Get-Pixels $size 0.27; $bottom = Get-Pixels $size 0.89
    $radius = $size * 0.07

    # The back of the folder, with its tab.
    $back = New-Object System.Drawing.Drawing2D.GraphicsPath
    $d = 2 * $radius
    $step = $size * 0.09
    $back.AddArc($left, $top, $d, $d, 180, 90)
    $back.AddLine([float]($size * 0.38), [float]$top, [float]($size * 0.47), [float]($top + $step))
    $back.AddArc($left + $width - $d, $top + $step, $d, $d, 270, 90)
    $back.AddArc($left + $width - $d, $bottom - $d, $d, $d, 0, 90)
    $back.AddArc($left, $bottom - $d, $d, $d, 90, 90)
    $back.CloseFigure()
    Set-Filled $g $back '#E8A32E' '#C9831A' $top $bottom

    # Its front.
    Set-Filled $g (New-RoundedPath $left $front $width ($bottom - $front) $radius) '#FFDD78' '#F8BA3A' $front $bottom

    # A rounded square in each quarter, all one colour.
    $side = Get-Pixels $size 0.18
    $gap = [math]::Max(1, (Get-Pixels $size 0.065))
    $block = 2 * $side + $gap
    $x = [float][math]::Floor(($size - $block) / 2)
    $y = [float][math]::Floor($front + ($bottom - $front - $block) / 2)
    for ($i = 0; $i -lt 4; $i++) {
        $cell = New-RoundedPath ($x + ($i % 2) * ($side + $gap)) ($y + [math]::Floor($i / 2) * ($side + $gap)) $side $side ($side * 0.27)
        Set-Filled $g $cell '#94600B' '#94600B' $y ($y + $block)
    }
    $g.Dispose()
    $memory = New-Object IO.MemoryStream
    $bitmap.Save($memory, [System.Drawing.Imaging.ImageFormat]::Png)
    $bitmap.Dispose()
    , $memory.ToArray()
}

$sizes = 16, 20, 24, 32, 40, 48, 64, 256
$images = @($sizes | ForEach-Object { , (Get-Png $_) })
if ($Preview) {
    New-Item -ItemType Directory -Force $Preview | Out-Null
    for ($i = 0; $i -lt $sizes.Count; $i++) { [IO.File]::WriteAllBytes((Join-Path $Preview "$($sizes[$i]).png"), [byte[]]$images[$i]) }
}
$file = New-Object IO.MemoryStream
$writer = New-Object IO.BinaryWriter $file
$writer.Write([uint16]0); $writer.Write([uint16]1); $writer.Write([uint16]$sizes.Count)
$offset = 6 + 16 * $sizes.Count
for ($i = 0; $i -lt $sizes.Count; $i++) {
    $side = [byte]($(if ($sizes[$i] -ge 256) { 0 } else { $sizes[$i] }))
    $writer.Write($side); $writer.Write($side); $writer.Write([byte]0); $writer.Write([byte]0)
    $writer.Write([uint16]1); $writer.Write([uint16]32)
    $writer.Write([int]$images[$i].Length); $writer.Write([int]$offset)
    $offset += $images[$i].Length
}
foreach ($image in $images) { $writer.Write([byte[]]$image) }
$writer.Flush()
[IO.File]::WriteAllBytes([IO.Path]::GetFullPath($Out), $file.ToArray())
"wrote $([IO.Path]::GetFullPath($Out)) ($($file.Length) bytes)"
