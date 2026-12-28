param(
    [string]$Source = (Join-Path $PSScriptRoot '..\assets\imguilens.png'),
    [string]$IconPng = (Join-Path $PSScriptRoot '..\assets\imguilens_icon.png'),
    [string]$IconIco = (Join-Path $PSScriptRoot '..\assets\imguilens.ico'),
    [string]$PreviewPng = ''
)

Add-Type -AssemblyName System.Drawing
$ErrorActionPreference = 'Stop'

$srcPath = (Resolve-Path $Source).Path
$IconPng = [System.IO.Path]::GetFullPath($IconPng)
$IconIco = [System.IO.Path]::GetFullPath($IconIco)
$src = [System.Drawing.Bitmap]::FromFile($srcPath)

$minX = $src.Width; $minY = $src.Height; $maxX = -1; $maxY = -1
for ($y = 0; $y -lt $src.Height; $y++) {
    for ($x = 0; $x -lt $src.Width; $x++) {
        if ($src.GetPixel($x, $y).A -gt 8) {
            if ($x -lt $minX) { $minX = $x }
            if ($x -gt $maxX) { $maxX = $x }
            if ($y -lt $minY) { $minY = $y }
            if ($y -gt $maxY) { $maxY = $y }
        }
    }
}
$logoW = $maxX - $minX + 1
$logoH = $maxY - $minY + 1

function New-RoundRectPath([single]$x, [single]$y, [single]$w, [single]$h, [single]$r) {
    $p = New-Object System.Drawing.Drawing2D.GraphicsPath
    $d = $r * 2
    $p.AddArc($x, $y, $d, $d, 180, 90)
    $p.AddArc($x + $w - $d, $y, $d, $d, 270, 90)
    $p.AddArc($x + $w - $d, $y + $h - $d, $d, $d, 0, 90)
    $p.AddArc($x, $y + $h - $d, $d, $d, 90, 90)
    $p.CloseFigure()
    return $p
}

$S = 1024
$master = New-Object System.Drawing.Bitmap $S, $S, ([System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
$g = [System.Drawing.Graphics]::FromImage($master)
$g.Clear([System.Drawing.Color]::Transparent)
$g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
$g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
$g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
$g.CompositingQuality = [System.Drawing.Drawing2D.CompositingQuality]::HighQuality
$g.CompositingMode = [System.Drawing.Drawing2D.CompositingMode]::SourceOver

$radius = [single]($S * 0.20)
$plate = New-RoundRectPath 0 0 $S $S $radius
$white = New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(255, 255, 255, 255))
$g.FillPath($white, $plate)

$targetW = $S * 0.73
$scale = $targetW / $logoW
$targetH = $logoH * $scale
$dx = [single](($S - $targetW) / 2.0)
$dy = [single](($S - $targetH) / 2.0)
$dest = New-Object System.Drawing.RectangleF $dx, $dy, ([single]$targetW), ([single]$targetH)
$srcRect = New-Object System.Drawing.RectangleF $minX, $minY, $logoW, $logoH
$g.DrawImage($src, $dest, $srcRect, [System.Drawing.GraphicsUnit]::Pixel)
$g.Dispose()
$master.Save($IconPng, [System.Drawing.Imaging.ImageFormat]::Png)

$sizes = @(16, 20, 24, 32, 40, 48, 64, 128, 256)
$pngs = @()
foreach ($sz in $sizes) {
    $bmp = New-Object System.Drawing.Bitmap $sz, $sz, ([System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $bg = [System.Drawing.Graphics]::FromImage($bmp)
    $bg.Clear([System.Drawing.Color]::Transparent)
    $bg.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
    $bg.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
    $bg.CompositingQuality = [System.Drawing.Drawing2D.CompositingQuality]::HighQuality
    $attr = New-Object System.Drawing.Imaging.ImageAttributes
    $attr.SetWrapMode([System.Drawing.Drawing2D.WrapMode]::TileFlipXY)
    $bg.DrawImage($master, (New-Object System.Drawing.Rectangle 0, 0, $sz, $sz), 0, 0, $S, $S, [System.Drawing.GraphicsUnit]::Pixel, $attr)
    $bg.Dispose()
    $ms = New-Object System.IO.MemoryStream
    $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
    $pngs += , ($ms.ToArray())
    $ms.Dispose(); $bmp.Dispose()
}
$ms = New-Object System.IO.MemoryStream
$bw = New-Object System.IO.BinaryWriter $ms
$bw.Write([UInt16]0); $bw.Write([UInt16]1); $bw.Write([UInt16]$sizes.Count)
$offset = 6 + 16 * $sizes.Count
for ($i = 0; $i -lt $sizes.Count; $i++) {
    $sz = $sizes[$i]
    $b = if ($sz -ge 256) { [byte]0 } else { [byte]$sz }
    $bw.Write($b); $bw.Write($b); $bw.Write([byte]0); $bw.Write([byte]0)
    $bw.Write([UInt16]1); $bw.Write([UInt16]32)
    $bw.Write([UInt32]$pngs[$i].Length); $bw.Write([UInt32]$offset)
    $offset += $pngs[$i].Length
}
for ($i = 0; $i -lt $sizes.Count; $i++) { $bw.Write($pngs[$i]) }
$bw.Flush()
[System.IO.File]::WriteAllBytes($IconIco, $ms.ToArray())
$bw.Dispose(); $ms.Dispose()

if ($PreviewPng) {
    $pv = New-Object System.Drawing.Bitmap 900, 420
    $pg = [System.Drawing.Graphics]::FromImage($pv)
    $pg.Clear([System.Drawing.Color]::FromArgb(30, 34, 42))
    $pg.FillRectangle((New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(236, 238, 242))), 450, 0, 450, 420)
    $x = 16
    foreach ($sz in 256, 64, 48, 32, 24, 16) {
        $bg = [System.Drawing.Graphics]::FromImage($pv)
        $bg.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
        $bg.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
        $bg.DrawImage($master, (New-Object System.Drawing.Rectangle $x, 20, $sz, $sz), 0, 0, $S, $S, [System.Drawing.GraphicsUnit]::Pixel)
        $bg.DrawImage($master, (New-Object System.Drawing.Rectangle (450 + $x), 20, $sz, $sz), 0, 0, $S, $S, [System.Drawing.GraphicsUnit]::Pixel)
        $x += $sz + 12
    }
    $pg.Dispose()
    $pv.Save([System.IO.Path]::GetFullPath($PreviewPng), [System.Drawing.Imaging.ImageFormat]::Png)
    $pv.Dispose()
}
$master.Dispose(); $src.Dispose()
"MASTER $IconPng"
"ICO    $IconIco ($($sizes -join ', '))"
