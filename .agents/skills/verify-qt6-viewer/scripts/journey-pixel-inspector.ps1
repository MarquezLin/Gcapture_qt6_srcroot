<#
Journey: Pixel Inspector opens each 16-bit gradient TIFF in test_assets through the real file dialog and,
under the cursor, reports the sample the file stores at that column.
The fixtures hold a 10-bit ramp (value = column, 0..1023): LSB-aligned stores the column, MSB-aligned stores column * 64.

  powershell -NoProfile -ExecutionPolicy Bypass -File journey-pixel-inspector.ps1 [-Exe <qt6_viewer.exe>]

Exit code 0 = proven. Evidence (screenshots, results.json, viewer log, stdout/stderr) stays in the printed folder.
Moves the real mouse cursor while hovering and restores it afterwards.
#>
param([string]$Exe)
$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot 'ViewerDriver.psm1') -Force
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..\..')).Path
$cases = @(
    @{ File = 'gray10_in_16bit_lsb_1024x256_full_gradient.tif'; Scale = 1 },
    @{ File = 'gray10_in_16bit_msb_1024x256_full_gradient.tif'; Scale = 64 }
)

function Get-PixelLabel($dialog) {
    # The status line under the image is an unnamed QLabel; it reads "TIFF . W x H" after load and "Pixel (x, y) . ..." on hover.
    $i = 0
    while ($label = Find-ViewerElement -Root $dialog -AutomationId 'QApplication.RawInspectorDialog.QLabel' -Index $i -TimeoutSec 0) {
        if ($label.Current.Name -match '^(TIFF|Pixel)') { return $label.Current.Name }
        $i++
    }
    return $null
}

$startArgs = @{ ViewerArgs = @('-raw'); Label = 'pixel-inspector' }
if ($Exe) { $startArgs.Exe = $Exe }
$run = Start-VerifyViewer @startArgs
$results = @()
$failed = $false
try {
    $doctor = Test-VerifyViewer -Run $run
    $doctor | ConvertTo-Json | Set-Content -Encoding UTF8 (Join-Path $run.EvidenceDir 'doctor.json')
    if (-not $doctor.Healthy) { throw "Doctor says the instance is not healthy: $($doctor | ConvertTo-Json -Compress)" }

    $main = Get-ViewerWindow -Run $run
    Invoke-ViewerElement (Find-ViewerElement -Root $main -AutomationId 'QApplication.MainWindow.centralwidget.controlPanel.btnOpenRawInspector')
    $first = $true
    foreach ($case in $cases) {
        $path = Join-Path $repo "test_assets\$($case.File)"
        if (-not $first) {
            $dialog = Get-ViewerWindow -Run $run -Name 'Pixel Inspector'
            Invoke-ViewerElement (Find-ViewerElement -Root $dialog -Name 'Open File...' -ControlType Button)
        }
        $first = $false
        Set-ViewerFileDialog -Run $run -Title 'Open RAW or TIFF' -Path $path
        $dialog = Get-ViewerWindow -Run $run -Name 'Pixel Inspector'
        $fileLabel = Find-ViewerElement -Root $dialog -AutomationId 'QApplication.RawInspectorDialog.QLabel' -Index 0
        $deadline = (Get-Date).AddSeconds(10)
        while ($fileLabel.Current.Name -notlike "*$($case.File)" -and (Get-Date) -lt $deadline) { Start-Sleep -Milliseconds 200 }
        $loaded = Get-PixelLabel $dialog
        $view = Find-ViewerElement -Root $dialog -AutomationId 'QApplication.RawInspectorDialog.RawPreviewWidget.QWidget'
        foreach ($fraction in 0.1, 0.5, 0.9) {
            $orig = Move-ViewerPointer -Window $dialog -Element $view -X $fraction -Y 0.5
            $text = Get-PixelLabel $dialog
            Restore-ViewerPointer $orig
            $ok = $false; $x = $null; $value = $null
            # Keep patterns ASCII: Windows PowerShell 5.1 reads BOM-less scripts as ANSI, so a literal middle dot
            # (U+00B7, as the label shows it) would never match.
            if ($text -match '^Pixel \((\d+), (\d+)\) . 16-bit decoded values . (\d+)$') {
                $x = [int]$matches[1]; $value = [int]$matches[3]
                $ok = ($value -eq $x * $case.Scale)
            }
            if (-not $ok) { $failed = $true }
            $results += [pscustomobject]@{
                File = $case.File; FileLabel = $fileLabel.Current.Name; Loaded = $loaded; Hover = $fraction
                PixelText = $text; Column = $x; Value = $value; Expected = if ($x -ne $null) { $x * $case.Scale }; Pass = $ok
            }
        }
        if ($loaded -notmatch '^TIFF . 1024 . 256$') { $failed = $true }
        Save-ViewerScreenshot -Window $dialog -Path (Join-Path $run.EvidenceDir ("pixel-inspector-" + [IO.Path]::GetFileNameWithoutExtension($case.File) + '.png')) | Out-Null
    }
}
catch { $failed = $true; "ERROR: $_" | Tee-Object -FilePath (Join-Path $run.EvidenceDir 'error.txt') -Append }
finally {
    $results | ConvertTo-Json | Set-Content -Encoding UTF8 (Join-Path $run.EvidenceDir 'results.json')
    $evidence = Stop-VerifyViewer -Run $run
}
$results | Format-Table File, Loaded, PixelText, Expected, Pass -AutoSize | Out-String -Width 220
"Evidence: $($evidence.FullName)"
if ($failed -or -not $results) { "RESULT: FAIL"; exit 1 }
"RESULT: PASS"
