# render_console.ps1 - Convierte texto de consola (salida REAL capturada de un programa) en una imagen PNG
# con aspecto de terminal. No altera el contenido: solo pinta cada linea con un color segun su tipo.
#
# Uso: powershell -File render_console.ps1 -InFile salida.txt -OutFile captura.png -Title "titulo"
#        [-FirstLine 1] [-LastLine 40] [-MaxCols 150]
param(
    [Parameter(Mandatory)] [string]$InFile,
    [Parameter(Mandatory)] [string]$OutFile,
    [string]$Title = "Terminal",
    [int]$FirstLine = 1,
    [int]$LastLine = 100000,
    [int]$MaxCols = 150,
    [int]$FontSize = 13
)
Add-Type -AssemblyName System.Drawing

$all = [System.IO.File]::ReadAllLines($InFile, [System.Text.Encoding]::UTF8)
$end = [Math]::Min($LastLine, $all.Length)
$lines = @()
for ($i = $FirstLine - 1; $i -lt $end; $i++) {
    $l = $all[$i] -replace "`e\[[0-9;]*m", ""        # quita secuencias ANSI si las hubiera
    $l = $l.Replace("`t", "    ")
    if ($l.Length -gt $MaxCols) { $l = $l.Substring(0, $MaxCols - 1) + ">" }
    $lines += $l
}

function Pick-Color([string]$l) {
    if ($l -match '^\s*\[ OK \]')                         { return '#4ec9b0' }
    if ($l -match '^\s*\[FAIL\]')                         { return '#f14c4c' }
    if ($l -match '^==|^=====|RESULTADO')                 { return '#4fc1ff' }
    if ($l -match '^E \(|FALLO INYECTADO|DESCONECTADO|CORTE DE ALIMENTACION|\[ERROR') { return '#f14c4c' }
    if ($l -match 'RECUPERADO')                           { return '#d670d6' }
    if ($l -match '^W \(|\[OFFLINE\]|GUARDADO EN FLASH|Enlace con el receptor no disponible') { return '#e5c07b' }
    if ($l -match '^I \(.*task_sensor')                   { return '#7aa2f7' }
    if ($l -match '^I \(|CONECTADO|\[ONLINE')             { return '#6bd36b' }
    if ($l -match '\[SYNC')                               { return '#4fc1ff' }
    if ($l -match 'TEMP')                                 { return '#56d4dd' }
    if ($l -match 'ESTADO|BOOT')                          { return '#7aa2f7' }
    if ($l -match 'duplicado')                            { return '#808080' }
    return '#cccccc'
}

$font = New-Object System.Drawing.Font("Consolas", $FontSize, [System.Drawing.FontStyle]::Regular, [System.Drawing.GraphicsUnit]::Pixel)
$bmp0 = New-Object System.Drawing.Bitmap 10, 10
$g0 = [System.Drawing.Graphics]::FromImage($bmp0)
$fmt = [System.Drawing.StringFormat]::GenericTypographic
$fmt.FormatFlags = $fmt.FormatFlags -bor [System.Drawing.StringFormatFlags]::MeasureTrailingSpaces
$cw = $g0.MeasureString("MMMMMMMMMM", $font, 2000, $fmt).Width / 10
$lh = [Math]::Ceiling($font.Size * 1.32)

$maxLen = 60
foreach ($l in $lines) { if ($l.Length -gt $maxLen) { $maxLen = $l.Length } }
$padX = 16; $titleH = 34; $padY = 12
$W = [int]($padX * 2 + $cw * $maxLen)
$H = [int]($titleH + $padY * 2 + $lh * $lines.Count)

$bmp = New-Object System.Drawing.Bitmap $W, $H
$g = [System.Drawing.Graphics]::FromImage($bmp)
$g.SmoothingMode = 'AntiAlias'
$g.TextRenderingHint = [System.Drawing.Text.TextRenderingHint]::ClearTypeGridFit
$g.Clear([System.Drawing.ColorTranslator]::FromHtml('#0c0c0c'))

# barra de titulo
$bar = New-Object System.Drawing.SolidBrush ([System.Drawing.ColorTranslator]::FromHtml('#2b2b2b'))
$g.FillRectangle($bar, 0, 0, $W, $titleH)
foreach ($k in 0..2) {
    $col = @('#ff5f56', '#ffbd2e', '#27c93f')[$k]
    $b = New-Object System.Drawing.SolidBrush ([System.Drawing.ColorTranslator]::FromHtml($col))
    $g.FillEllipse($b, 14 + $k * 20, 11, 12, 12)
}
$tf = New-Object System.Drawing.Font("Segoe UI", 12, [System.Drawing.FontStyle]::Regular, [System.Drawing.GraphicsUnit]::Pixel)
$tb = New-Object System.Drawing.SolidBrush ([System.Drawing.ColorTranslator]::FromHtml('#d0d0d0'))
$g.DrawString($Title, $tf, $tb, 90, 9)

# texto
$y = $titleH + $padY
foreach ($l in $lines) {
    $brush = New-Object System.Drawing.SolidBrush ([System.Drawing.ColorTranslator]::FromHtml((Pick-Color $l)))
    $g.DrawString($l, $font, $brush, $padX, $y, $fmt)
    $y += $lh
}

$dir = Split-Path -Parent $OutFile
if ($dir -and -not (Test-Path $dir)) { New-Item -ItemType Directory -Force $dir | Out-Null }
$bmp.Save($OutFile, [System.Drawing.Imaging.ImageFormat]::Png)
$g.Dispose(); $bmp.Dispose(); $g0.Dispose(); $bmp0.Dispose()
Write-Output "OK $OutFile ($W x $H)"
