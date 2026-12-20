# Original day/night emblem. No game assets or installed fonts are used.
# Emit PNG icon resources at native Windows shell and high-DPI sizes.
[CmdletBinding()]
param([Parameter(Mandatory)][string]$Path)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
$sizes = @(16,20,24,32,40,48,64,96,128,256)
$images = [Collections.Generic.List[byte[]]]::new()
foreach ($size in $sizes) {
    $bitmap = [Drawing.Bitmap]::new($size, $size)
    $canvas = [Drawing.Graphics]::FromImage($bitmap)
    $stream = [IO.MemoryStream]::new()
    $day = [Drawing.Drawing2D.GraphicsPath]::new()
    $ink = [Drawing.SolidBrush]::new([Drawing.Color]::FromArgb(19,24,34))
    $light = [Drawing.SolidBrush]::new([Drawing.Color]::FromArgb(255,250,230))
    $gold = [Drawing.SolidBrush]::new([Drawing.Color]::FromArgb(246,185,73))
    try {
        $canvas.SmoothingMode = [Drawing.Drawing2D.SmoothingMode]::AntiAlias
        $canvas.ScaleTransform($size / 256.0, $size / 256.0)
        $canvas.FillEllipse($ink,1,1,254,254)
        $canvas.FillEllipse($gold,8,8,240,240)
        $canvas.FillEllipse($ink,18,18,220,220)
        $day.AddArc(18,18,220,220,90,180)
        $day.AddBezier(128,18,32,86,224,170,128,238)
        $day.CloseFigure()
        $canvas.FillPath($light,$day)
        $canvas.FillEllipse($ink,54,108,62,62)
        $canvas.FillEllipse($light,71,96,55,55)
        $star = [Drawing.Point[]]@(
            [Drawing.Point]::new(172,52), [Drawing.Point]::new(183,95),
            [Drawing.Point]::new(216,106), [Drawing.Point]::new(183,117),
            [Drawing.Point]::new(172,160), [Drawing.Point]::new(161,117),
            [Drawing.Point]::new(128,106), [Drawing.Point]::new(161,95)
        )
        $canvas.FillPolygon($gold,$star)
        $bitmap.Save($stream, [Drawing.Imaging.ImageFormat]::Png)
        $images.Add($stream.ToArray())
    } finally {
        foreach ($resource in $gold,$light,$ink,$day,$stream,$canvas,$bitmap) { $resource.Dispose() }
    }
}
$writer = [IO.BinaryWriter]::new([IO.File]::Open($Path,[IO.FileMode]::CreateNew))
try {
    $writer.Write([uint16]0)
    $writer.Write([uint16]1)
    $writer.Write([uint16]$images.Count)
    $offset = 6 + 16 * $images.Count
    for ($i=0; $i -lt $images.Count; $i++) {
        $dim = [byte]($sizes[$i] % 256)
        $writer.Write($dim)
        $writer.Write($dim)
        $writer.Write([uint16]0)
        $writer.Write([uint16]1)
        $writer.Write([uint16]32)
        $writer.Write([uint32]$images[$i].Length)
        $writer.Write([uint32]$offset)
        $offset += $images[$i].Length
    }
    foreach ($image in $images) { $writer.Write($image) }
} finally { $writer.Dispose() }
