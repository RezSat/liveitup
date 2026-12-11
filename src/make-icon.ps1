param([Parameter(Mandatory=$true)][string]$Output)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
$images = @()
foreach ($size in @(16,32,48,256)) {
    $bitmap = New-Object Drawing.Bitmap $size,$size,([Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $graphics = [Drawing.Graphics]::FromImage($bitmap)
    $graphics.SmoothingMode = [Drawing.Drawing2D.SmoothingMode]::AntiAlias
    $graphics.ScaleTransform($size/256.0,$size/256.0)
    $background = New-Object Drawing.SolidBrush ([Drawing.ColorTranslator]::FromHtml('#111827'))
    $mint = New-Object Drawing.SolidBrush ([Drawing.ColorTranslator]::FromHtml('#60E6BD'))
    $white = New-Object Drawing.Pen ([Drawing.ColorTranslator]::FromHtml('#E8F3F5')),12
    $white.StartCap = $white.EndCap = [Drawing.Drawing2D.LineCap]::Round
    function Rounded([float]$x,[float]$y,[float]$w,[float]$h,[float]$r) {
        $path = New-Object Drawing.Drawing2D.GraphicsPath
        $d=2*$r
        $path.AddArc($x,$y,$d,$d,180,90)
        $path.AddArc(($x+$w-$d),$y,$d,$d,270,90)
        $path.AddArc(($x+$w-$d),($y+$h-$d),$d,$d,0,90)
        $path.AddArc($x,($y+$h-$d),$d,$d,90,90)
        $path.CloseFigure()
        return $path
    }
    $outer=Rounded 10 10 236 236 48
    $screen=Rounded 42 53 172 120 16
    $graphics.FillPath($background,$outer)
    $graphics.DrawPath($white,$screen)
    $points=[Drawing.PointF[]]@((New-Object Drawing.PointF 106,84),(New-Object Drawing.PointF 161,113),(New-Object Drawing.PointF 106,142))
    $graphics.FillPolygon($mint,$points)
    $graphics.DrawLine($white,128,173,128,199)
    $graphics.DrawLine($white,88,199,168,199)
    $stream=New-Object IO.MemoryStream
    $bitmap.Save($stream,[Drawing.Imaging.ImageFormat]::Png)
    $images+= [pscustomobject]@{Size=$size;Bytes=$stream.ToArray()}
    $stream.Dispose(); $outer.Dispose(); $screen.Dispose(); $white.Dispose()
    $mint.Dispose(); $background.Dispose(); $graphics.Dispose(); $bitmap.Dispose()
}
$writer=New-Object IO.BinaryWriter ([IO.File]::Create($Output))
try {
    $writer.Write([uint16]0); $writer.Write([uint16]1); $writer.Write([uint16]$images.Count)
    $offset=6+16*$images.Count
    foreach($image in $images) {
        $dimension=[byte]($image.Size % 256)
        $writer.Write($dimension); $writer.Write($dimension)
        $writer.Write([byte]0); $writer.Write([byte]0)
        $writer.Write([uint16]1); $writer.Write([uint16]32)
        $writer.Write([uint32]$image.Bytes.Length); $writer.Write([uint32]$offset)
        $offset+=$image.Bytes.Length
    }
    foreach($image in $images) { $writer.Write([byte[]]$image.Bytes) }
} finally { $writer.Dispose() }
