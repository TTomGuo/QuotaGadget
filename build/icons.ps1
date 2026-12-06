# Supersample the small gauge and jewel. GDI+ antialiases the large frame at native resolution.
using namespace System.Drawing
using namespace System.Drawing.Drawing2D
using namespace System.Drawing.Imaging
using namespace System.IO

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
$assets = Join-Path (Split-Path $PSScriptRoot) 'resources\Assets'

function New-StarPath {
    $path = [GraphicsPath]::new()
    $path.StartFigure()
    $path.AddBezier(148.367,34.0469, 147.823,42.7713, 144.45,47.3719, 138.247,47.8485)
    $path.AddLine(138.247,47.8485, 138.247,49.6891)
    $path.AddBezier(138.247,49.6891, 144.45,50.1657, 147.823,54.7663, 148.367,63.4907)
    $path.AddLine(148.367,63.4907, 150.208,63.4907)
    $path.AddBezier(150.208,63.4907, 150.752,54.7663, 154.126,50.1657, 160.329,49.6891)
    $path.AddLine(160.329,49.6891, 160.329,47.8485)
    $path.AddBezier(160.329,47.8485, 154.126,47.3719, 150.752,42.7713, 150.208,34.0469)
    $path.AddLine(150.208,34.0469, 148.367,34.0469)
    $path.CloseFigure()
    $scale = 1.54
    $matrix = [Matrix]::new($scale, 0, 0, $scale, (50 - 149.288 * $scale), (51 - 48.769 * $scale))
    $path.Transform($matrix)
    $matrix.Dispose()
    return $path
}
function New-IconFrame([int]$size, [string]$kind) {
    $pixels = if ($size -eq 256) { $size } else { $size * 4 }
    $hi = [Bitmap]::new($pixels, $pixels, [PixelFormat]::Format32bppPArgb)
    $g = [Graphics]::FromImage($hi)
    $g.SmoothingMode = [SmoothingMode]::AntiAlias
    $g.ScaleTransform($pixels / 100.0, $pixels / 100.0)
    if ($kind -eq 'Gadget') {
        $tile = [GraphicsPath]::new()
        $tile.AddArc(1,1,43,43,180,90)
        $tile.AddArc(56,1,43,43,270,90)
        $tile.AddArc(56,56,43,43,0,90)
        $tile.AddArc(1,56,43,43,90,90)
        $tile.CloseFigure()
        $background = [LinearGradientBrush]::new([Rectangle]::new(0,0,100,100),
            [ColorTranslator]::FromHtml('#253149'), [ColorTranslator]::FromHtml('#141821'), 65.0)
        $g.FillPath($background, $tile)
        $background.Dispose()
        $tile.Dispose()
    }
    $light = $kind -eq 'TrayLight'
    $ink = [Color]::White
    $track = [Color]::FromArgb(46,255,255,255)
    $colors = @('#2563EB', '#38BDF8', '#BAE6FD')
    if ($light) {
        $ink = if ($size -eq 16) { [ColorTranslator]::FromHtml('#0B1536') } else { [ColorTranslator]::FromHtml('#003CFF') }
        $track = [Color]::FromArgb(46,15,23,42)
        $colors = @('#003CFF', '#0284C7')
    }
    $bounds = if ($kind -eq 'Gadget') { [RectangleF]::new(15,15,70,70) } else { [RectangleF]::new(8,8,84,84) }
    $gradient = [LinearGradientBrush]::new([Rectangle]::new(0,0,100,100), [Color]::Blue, [Color]::Cyan, 0.0)
    $blend = [ColorBlend]::new($colors.Count)
    $blend.Colors = [Color[]]($colors | ForEach-Object { [ColorTranslator]::FromHtml($_) })
    $blend.Positions = if ($light) { [single[]]@(0,1) } else { [single[]]@(0,0.55,1) }
    $gradient.InterpolationColors = $blend
    $width = if ($kind -eq 'Gadget') { 7.0 } else { 9.0 }
    $rail = [Pen]::new($track, $width)
    $progress = [Pen]::new($gradient, $width)
    $rail.StartCap = $rail.EndCap = $progress.StartCap = $progress.EndCap = [LineCap]::Round
    $g.DrawArc($rail, $bounds, 135.0, 270.0)
    $g.DrawArc($progress, $bounds, 135.0, 202.5)
    $star = New-StarPath
    $fill = [SolidBrush]::new($ink)
    $g.FillPath($fill, $star)
    $fill.Dispose()
    $star.Dispose()
    $progress.Dispose()
    $rail.Dispose()
    $gradient.Dispose()
    $g.Dispose()

    $lo = [Bitmap]::new($size, $size, [PixelFormat]::Format32bppArgb)
    $down = [Graphics]::FromImage($lo)
    $down.InterpolationMode = [InterpolationMode]::HighQualityBicubic
    $down.PixelOffsetMode = [PixelOffsetMode]::Half
    $down.DrawImage($hi, [Rectangle]::new(0,0,$size,$size), 0,0,$pixels,$pixels, [GraphicsUnit]::Pixel)
    $down.Dispose()
    $hi.Dispose()
    return $lo
}

foreach ($kind in 'Gadget','TrayDark','TrayLight') {
    $sizes = if ($kind -eq 'Gadget') { @(16, 24, 32, 48, 256) } else { @(16, 24, 32, 48) }
    $stream = [MemoryStream]::new()
    $writer = [BinaryWriter]::new($stream)
    $writer.Write([uint16]0)
    $writer.Write([uint16]1)
    $writer.Write([uint16]$sizes.Count)
    $offset = 6 + 16 * $sizes.Count
    $frames = foreach ($size in $sizes) {
        $bitmap = New-IconFrame $size $kind
        $payload = [MemoryStream]::new()
        $bitmap.Save($payload, [ImageFormat]::Png)
        $bitmap.Dispose()
        $frame = $payload.ToArray()
        $payload.Dispose()
        $writer.Write([byte]($size % 256))
        $writer.Write([byte]($size % 256))
        $writer.Write([uint16]0)
        $writer.Write([uint16]1)
        $writer.Write([uint16]32)
        $writer.Write([uint32]$frame.Length)
        $writer.Write([uint32]$offset)
        $offset += $frame.Length
        ,$frame
    }
    foreach ($frame in $frames) { $writer.Write([byte[]]$frame) }
    $data = $stream.ToArray()
    $writer.Dispose()
    $stream.Dispose()
    $path = Join-Path $assets "$kind.ico"
    if (!(Test-Path -LiteralPath $path) -or
        [Convert]::ToBase64String([File]::ReadAllBytes($path)) -cne [Convert]::ToBase64String($data)) {
        [File]::WriteAllBytes($path, $data)
    }
}
