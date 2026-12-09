param(
    [string]$SourcePath = (Join-Path (Split-Path -Parent $PSScriptRoot) 'resources\logo-source.png')
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
$root = Split-Path -Parent $PSScriptRoot
$sourcePath = [IO.Path]::GetFullPath($SourcePath)
if (!(Test-Path $sourcePath)) { throw "Logo source not found: $sourcePath" }
$iconsDir = Join-Path $root 'resources\icons'
New-Item -ItemType Directory -Force -Path $iconsDir | Out-Null

$sizes = @(16, 20, 24, 32, 40, 48, 64, 72, 96, 128, 144, 180, 192, 256, 384, 512, 1024, 2048)
$source = [System.Drawing.Image]::FromFile($sourcePath)
$pngFiles = @{}
try {
    foreach ($size in $sizes) {
        $bitmap = [System.Drawing.Bitmap]::new($size, $size, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
        try {
            $bitmap.SetResolution(96, 96)
            $graphics = [System.Drawing.Graphics]::FromImage($bitmap)
            try {
                $graphics.Clear([System.Drawing.Color]::Transparent)
                $graphics.CompositingMode = [System.Drawing.Drawing2D.CompositingMode]::SourceOver
                $graphics.CompositingQuality = [System.Drawing.Drawing2D.CompositingQuality]::HighQuality
                $graphics.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
                $graphics.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
                $graphics.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::HighQuality
                $graphics.DrawImage($source, [System.Drawing.Rectangle]::new(0, 0, $size, $size))
            } finally {
                $graphics.Dispose()
            }
            $path = Join-Path $iconsDir ("FrameGrab-{0}.png" -f $size)
            $bitmap.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
            $pngFiles[$size] = $path
        } finally {
            $bitmap.Dispose()
        }
    }
} finally {
    $source.Dispose()
}

$icoSizes = @(16, 20, 24, 32, 40, 48, 64, 96, 128, 256)
$icoPath = Join-Path $iconsDir 'FrameGrab.ico'
$stream = [IO.File]::Create($icoPath)
$writer = [IO.BinaryWriter]::new($stream)
try {
    $writer.Write([uint16]0)
    $writer.Write([uint16]1)
    $writer.Write([uint16]$icoSizes.Count)
    $offset = 6 + 16 * $icoSizes.Count
    $payloads = @()
    foreach ($size in $icoSizes) {
        $payload = [IO.File]::ReadAllBytes($pngFiles[$size])
        $payloads += ,$payload
        $writer.Write([byte]$(if ($size -ge 256) { 0 } else { $size }))
        $writer.Write([byte]$(if ($size -ge 256) { 0 } else { $size }))
        $writer.Write([byte]0)
        $writer.Write([byte]0)
        $writer.Write([uint16]1)
        $writer.Write([uint16]32)
        $writer.Write([uint32]$payload.Length)
        $writer.Write([uint32]$offset)
        $offset += $payload.Length
    }
    foreach ($payload in $payloads) { $writer.Write($payload) }
} finally {
    $writer.Dispose()
    $stream.Dispose()
}
Copy-Item -LiteralPath $icoPath -Destination (Join-Path $root 'resources\app.ico') -Force
Get-ChildItem $iconsDir -File | Sort-Object Name | Select-Object Name, Length
