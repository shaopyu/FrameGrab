Add-Type -AssemblyName System.Drawing
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$resources = Join-Path $root 'resources'
New-Item -ItemType Directory -Force -Path $resources | Out-Null
$sizes = @(16, 24, 32, 48, 64, 128, 256)
$pngs = New-Object System.Collections.Generic.List[string]

foreach ($s in $sizes) {
    $bmp = [System.Drawing.Bitmap]::new($s, $s, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    try {
        $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
        $g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
        $g.Clear([System.Drawing.Color]::Transparent)

        $rect = [System.Drawing.RectangleF]::new(1, 1, $s - 2, $s - 2)
        $radius = [float][Math]::Max(2, $s * 0.20)
        $d = $radius * 2
        $path = [System.Drawing.Drawing2D.GraphicsPath]::new()
        try {
            $path.AddArc($rect.X, $rect.Y, $d, $d, 180, 90)
            $path.AddArc($rect.Right - $d, $rect.Y, $d, $d, 270, 90)
            $path.AddArc($rect.Right - $d, $rect.Bottom - $d, $d, $d, 0, 90)
            $path.AddArc($rect.X, $rect.Bottom - $d, $d, $d, 90, 90)
            $path.CloseFigure()
            $brush = [System.Drawing.Drawing2D.LinearGradientBrush]::new(
                $rect,
                [System.Drawing.Color]::FromArgb(255, 35, 119, 255),
                [System.Drawing.Color]::FromArgb(255, 20, 61, 189),
                45.0)
            try { $g.FillPath($brush, $path) } finally { $brush.Dispose() }
        } finally { $path.Dispose() }

        $penWidth = [float][Math]::Max(1, $s * 0.055)
        $pen = [System.Drawing.Pen]::new([System.Drawing.Color]::FromArgb(238, 255, 255, 255), $penWidth)
        try {
            $pen.StartCap = [System.Drawing.Drawing2D.LineCap]::Round
            $pen.EndCap = [System.Drawing.Drawing2D.LineCap]::Round
            $m = [float]($s * 0.23)
            $g.DrawRectangle($pen, $m, $m, $s - 2 * $m, $s - 2 * $m)
        } finally { $pen.Dispose() }

        $triangle = [System.Drawing.PointF[]]@(
            [System.Drawing.PointF]::new($s * 0.41, $s * 0.34),
            [System.Drawing.PointF]::new($s * 0.41, $s * 0.66),
            [System.Drawing.PointF]::new($s * 0.69, $s * 0.50)
        )
        $white = [System.Drawing.SolidBrush]::new([System.Drawing.Color]::White)
        try { $g.FillPolygon($white, $triangle) } finally { $white.Dispose() }
        $file = Join-Path $resources ("icon-$s.png")
        $bmp.Save($file, [System.Drawing.Imaging.ImageFormat]::Png)
        $pngs.Add($file)
    } finally {
        $g.Dispose()
        $bmp.Dispose()
    }
}

$datas = @($pngs | ForEach-Object { [System.IO.File]::ReadAllBytes($_) })
$out = Join-Path $resources 'app.ico'
$stream = [System.IO.File]::Create($out)
$writer = [System.IO.BinaryWriter]::new($stream)
try {
    $writer.Write([uint16]0)
    $writer.Write([uint16]1)
    $writer.Write([uint16]$sizes.Count)
    $offset = 6 + 16 * $sizes.Count
    for ($i = 0; $i -lt $sizes.Count; $i++) {
        $sz = $sizes[$i]
        $data = $datas[$i]
        $writer.Write([byte]$(if ($sz -ge 256) { 0 } else { $sz }))
        $writer.Write([byte]$(if ($sz -ge 256) { 0 } else { $sz }))
        $writer.Write([byte]0)
        $writer.Write([byte]0)
        $writer.Write([uint16]1)
        $writer.Write([uint16]32)
        $writer.Write([uint32]$data.Length)
        $writer.Write([uint32]$offset)
        $offset += $data.Length
    }
    foreach ($data in $datas) { $writer.Write($data) }
} finally {
    $writer.Dispose()
    $stream.Dispose()
}
Get-Item $out | Select-Object Name, Length

