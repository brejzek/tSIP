param(
    [string]$OutDir = "c:\Dev\tSIP\tsip_winui\Assets"
)

$ErrorActionPreference = "Stop"
Add-Type -AssemblyName System.Drawing

if (-not (Test-Path $OutDir)) {
    New-Item -ItemType Directory -Path $OutDir -Force | Out-Null
}

function New-CwsBitmap([int]$Size) {
    $bmp = New-Object System.Drawing.Bitmap($Size, $Size, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
    $g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
    $g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
    $g.Clear([System.Drawing.Color]::Transparent)

    $pad = [float]($Size * 0.06)
    $w = [float]($Size - 2 * $pad)
    $radius = [float]($Size * 0.22)

    # Rounded square path
    $path = New-Object System.Drawing.Drawing2D.GraphicsPath
    $d = $radius * 2
    $path.AddArc($pad, $pad, $d, $d, 180, 90)
    $path.AddArc($pad + $w - $d, $pad, $d, $d, 270, 90)
    $path.AddArc($pad + $w - $d, $pad + $w - $d, $d, $d, 0, 90)
    $path.AddArc($pad, $pad + $w - $d, $d, $d, 90, 90)
    $path.CloseFigure()

    $rect = New-Object System.Drawing.RectangleF($pad, $pad, $w, $w)
    $brush = New-Object System.Drawing.Drawing2D.LinearGradientBrush(
        $rect,
        [System.Drawing.Color]::FromArgb(255, 13, 68, 122),
        [System.Drawing.Color]::FromArgb(255, 29, 125, 216),
        45.0
    )
    $g.FillPath($brush, $path)

    # Subtle cyan inner border
    $penWidth = [Math]::Max(1.0, $Size * 0.035)
    $borderPen = New-Object System.Drawing.Pen([System.Drawing.Color]::FromArgb(140, 125, 211, 252), $penWidth)
    $g.DrawPath($borderPen, $path)

    # Signal arcs in top-right (VoIP / SIP wave)
    $arcPenW = [Math]::Max(1.5, $Size * 0.065)
    $arcPen = New-Object System.Drawing.Pen([System.Drawing.Color]::FromArgb(235, 125, 211, 252), $arcPenW)
    $arcPen.StartCap = [System.Drawing.Drawing2D.LineCap]::Round
    $arcPen.EndCap = [System.Drawing.Drawing2D.LineCap]::Round
    $cx = $Size * 0.56
    $cy = $Size * 0.44
    $r1 = $Size * 0.16
    $r2 = $Size * 0.27
    $g.DrawArc($arcPen, [float]($cx - $r1), [float]($cy - $r1), [float](2 * $r1), [float](2 * $r1), -80, 75)
    $g.DrawArc($arcPen, [float]($cx - $r2), [float]($cy - $r2), [float](2 * $r2), [float](2 * $r2), -82, 78)

    # Clean white telephone handset silhouette
    $phonePenW = [Math]::Max(2.0, $Size * 0.13)
    $phonePen = New-Object System.Drawing.Pen([System.Drawing.Color]::White, $phonePenW)
    $phonePen.StartCap = [System.Drawing.Drawing2D.LineCap]::Round
    $phonePen.EndCap = [System.Drawing.Drawing2D.LineCap]::Round

    $pts = @(
        (New-Object System.Drawing.PointF([float]($Size * 0.30), [float]($Size * 0.32))),
        (New-Object System.Drawing.PointF([float]($Size * 0.33), [float]($Size * 0.53))),
        (New-Object System.Drawing.PointF([float]($Size * 0.47), [float]($Size * 0.67))),
        (New-Object System.Drawing.PointF([float]($Size * 0.68), [float]($Size * 0.70)))
    )
    $g.DrawCurve($phonePen, $pts, 0.45)

    $phonePen.Dispose()
    $arcPen.Dispose()
    $borderPen.Dispose()
    $brush.Dispose()
    $path.Dispose()
    $g.Dispose()
    return $bmp
}

$sizes = @(16, 24, 32, 48, 64, 128, 256)
$pngFrames = @()

foreach ($sz in $sizes) {
    $bmp = New-CwsBitmap $sz
    $ms = New-Object System.IO.MemoryStream
    $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
    $bytes = $ms.ToArray()
    $pngFrames += [PSCustomObject]@{ Size = $sz; Data = $bytes }

    if ($sz -eq 32) {
        $bmp.Save((Join-Path $OutDir "cws_logo_32.png"), [System.Drawing.Imaging.ImageFormat]::Png)
    } elseif ($sz -eq 256) {
        $bmp.Save((Join-Path $OutDir "cws_logo_256.png"), [System.Drawing.Imaging.ImageFormat]::Png)
    }
    $ms.Dispose()
    $bmp.Dispose()
}

# Write multi-resolution PNG-in-ICO
$icoPath = Join-Path $OutDir "cws_logo.ico"
$fs = [System.IO.File]::Open($icoPath, [System.IO.FileMode]::Create, [System.IO.FileAccess]::Write)
$bw = New-Object System.IO.BinaryWriter($fs)

# ICONDIR header: reserved=0, type=1 (icon), count
$bw.Write([uint16]0)
$bw.Write([uint16]1)
$bw.Write([uint16]$pngFrames.Count)

$offset = 6 + 16 * $pngFrames.Count
foreach ($f in $pngFrames) {
    $wByte = if ($f.Size -ge 256) { [byte]0 } else { [byte]$f.Size }
    $bw.Write($wByte)                  # bWidth
    $bw.Write($wByte)                  # bHeight
    $bw.Write([byte]0)                 # bColorCount
    $bw.Write([byte]0)                 # bReserved
    $bw.Write([uint16]1)               # wPlanes
    $bw.Write([uint16]32)              # wBitCount
    $bw.Write([uint32]$f.Data.Length)  # dwBytesInRes
    $bw.Write([uint32]$offset)         # dwImageOffset
    $offset += $f.Data.Length
}
foreach ($f in $pngFrames) {
    $bw.Write($f.Data)
}
$bw.Flush()
$bw.Dispose()
$fs.Dispose()

Write-Output "Generated CWS icons in $OutDir"
