# build_memoria.ps1 - Genera la memoria (docx + pdf) con Word a partir de memoria_contenido.md
# con el estilo de la plantilla de Proyectos (Merriweather, portada EPSC, indice con puntos).
# Este fichero es ASCII a proposito: todo el texto en espanol vive en memoria_contenido.md (UTF-8).
#
# Uso: powershell -ExecutionPolicy Bypass -File docs\fuente\build_memoria.ps1
# Por defecto escribe la memoria final (docx + pdf) en la carpeta docs\.
param(
    [string]$Content = "$PSScriptRoot\memoria_contenido.md",
    [string]$OutBase = [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot "..\Memoria Pr$([char]0xE1)ctica 2 - STF (generada)")),
    [switch]$InlineCover      # portada con imagenes en linea (para importar en Google Docs)
)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot

# ---------- fuentes (solo para esta sesion de Windows; no se instalan) ----------
Add-Type -Namespace Win -Name Gdi -MemberDefinition @'
[System.Runtime.InteropServices.DllImport("gdi32.dll", CharSet=System.Runtime.InteropServices.CharSet.Unicode)]
public static extern int AddFontResource(string file);
[System.Runtime.InteropServices.DllImport("gdi32.dll", CharSet=System.Runtime.InteropServices.CharSet.Unicode)]
public static extern bool RemoveFontResource(string file);
'@
$fontFiles = Get-ChildItem "$root\assets\fonts\*.ttf" | ForEach-Object { $_.FullName }
foreach ($f in $fontFiles) { [void][Win.Gdi]::AddFontResource($f) }

function RGBc([int]$r, [int]$g, [int]$b) { return $r + $g * 256 + $b * 65536 }
$INDIGO = RGBc 60 65 143
$TEAL   = RGBc 0 183 171
$GREY   = RGBc 68 68 68
$LIGHT  = RGBc 238 240 250
$CODEBG = RGBc 243 244 248
$NOTEBG = RGBc 230 247 245
$LINE   = RGBc 205 210 230
# Todo el documento usa Merriweather, tamano 11 (titulos de apartado y portada, mayores).
$BODY = 'Merriweather'; $HF = 'Merriweather'; $MONO = 'Merriweather'
$SZ = 11

$word = New-Object -ComObject Word.Application
$word.Visible = $false
$word.DisplayAlerts = 0
$doc = $word.Documents.Add()
$sel = $word.Selection

# ---------- pagina (Letter, como la plantilla) ----------
$ps = $doc.PageSetup
$ps.PageWidth = 612; $ps.PageHeight = 792
$ps.LeftMargin = 56.7; $ps.RightMargin = 42.5; $ps.TopMargin = 66; $ps.BottomMargin = 57
$ps.HeaderDistance = 28; $ps.FooterDistance = 28
$ps.DifferentFirstPageHeaderFooter = -1
$textWidth = $ps.PageWidth - $ps.LeftMargin - $ps.RightMargin

# ---------- estilos ----------
function Set-Style([int]$id, $font, $size, $bold, $italic, $color, $before, $after) {
    $s = $doc.Styles.Item($id)
    $s.Font.Name = $font; $s.Font.Size = $size; $s.Font.Bold = $bold; $s.Font.Italic = $italic; $s.Font.Color = $color
    $s.ParagraphFormat.SpaceBefore = $before; $s.ParagraphFormat.SpaceAfter = $after
    return $s
}
$n = Set-Style -1 $BODY $SZ 0 0 0 0 6
$n.ParagraphFormat.LineSpacingRule = 5; $n.ParagraphFormat.LineSpacing = $word.LinesToPoints(1.15)
$n.ParagraphFormat.Alignment = 0
$h1 = Set-Style -2 $BODY 14 0 0 0 22 8;  $h1.ParagraphFormat.KeepWithNext = -1
$h2 = Set-Style -3 $BODY $SZ 1 0 $INDIGO 14 5; $h2.ParagraphFormat.KeepWithNext = -1
$h3 = Set-Style -4 $BODY $SZ 0 1 $GREY 10 4; $h3.ParagraphFormat.KeepWithNext = -1
$cap = Set-Style -35 $BODY $SZ 0 0 $GREY 3 12; $cap.ParagraphFormat.Alignment = 1
$lb = Set-Style -49 $BODY $SZ 0 0 0 0 3
$toc1 = Set-Style -20 $BODY $SZ 1 0 $INDIGO 6 3
$toc2 = Set-Style -21 $BODY $SZ 0 0 0 0 3; $toc2.ParagraphFormat.LeftIndent = 14
$hdr = $doc.Styles.Item(-32); $hdr.Font.Name = $HF
$ftr = $doc.Styles.Item(-33); $ftr.Font.Name = $HF

# ---------- cabecera y pie ----------
$sec = $doc.Sections.Item(1)
$h = $sec.Headers.Item(1).Range      # primary
$h.Text = "Pr" + [char]0x00E1 + "ctica 2 - Sistemas Tolerantes a Fallos"
$h.Font.Name = $HF; $h.Font.Size = $SZ; $h.Font.Bold = 1; $h.Font.Color = $INDIGO
$h.ParagraphFormat.Alignment = 2
$f = $sec.Footers.Item(1).Range
$f.Text = ""
[void]$f.Fields.Add($f, 33)          # PAGE
$f = $sec.Footers.Item(1).Range
$f.Font.Name = $HF; $f.Font.Size = $SZ; $f.Font.Bold = 1; $f.Font.Color = $INDIGO
$f.ParagraphFormat.Alignment = 1

# ---------- helpers de escritura ----------
$script:baseSize = $SZ
function Type-Rich([string]$text) {
    # **negrita**, *cursiva*, `codigo`
    $parts = [regex]::Split($text, '(\*\*[^*]+\*\*|`[^`]+`|\*[^*\s][^*]*\*)')
    foreach ($p in $parts) {
        if ($p -eq '') { continue }
        if ($p.StartsWith('**')) { $sel.Font.Bold = 1; $sel.TypeText($p.Substring(2, $p.Length - 4)); $sel.Font.Bold = 0 }
        elseif ($p.StartsWith('`')) {
            $sel.Font.Name = $MONO; $sel.Font.Size = [single]$script:baseSize
            $sel.TypeText($p.Substring(1, $p.Length - 2))
            $sel.Font.Name = $BODY; $sel.Font.Size = [single]$script:baseSize
        }
        elseif ($p.StartsWith('*') -and $p.Length -gt 2) { $sel.Font.Italic = 1; $sel.TypeText($p.Substring(1, $p.Length - 2)); $sel.Font.Italic = 0 }
        else { $sel.TypeText($p) }
    }
}
function New-Para([int]$style) { $sel.Style = $doc.Styles.Item($style) }
function End-Para { $sel.TypeParagraph() }

function Add-Picture([string]$path, [double]$cm) {
    $full = if ([System.IO.Path]::IsPathRooted($path)) { $path } else { Join-Path $root $path }
    if (-not (Test-Path $full)) { throw "No existe la imagen $full" }
    New-Para -1
    $sel.ParagraphFormat.Alignment = 1; $sel.ParagraphFormat.KeepWithNext = -1; $sel.ParagraphFormat.SpaceAfter = 2
    $pic = $doc.InlineShapes.AddPicture($full, $false, $true, $sel.Range)
    $pic.LockAspectRatio = -1
    $w = [Math]::Min($cm * 28.3465, $textWidth)
    $pic.Width = $w
    $sel.EndKey(5) | Out-Null          # fin de linea
    End-Para
    $sel.ParagraphFormat.Alignment = 0; $sel.ParagraphFormat.KeepWithNext = 0
}

$script:figN = 0; $script:tabN = 0
function Add-Caption([string]$kind, [string]$text, [bool]$keepNext) {
    New-Para -35
    $sel.ParagraphFormat.KeepWithNext = [int]$(if ($keepNext) { -1 } else { 0 })
    $sel.Font.Bold = 1; $sel.TypeText($kind + " ");
    if ($kind -eq 'Figura') { $script:figN++; $sel.TypeText("$($script:figN). ") } else { $script:tabN++; $sel.TypeText("$($script:tabN). ") }
    $sel.Font.Bold = 0
    Type-Rich $text
    End-Para
}

function Add-Table($rows) {
    $script:baseSize = $SZ
    $nr = $rows.Count; $nc = $rows[0].Count
    New-Para -1
    $rng = $sel.Range
    $t = $doc.Tables.Add($rng, $nr, $nc)
    $t.Range.Font.Name = $BODY; $t.Range.Font.Size = $SZ
    $t.Range.ParagraphFormat.SpaceAfter = 0; $t.Range.ParagraphFormat.SpaceBefore = 0
    $t.Range.ParagraphFormat.LineSpacingRule = 0
    $t.Range.ParagraphFormat.Alignment = 0
    $t.TopPadding = 3; $t.BottomPadding = 3; $t.LeftPadding = 5; $t.RightPadding = 5
    $t.Borders.Enable = -1
    foreach ($b in -1,-2,-3,-4,-5,-6) { $t.Borders.Item($b).LineStyle = 1; $t.Borders.Item($b).Color = $LINE }
    $t.AllowAutoFit = $false
    $t.PreferredWidthType = 3; $t.PreferredWidth = $textWidth
    for ($r = 0; $r -lt $nr; $r++) {
        for ($c = 0; $c -lt $nc; $c++) {
            $cell = $t.Cell($r + 1, $c + 1)
            $cell.Range.Select()
            $sel.Collapse(1)
            Type-Rich $rows[$r][$c]
        }
    }
    # cabecera
    $hr = $t.Rows.Item(1)
    $hr.Range.Font.Bold = 1; $hr.Range.Font.Color = 16777215
    $hr.Shading.BackgroundPatternColor = $INDIGO
    $hr.HeadingFormat = -1
    for ($r = 2; $r -le $nr; $r++) { if ($r % 2 -eq 1) { $t.Rows.Item($r).Shading.BackgroundPatternColor = $LIGHT } }
    $t.Rows.AllowBreakAcrossPages = 0
    # ancho de columnas proporcional al contenido (mas ancho para textos largos)
    $max = @(); for ($c = 0; $c -lt $nc; $c++) { $m = 4; for ($r = 0; $r -lt $nr; $r++) { $l = ($rows[$r][$c] -replace '[*`]', '').Length; if ($l -gt $m) { $m = [Math]::Min($l, 70) } }; $max += $m }
    $sum = ($max | Measure-Object -Sum).Sum
    $minw = @(); for ($c = 0; $c -lt $nc; $c++) { $lw = 3; for ($r = 0; $r -lt $nr; $r++) { foreach ($wd in ($rows[$r][$c] -replace '[*`]', '') -split '\s+') { if ($wd.Length -gt $lw) { $lw = $wd.Length } } }; $minw += ($lw * 7.2 + 14) }
    $free = $textWidth - ($minw | Measure-Object -Sum).Sum; if ($free -lt 0) { $free = 0 }
    for ($c = 0; $c -lt $nc; $c++) { $t.Columns.Item($c + 1).Width = $minw[$c] + $free * $max[$c] / $sum }
    $tot = 0; for ($c = 1; $c -le $nc; $c++) { $tot += $t.Columns.Item($c).Width }
    Write-Host ("tabla " + ($script:tabN) + ": ancho total " + [int]$tot + " de " + [int]$textWidth + " pt; minw=" + ($minw -join ","))
    if ($tot -gt $textWidth + 1) { for ($c = 1; $c -le $nc; $c++) { $t.Columns.Item($c).Width = $t.Columns.Item($c).Width * $textWidth / $tot } }
    $sel.EndKey(6) | Out-Null          # fin del documento
    New-Para -1
    $sel.Font.Reset()
    New-Para -1; $sel.Font.Size = 4; $sel.ParagraphFormat.SpaceAfter = 0; End-Para; $sel.Font.Reset()
    $script:baseSize = $SZ
}

function Add-Code([string[]]$lines) {
    New-Para -1
    $sel.ParagraphFormat.Shading.BackgroundPatternColor = $CODEBG
    $sel.ParagraphFormat.LeftIndent = 6; $sel.ParagraphFormat.RightIndent = 6
    $sel.ParagraphFormat.LineSpacingRule = 0; $sel.ParagraphFormat.SpaceAfter = 8
    $sel.ParagraphFormat.KeepTogether = -1
    $sel.Font.Name = $MONO; $sel.Font.Size = $SZ
    $sel.TypeText(($lines -join [string][char]11))
    End-Para
    $sel.ParagraphFormat.Shading.BackgroundPatternColor = -16777216
    $sel.ParagraphFormat.LeftIndent = 0; $sel.ParagraphFormat.RightIndent = 0
    $sel.Font.Name = $BODY; $sel.Font.Size = $SZ
}

function Add-Note([string]$text) {
    New-Para -1
    $sel.ParagraphFormat.Shading.BackgroundPatternColor = $NOTEBG
    $sel.ParagraphFormat.LeftIndent = 8; $sel.ParagraphFormat.RightIndent = 8; $sel.ParagraphFormat.SpaceAfter = 10
    $sel.ParagraphFormat.Borders.Item(-2).LineStyle = 1; $sel.ParagraphFormat.Borders.Item(-2).LineWidth = 24; $sel.ParagraphFormat.Borders.Item(-2).Color = $TEAL
    $script:baseSize = $SZ
    $sel.Font.Size = $SZ
    Type-Rich $text
    End-Para
    $sel.ParagraphFormat.Shading.BackgroundPatternColor = -16777216
    $sel.ParagraphFormat.Borders.Item(-2).LineStyle = 0
    $sel.ParagraphFormat.LeftIndent = 0; $sel.ParagraphFormat.RightIndent = 0
    $sel.Font.Size = $SZ
    $script:baseSize = $SZ
}

# ---------- PORTADA ----------
function Cover-Text([string]$t, [double]$size, [bool]$bold, [int]$color, [int]$align, [double]$before, [double]$after) {
    New-Para -1
    $sel.ParagraphFormat.Alignment = $align; $sel.ParagraphFormat.SpaceBefore = $before; $sel.ParagraphFormat.SpaceAfter = $after
    $sel.Font.Name = $BODY; $sel.Font.Size = $size; $sel.Font.Bold = [int]$bold; $sel.Font.Color = $color
    $sel.TypeText($t); End-Para
}
$ac = [char]0x00E1; $ic = [char]0x00ED; $ue = [char]0x00FA; $ge = [char]0x00E1; $ni = [char]0x00F1
function Add-CoverShape([string]$file, [double]$leftCm, [double]$topCm, [double]$wCm, [double]$hCm) {
    $s = $doc.Shapes.AddPicture("$root\assets\$file", $false, $true, $leftCm * 28.3465, $topCm * 28.3465, $wCm * 28.3465, $hCm * 28.3465, $doc.Paragraphs.Item(1).Range)
    $s.WrapFormat.Type = 5                       # detras del texto
    $s.RelativeHorizontalPosition = 1; $s.RelativeVerticalPosition = 1
    $s.Left = $leftCm * 28.3465; $s.Top = $topCm * 28.3465
    $s.LockAspectRatio = -1
}
function Add-InlinePic([string]$file, [double]$wCm, [int]$align, [double]$after) {
    New-Para -1
    $sel.ParagraphFormat.Alignment = $align; $sel.ParagraphFormat.SpaceBefore = 0; $sel.ParagraphFormat.SpaceAfter = $after
    $p = $doc.InlineShapes.AddPicture("$root\assets\$file", $false, $true, $sel.Range)
    $p.LockAspectRatio = -1; $p.Width = $wCm * 28.3465
    $sel.EndKey(5) | Out-Null
    End-Para
}
if ($InlineCover) {
    # Portada para Google Docs: no admite imagenes "detras del texto", asi que van en linea.
    Add-InlinePic 'cover_triangulos_sup.png' 8 2 0
    Cover-Text 'Sistemas Tolerantes a Fallos' 23 $true $TEAL 0 6 14
    Cover-Text ('Registro de cambios por Wi-Fi con respaldo en flash en un ESP32') 20 $false $INDIGO 0 6 22
    Cover-Text ('Grado en Ingenier' + $ic + 'a Inform' + $ac + 'tica') 20 $false $TEAL 1 10 14
    Cover-Text ('Pr' + $ac + 'ctica 2') 28 $true $INDIGO 1 6 18
    Add-InlinePic 'cover_epsc.png' 12.5 1 10
    Cover-Text 'Autor:' 13 $true $INDIGO 1 0 6
    Cover-Text ('Francisco Jes' + $ue + 's G' + $ac + 'lvez Ruz') 13 $false $INDIGO 1 0 2
    Cover-Text 'Sergio Cruz Exposito' 13 $false $INDIGO 1 0 2
    Cover-Text 'Manuel Paniagua Toro' 13 $false $INDIGO 1 0 6
    New-Para -1
    $t = $doc.Tables.Add($sel.Range, 1, 2)
    $t.Borders.Enable = 0
    $t.AllowAutoFit = $false
    $t.Columns.Item(1).Width = 300; $t.Columns.Item(2).Width = $textWidth - 300
    $t.Cell(1, 2).VerticalAlignment = 3
    $t.Cell(1, 1).VerticalAlignment = 3
    $pa = $doc.InlineShapes.AddPicture("$root\assets\cover_triangulos_inf.png", $false, $true, $t.Cell(1, 1).Range)
    $pa.LockAspectRatio = -1; $pa.Width = 6 * 28.3465
    $pb = $doc.InlineShapes.AddPicture("$root\assets\cover_uco.png", $false, $true, $t.Cell(1, 2).Range)
    $pb.LockAspectRatio = -1; $pb.Width = 3.4 * 28.3465
    $t.Cell(1, 2).Range.ParagraphFormat.Alignment = 2
    $sel.EndKey(6) | Out-Null
}
else {
Cover-Text 'Sistemas Tolerantes a Fallos' 23 $true $TEAL 0 56 18
Cover-Text ('Registro de cambios por Wi-Fi con respaldo en flash en un ESP32') 20 $false $INDIGO 0 12 30
Cover-Text ('Grado en Ingenier' + $ic + 'a Inform' + $ac + 'tica') 20 $false $TEAL 1 20 18
Cover-Text ('Pr' + $ac + 'ctica 2') 28 $true $INDIGO 1 12 165
Cover-Text 'Autor:' 13 $true $INDIGO 1 0 8
Cover-Text ('Francisco Jes' + $ue + 's G' + $ac + 'lvez Ruz') 13 $false $INDIGO 1 0 2
Cover-Text 'Sergio Cruz Exposito' 13 $false $INDIGO 1 0 2
Cover-Text 'Manuel Paniagua Toro' 13 $false $INDIGO 1 0 8
Add-CoverShape 'cover_triangulos_sup.png' 8.48 -0.06 13.16 6.24
Add-CoverShape 'cover_epsc.png' 4.14 13.9 14.32 4.31
Add-CoverShape 'cover_uco.png' 15.89 24.25 3.95 2.28
Add-CoverShape 'cover_triangulos_inf.png' 0.0 23.44 13.14 6.31
}
$sel.InsertBreak(7)

# ---------- INDICE ----------
New-Para -1
$sel.ParagraphFormat.Alignment = 0; $sel.ParagraphFormat.SpaceBefore = 14; $sel.ParagraphFormat.SpaceAfter = 22
$sel.Font.Name = $HF; $sel.Font.Size = 20; $sel.Font.Bold = 1; $sel.Font.Underline = 1; $sel.Font.Color = $TEAL
$sel.TypeText([string][char]0x00CD + 'NDICE'); End-Para
$sel.Font.Reset()
$tocRange = $sel.Range
$toc = $doc.TablesOfContents.Add($tocRange, $true, 1, 2)   # apartados (1) y subapartados (2)
$sel.EndKey(6) | Out-Null
$sel.InsertBreak(7)

# ---------- CONTENIDO ----------
$lines = [System.IO.File]::ReadAllLines($Content, [System.Text.Encoding]::UTF8)
$i = 0
$para = New-Object System.Collections.ArrayList
function Flush-Para {
    if ($para.Count -gt 0) {
        New-Para -1; $sel.Font.Reset()
        Type-Rich (($para -join ' ').Trim()); End-Para
        $para.Clear()
    }
}
$pendingTabCap = $null
while ($i -lt $lines.Count) {
    $ln = $lines[$i]
    if ($ln -match '^\s*$') { Flush-Para; $i++; continue }
    if ($ln -match '^# (.*)') { Flush-Para; New-Para -2; $sel.Font.Reset(); $sel.TypeText($Matches[1]); End-Para; $i++; continue }
    if ($ln -match '^## (.*)') { Flush-Para; New-Para -3; $sel.TypeText($Matches[1]); End-Para; $i++; continue }
    if ($ln -match '^### (.*)') { Flush-Para; New-Para -4; $sel.TypeText($Matches[1]); End-Para; $i++; continue }
    if ($ln -match '^- (.*)') { Flush-Para; New-Para -49; Type-Rich $Matches[1]; End-Para; $i++; continue }
    if ($ln -match '^@img (\S+) ([0-9.]+)') { Flush-Para; Add-Picture $Matches[1] ([double]::Parse($Matches[2], [Globalization.CultureInfo]::InvariantCulture)); $i++; continue }
    if ($ln -match '^@cap (.*)') { Flush-Para; Add-Caption 'Figura' $Matches[1] $false; $i++; continue }
    if ($ln -match '^@tabcap (.*)') { Flush-Para; Add-Caption 'Tabla' $Matches[1] $true; $i++; continue }
    if ($ln -match '^@pagebreak') { Flush-Para; $sel.InsertBreak(7); $i++; continue }
    if ($ln -match '^> (.*)') { Flush-Para; Add-Note $Matches[1]; $i++; continue }
    if ($ln -match '^```') {
        Flush-Para; $i++; $code = @()
        while ($i -lt $lines.Count -and $lines[$i] -notmatch '^```') { $code += $lines[$i]; $i++ }
        $i++; Add-Code $code; continue
    }
    if ($ln -match '^\|') {
        Flush-Para; $rows = @()
        while ($i -lt $lines.Count -and $lines[$i] -match '^\|') {
            if ($lines[$i] -notmatch '^\|[-| :]+\|\s*$') {
                $cells = ($lines[$i].Trim().Trim('|') -split '\|') | ForEach-Object { $_.Trim() }
                $rows += , @($cells)
            }
            $i++
        }
        Add-Table $rows; continue
    }
    [void]$para.Add($ln.Trim()); $i++
}
Flush-Para
New-Para -1

# ---------- actualizar campos, guardar ----------
$doc.TablesOfContents.Item(1).Update()
$doc.Fields.Update() | Out-Null
$doc.Repaginate()
$doc.TablesOfContents.Item(1).Update()
$doc.EmbedTrueTypeFonts = $true
$doc.SaveSubsetFonts = $false
$docx = "$OutBase.docx"; $pdf = "$OutBase.pdf"
$doc.SaveAs2($docx, 16)
$doc.ExportAsFixedFormat($pdf, 17)
"Paginas: " + $doc.ComputeStatistics(2)
$doc.Close($false)
$word.Quit()
foreach ($f in $fontFiles) { [void][Win.Gdi]::RemoveFontResource($f) }
"OK $docx"
"OK $pdf"
