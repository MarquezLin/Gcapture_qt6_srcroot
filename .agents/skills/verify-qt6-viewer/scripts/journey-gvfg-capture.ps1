<#
Journey: GVFG capture on real hardware, through the main window the way a user drives it.
Start -> live status tiles -> Snapshot (files + message box) -> Stop -> Start again -> Record -> Stop.

Needs a GVFG card, its driver, and a live signal on channel 0.

  powershell -NoProfile -ExecutionPolicy Bypass -File journey-gvfg-capture.ps1 [-Exe <qt6_viewer.exe>] [-SkipRecording] [-RecordSeconds 15]

Exit 0 = every check passed. 1 = a check failed (results.json names it). 2 = not verifiable here
(no device, or another qt6_viewer holds the card). Evidence stays in the printed folder.
Audio monitoring follows the viewer's saved setting, so the PC may play the input's sound.
#>
param([string]$Exe, [switch]$SkipRecording, [int]$RecordSeconds = 15)
$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot 'ViewerDriver.psm1') -Force

$c = 'QApplication.MainWindow.centralwidget.'
$tileIds = [ordered]@{
    Signal = 'statusPanel.statusTile.metricValue'; Fps = 'statusPanel.statusTile2.metricValue2'
    Format = 'statusPanel.statusTile3.metricValue3'; Audio = 'statusPanel.statusTileAudio.metricValueAudio'
    Recorder = 'statusPanel.statusTile4.metricValue4'; Badge = 'heroHeader.statusBadge'
}
$checks = New-Object System.Collections.ArrayList
$failed = $false

function Add-Check([string]$Name, [bool]$Pass, [string]$Detail) {
    $script:checks.Add([pscustomobject]@{ Check = $Name; Pass = $Pass; Detail = $Detail }) | Out-Null
    if (-not $Pass) { $script:failed = $true }
    '{0,-5} {1,-28} {2}' -f $(if ($Pass) { 'PASS' } else { 'FAIL' }), $Name, $Detail
}
function Read-Tiles {
    $o = [ordered]@{}
    foreach ($k in $tileIds.Keys) {
        $e = Find-ViewerElement -Root $script:main -AutomationId ($c + $tileIds[$k]) -TimeoutSec 0
        $o[$k] = if ($e) { $e.Current.Name } else { '' }
    }
    $o.Status = (Find-ViewerElement -Root $script:main -AutomationId 'QApplication.MainWindow.statusbar').Current.Name
    [pscustomobject]$o
}
function Wait-Tiles([scriptblock]$Until, [int]$TimeoutSec) {
    $deadline = (Get-Date).AddSeconds($TimeoutSec)
    do { $t = Read-Tiles; if (& $Until $t) { return $t }; Start-Sleep -Milliseconds 300 } while ((Get-Date) -lt $deadline)
    return $t
}
function Click([string]$Id) { Invoke-ViewerElement (Find-ViewerElement -Root $script:main -AutomationId ($c + 'controlPanel.' + $Id)) }
function Close-MessageBox([string]$Title, [int]$TimeoutSec = 5) {
    $box = Get-ViewerWindow -Run $script:run -Name $Title -TimeoutSec $TimeoutSec -ErrorAction SilentlyContinue
    if (-not $box) { return $null }
    $text = (Find-ViewerElement -Root $box -AutomationId 'QApplication.QMessageBox.qt_msgbox_label' -TimeoutSec 2).Current.Name
    Save-ViewerScreenshot -Window $box -Path (Join-Path $script:run.EvidenceDir "msgbox-$Title.png") | Out-Null
    Invoke-ViewerElement (Find-ViewerElement -Root $box -Name 'OK' -ControlType Button)
    return $text
}
$idle = { param($t) $t.Signal -eq 'Waiting' -and $t.Fps -eq '-- fps' -and $t.Badge -eq 'READY FOR SIGNAL' -and $t.Status -eq 'Idle' }
$live = { param($t) $t.Signal -match '^\d+ x \d+$' -and $t.Fps -match '^\d+(\.\d+)? fps \| #\d+$' -and $t.Badge -eq 'CAPTURING' }

$startArgs = @{ ViewerArgs = @('-all'); Label = 'gvfg-capture' }
if ($Exe) { $startArgs.Exe = $Exe }
$run = Start-VerifyViewer @startArgs
$main = Get-ViewerWindow -Run $run
$exitCode = 0
try {
    $doctor = Test-VerifyViewer -Run $run
    $doctor | ConvertTo-Json | Set-Content -Encoding UTF8 (Join-Path $run.EvidenceDir 'doctor.json')
    if (-not $doctor.Healthy -or $doctor.DeviceCount -lt 1 -or $doctor.OtherViewers) {
        "NOT VERIFIED: healthy=$($doctor.Healthy) devices=$($doctor.DeviceCount) otherViewers=$($doctor.OtherViewers -join ';')"
        $exitCode = 2
        return
    }
    Add-Check 'device' $true $doctor.SelectedDevice

    $t = Read-Tiles
    Add-Check 'idle baseline' (& $idle $t) "Signal=$($t.Signal) Fps=$($t.Fps) Badge=$($t.Badge) Status=$($t.Status)"
    Save-ViewerScreenshot -Window $main -Path (Join-Path $run.EvidenceDir '01-idle.png') | Out-Null

    # Start: the tiles go live and the frame counter keeps moving.
    Click 'btnStart'
    $t = Wait-Tiles $live 15
    Add-Check 'start -> live' (& $live $t) "Signal=$($t.Signal) Fps=$($t.Fps) Format=$($t.Format) Audio=$($t.Audio)"
    $first = if ($t.Fps -match '#(\d+)$') { [int]$matches[1] } else { 0 }
    Start-Sleep -Seconds 3
    $t2 = Read-Tiles
    $second = if ($t2.Fps -match '#(\d+)$') { [int]$matches[1] } else { 0 }
    Add-Check 'frames flowing' ($second -gt $first) "frame #$first -> #$second in 3 s, $($t2.Fps)"
    Save-ViewerScreenshot -Window $main -Path (Join-Path $run.EvidenceDir '02-running.png') | Out-Null

    # Snapshot: PNG, TIFF, source RAW + JSON in bin\snapshots, listed in the "Snapshot" message box.
    $snapDir = Join-Path (Split-Path $run.Exe) 'snapshots'
    $before = @(Get-ChildItem $snapDir -ErrorAction SilentlyContinue | ForEach-Object Name)
    Click 'btnSnapshot'
    $boxText = Close-MessageBox 'Snapshot' 10
    $new = @(Get-ChildItem $snapDir -ErrorAction SilentlyContinue | Where-Object { $_.Name -notin $before })
    $new | Copy-Item -Destination $run.EvidenceDir
    $json = $new | Where-Object { $_.Name -like '*.raw.json' } | Select-Object -First 1
    $raw = $new | Where-Object { $_.Name -like '*.raw' } | Select-Object -First 1
    $okSnap = $false; $detail = "files=$($new.Count) box=$([bool]$boxText)"
    if ($json -and $raw) {
        $meta = Get-Content $json.FullName -Raw | ConvertFrom-Json
        $okSnap = ($new.Count -eq 4) -and ($raw.Length -eq [int64]$meta.strideBytes * $meta.height) -and
                  ($t2.Signal -eq "$($meta.width) x $($meta.height)") -and $boxText
        $detail = "files=$($new.Count) $($meta.pixelFormat) $($meta.width)x$($meta.height) stride=$($meta.strideBytes) raw=$($raw.Length) bytes"
    }
    Add-Check 'snapshot' $okSnap $detail

    # Stop returns every tile to idle; Start again goes live again.
    Click 'btnStop'
    $t = Wait-Tiles $idle 10
    Add-Check 'stop -> idle' (& $idle $t) "Signal=$($t.Signal) Fps=$($t.Fps) Badge=$($t.Badge) Status=$($t.Status)"
    Save-ViewerScreenshot -Window $main -Path (Join-Path $run.EvidenceDir '03-stopped.png') | Out-Null
    Click 'btnStart'
    $t = Wait-Tiles $live 15
    Add-Check 'restart -> live' (& $live $t) "Signal=$($t.Signal) Fps=$($t.Fps)"

    if (-not $SkipRecording) {
        # Record: save dialog -> the Recorder tile leaves Standby -> Record again -> playable MP4.
        $mp4 = Join-Path $run.EvidenceDir 'rec.mp4'
        Click 'btnRecord'
        Set-ViewerFileDialog -Run $run -Title 'Choose Recording File' -Path $mp4 -AllowNew
        $deadline = (Get-Date).AddSeconds(8); $err = $null
        do {
            Start-Sleep -Milliseconds 300
            $err = Close-MessageBox 'Record' 0
            $t = Read-Tiles
        } while (-not $err -and $t.Recorder -eq 'Standby' -and (Get-Date) -lt $deadline)
        $started = -not $err -and $t.Recorder -ne 'Standby'
        Add-Check 'record start' $started $(if ($err) { "error box: $err" } else { "Recorder=$($t.Recorder) Status=$($t.Status)" })
        if ($started) {
            Start-Sleep -Seconds $RecordSeconds
            Save-ViewerScreenshot -Window $main -Path (Join-Path $run.EvidenceDir '04-recording.png') | Out-Null
            Click 'btnRecord'
            # Stopping opens an information box titled "Record" that starts with "Record done".
            $summary = Close-MessageBox 'Record' 20
            $t = Wait-Tiles { param($x) $x.Recorder -eq 'Standby' } 20
            $summaryHead = if ($summary) { (($summary -split "`r?`n") | Select-Object -First 2) -join ' / ' } else { 'no summary box' }
            Add-Check 'record stop' ($t.Recorder -eq 'Standby' -and $summary -like 'Record done*') "Recorder=$($t.Recorder) summary=$summaryHead"
            $files = @(Get-ChildItem $run.EvidenceDir -Filter 'rec*.mp4')
            $probe = if ($files) {
                & (Join-Path (Split-Path $run.Exe) 'ffprobe.exe') -v error -show_entries 'format=duration:stream=codec_type,codec_name,width,height' -of json $files[0].FullName 2>&1 | Out-String
            }
            $probe | Set-Content -Encoding UTF8 (Join-Path $run.EvidenceDir 'rec.ffprobe.json')
            $p = if ($probe) { try { $probe | ConvertFrom-Json } catch { $null } }
            $video = $p.streams | Where-Object { $_.codec_type -eq 'video' } | Select-Object -First 1
            $okFile = $video -and [double]$p.format.duration -ge ($RecordSeconds * 0.8)
            $audio = $p.streams | Where-Object { $_.codec_type -eq 'audio' } | Select-Object -First 1
            Add-Check 'recording file' ([bool]$okFile) "files=$($files.Count) video=$($video.codec_name) $($video.width)x$($video.height) duration=$($p.format.duration) audio=$(if ($audio) { $audio.codec_name } else { 'none' })"
            # Informational: which encoder opened, and whether the recorder dropped frames.
            $log = Get-ChildItem $run.LogDir -Filter 'qt6_viewer_*.log' | Where-Object { $_.LastWriteTime -ge [datetime]$run.Started } |
                Sort-Object LastWriteTime | Select-Object -Last 1
            if ($log) {
                $enc = Select-String -Path $log.FullName -Pattern '\[GVFG\]\[record\] video_encoder=(\S+)' | Select-Object -Last 1
                $drop = Select-String -Path $log.FullName -Pattern 'frames_written=(\d+) frames_dropped=(\d+)' | Select-Object -Last 1
                '      encoder={0} frames_written={1} frames_dropped={2}' -f $(if ($enc) { $enc.Matches[0].Groups[1].Value } else { '?' }),
                    $(if ($drop) { $drop.Matches[0].Groups[1].Value } else { '?' }), $(if ($drop) { $drop.Matches[0].Groups[2].Value } else { '?' })
            }
        }
    }
    Click 'btnStop'
    Wait-Tiles $idle 10 | Out-Null
}
catch { Add-Check 'journey' $false "ERROR: $_" }
finally {
    $checks | ConvertTo-Json | Set-Content -Encoding UTF8 (Join-Path $run.EvidenceDir 'results.json')
    $evidence = Stop-VerifyViewer -Run $run
}
"Evidence: $($evidence.FullName)"
if ($exitCode -eq 2) { exit 2 }
if ($failed -or $checks.Count -eq 0) { 'RESULT: FAIL'; exit 1 }
'RESULT: PASS'
