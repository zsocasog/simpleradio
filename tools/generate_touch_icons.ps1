# Rebuild the LCD's 4-bit alpha masks from the WebUI's Tabler symbols.
# Run with Windows PowerShell -STA. Only the generated header is used on-device.
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName PresentationCore, WindowsBase
$root = Split-Path $PSScriptRoot -Parent
[xml]$sprite = Get-Content -Raw -LiteralPath (Join-Path $root 'data/icons.svg')
$names = [ordered]@{
    Previous='player-skip-back'; Play='player-play'; Stop='player-stop'; Next='player-skip-forward'
    Stations='list'; Volume='volume'; Muted='volume-off'; Settings='settings'; Chevron='chevron-right'
    Minus='minus'; Plus='plus'; Check='check'; Meter='chart-bar'; Bulb='bulb'
}
$size = 28
$lines = [Collections.Generic.List[string]]::new()
$lines.Add('// Generated from data/icons.svg by tools/generate_touch_icons.ps1 (Tabler Icons).')
$lines.Add('#pragma once')
$lines.Add('#include <stdint.h>')
$lines.Add('namespace TouchIcons {')
$lines.Add("constexpr int Size = $size;")
$lines.Add('enum Icon { ' + ($names.Keys -join ', ') + ' };')
$lines.Add('constexpr uint8_t masks[][Size * Size / 2] = {')
$pen = [Windows.Media.Pen]::new([Windows.Media.Brushes]::White, 1.8)
$pen.StartLineCap = $pen.EndLineCap = [Windows.Media.PenLineCap]::Round
$pen.LineJoin = [Windows.Media.PenLineJoin]::Round
foreach ($key in $names.Keys) {
    $symbol = $sprite.svg.symbol | Where-Object { $_.id -eq $names[$key] }
    if (!$symbol) { throw "Missing icon $key" }
    $visual = [Windows.Media.DrawingVisual]::new()
    $draw = $visual.RenderOpen()
    $draw.PushTransform([Windows.Media.ScaleTransform]::new($size / 24, $size / 24))
    foreach ($shape in $symbol.ChildNodes) {
        switch ($shape.LocalName) {
            'path' { $draw.DrawGeometry($null, $pen, [Windows.Media.Geometry]::Parse($shape.d)) }
            'rect' {
                $box = [Windows.Rect]::new($shape.x, $shape.y, $shape.width, $shape.height)
                $draw.DrawRoundedRectangle($null, $pen, $box, $shape.rx, $shape.rx)
            }
            'circle' { $draw.DrawEllipse($null, $pen, [Windows.Point]::new($shape.cx, $shape.cy), $shape.r, $shape.r) }
            default { throw "Unsupported shape $($shape.LocalName)" }
        }
    }
    $draw.Pop()
    $draw.Close()
    $target = [Windows.Media.Imaging.RenderTargetBitmap]::new($size, $size, 96, 96, [Windows.Media.PixelFormats]::Pbgra32)
    $target.Render($visual)
    $pixels = [byte[]]::new($size * $size * 4)
    $target.CopyPixels($pixels, $size * 4, 0)
    $lines.Add("  { // $key")
    for ($y = 0; $y -lt $size; $y++) {
        $row = for ($x = 0; $x -lt $size; $x += 2) {
            $index = ($y * $size + $x) * 4 + 3
            '0x{0:x2}' -f (([int][Math]::Round($pixels[$index] / 17) -shl 4) -bor [int][Math]::Round($pixels[$index + 4] / 17))
        }
        $lines.Add('    ' + ($row -join ',') + ',')
    }
    $lines.Add('  },')
}
$lines.Add('};')
$lines.Add('}')
[IO.File]::WriteAllText((Join-Path $root 'src/display/touch_icon_data.h'), ($lines -join "`n") + "`n")
