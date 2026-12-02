param([string]$Only = '')
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
$root = $PSScriptRoot
$out = Join-Path $root 'source/pics'
$jobs = @(
    @{File='chameleon-nine.png'; Name='bomber_chameleon.png'; Columns=9; Edges=@(0,220,431,645,858,1068,1280,1492,1730,1983)},
    @{File='gnu-draft.png'; Name='bomber_gnu.png'; Columns=10},
    @{File='wilber-draft.png'; Name='bomber_wilber.png'; Columns=10},
    @{File='fedora-draft.png'; Name='bomber_fedora.png'; Columns=8},
    @{File='mandrake-draft.png'; Name='bomber_mandrake.png'; Columns=10}
)
foreach ($job in $jobs) {
    if ($Only -and $job.Name -ne $Only) { continue }
    $source = [System.Drawing.Bitmap]::FromFile((Join-Path $root "art-source/$($job.File)"))
    $atlas = [System.Drawing.Bitmap]::new(400, 240, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $graphics = [System.Drawing.Graphics]::FromImage($atlas)
    $graphics.Clear([System.Drawing.Color]::Transparent)
    $graphics.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
    $graphics.CompositingMode = [System.Drawing.Drawing2D.CompositingMode]::SourceCopy
    for ($row = 0; $row -lt 4; $row++) {
        # Source sheets are front/right/back/left; game uses down/left/up/right.
        $sourceRow = @(0,3,2,1)[$row]
        for ($frame = 0; $frame -lt 10; $frame++) {
            # Reuse walk poses for missing frame slots; frame 9 is also the
            # corpse pose. Do not invent art or sample a neighbouring row.
            $index = if ($frame -lt $job.Columns) { $frame } else { 0 }
            $left = [int][Math]::Floor($index * $source.Width / $job.Columns)
            $right = [int][Math]::Floor(($index + 1) * $source.Width / $job.Columns)
            if ($job.Edges) { $left=$job.Edges[$index]; $right=$job.Edges[$index+1] }
            $top = [int][Math]::Floor($sourceRow * $source.Height / 4)
            $bottom = [int][Math]::Floor(($sourceRow + 1) * $source.Height / 4)
            $xmin=$right; $xmax=$left; $ymin=$bottom; $ymax=$top
            for ($y=$top; $y -lt $bottom; $y++) {
                for ($x=$left; $x -lt $right; $x++) {
                    if ($source.GetPixel($x,$y).A -gt 32) {
                        $xmin=[Math]::Min($xmin,$x); $xmax=[Math]::Max($xmax,$x)
                        $ymin=[Math]::Min($ymin,$y); $ymax=[Math]::Max($ymax,$y)
                    }
                }
            }
            if ($xmax -le $xmin -or $ymax -le $ymin) { throw "Empty frame $($job.Name) row $row frame $frame" }
            $src = [System.Drawing.Rectangle]::new($xmin, $ymin, $xmax-$xmin+1, $ymax-$ymin+1)
            $scale=[Math]::Min(38.0/$src.Width,58.0/$src.Height)
            $width=[Math]::Max(1,[int][Math]::Round($src.Width*$scale))
            $height=[Math]::Max(1,[int][Math]::Round($src.Height*$scale))
            $dst = [System.Drawing.Rectangle]::new(($frame*40+[int]((40-$width)/2)), ($row*60+59-$height), $width, $height)
            $graphics.DrawImage($source, $dst, $src, [System.Drawing.GraphicsUnit]::Pixel)
        }
    }
    $graphics.Dispose()
    $atlas.Save((Join-Path $out $job.Name), [System.Drawing.Imaging.ImageFormat]::Png)
    $atlas.Dispose(); $source.Dispose()
    Write-Output "Assembled $($job.Name)"
}
