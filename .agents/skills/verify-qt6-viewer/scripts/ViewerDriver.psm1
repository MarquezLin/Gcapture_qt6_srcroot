# Drives qt6_viewer through Windows UI Automation (Windows PowerShell 5.1, no extra installs).
# Import-Module <skill>\scripts\ViewerDriver.psm1 -Force
# Every PowerShell call is a new process, so state lives in run files, not variables:
# Start-VerifyViewer writes build\verify-run\<pid>.json and the other functions take -Run (that object, or its pid).

Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes, System.Drawing
if (-not ('ViewerDriver.Native' -as [type])) {
    Add-Type -Namespace ViewerDriver -Name Native -MemberDefinition @'
[DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr SendMessage(IntPtr h, int msg, IntPtr w, string l);
[DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, int msg, IntPtr w, IntPtr l);
[DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr hdc, uint flags);
[DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
[DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
[DllImport("user32.dll")] public static extern bool GetCursorPos(out System.Drawing.Point p);
[DllImport("user32.dll")] public static extern IntPtr WindowFromPoint(System.Drawing.Point p);
[DllImport("user32.dll")] public static extern IntPtr GetAncestor(IntPtr h, uint flags);
[StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
[DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
'@ -ReferencedAssemblies System.Drawing
}
# Physical pixels everywhere: UIA rectangles, ScreenToClient and screenshot sizes must agree on a scaled display.
[ViewerDriver.Native]::SetProcessDPIAware() | Out-Null

$script:Repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..\..')).Path
$script:DefaultExe = Join-Path $script:Repo 'build\verify-release\bin\qt6_viewer.exe'
$script:RunDir = Join-Path $script:Repo 'build\verify-run'
$script:EvidenceRoot = Join-Path $script:Repo 'build\verify-evidence'
$script:QtBin = 'C:\Qt\6.10.2\msvc2022_64\bin'
$AE = [System.Windows.Automation.AutomationElement]
$Scope = [System.Windows.Automation.TreeScope]

function Resolve-ViewerRun($Run) {
    if ($Run -is [int] -or $Run -is [string]) {
        $file = Join-Path $script:RunDir "$Run.json"
        if (-not (Test-Path $file)) { throw "No run file for pid $Run in $script:RunDir" }
        return Get-Content $file -Raw | ConvertFrom-Json
    }
    return $Run
}

function Start-VerifyViewer {
    <# Launches the verify build with the given switches (-all shows Pixel Inspector, DICOM, OSD and register tools).
       Returns the run object once the main window answers UI Automation. #>
    param([string[]]$ViewerArgs = @('-all'), [string]$Exe = $script:DefaultExe, [string]$Label = 'run', [int]$TimeoutSec = 30)
    if (-not (Test-Path $Exe)) { throw "Viewer not built: $Exe. Run scripts\build.ps1 first." }
    $stamp = Get-Date -Format 'yyyyMMdd_HHmmss'
    $evidence = Join-Path $script:EvidenceRoot "${stamp}_$Label"
    New-Item -ItemType Directory -Force $evidence, $script:RunDir | Out-Null
    $env:PATH = "$script:QtBin;$env:PATH"
    $bin = Split-Path $Exe
    $start = Get-Date
    $p = Start-Process -FilePath $Exe -ArgumentList $ViewerArgs -WorkingDirectory $bin -PassThru `
        -RedirectStandardOutput (Join-Path $evidence 'stdout.txt') -RedirectStandardError (Join-Path $evidence 'stderr.txt')
    $run = [pscustomobject]@{
        Pid = $p.Id; Exe = $Exe; Args = $ViewerArgs; Started = $start.ToString('o')
        EvidenceDir = $evidence; LogDir = (Join-Path $bin 'logs')
    }
    $run | ConvertTo-Json | Set-Content -Encoding UTF8 (Join-Path $script:RunDir "$($p.Id).json")
    $deadline = (Get-Date).AddSeconds($TimeoutSec)
    while ((Get-Date) -lt $deadline) {
        if ($p.HasExited) { throw "qt6_viewer exited during startup (code $($p.ExitCode)). See $evidence\stderr.txt" }
        $win = Get-ViewerWindow -Run $run -ErrorAction SilentlyContinue
        if ($win -and (Find-ViewerElement -Root $win -AutomationId 'QApplication.MainWindow.statusbar' -TimeoutSec 0)) { return $run }
        Start-Sleep -Milliseconds 300
    }
    throw "Main window did not appear within $TimeoutSec s (pid $($p.Id))."
}

function Get-ViewerWindow {
    <# Main window by default; -Name finds a dialog (Qt and native dialogs both sit under the main window). #>
    [CmdletBinding()] param($Run, [string]$Name, [int]$TimeoutSec = 10)
    $run = Resolve-ViewerRun $Run
    $byPid = New-Object System.Windows.Automation.PropertyCondition($AE::ProcessIdProperty, [int]$run.Pid)
    $deadline = (Get-Date).AddSeconds($TimeoutSec)
    do {
        $main = $AE::RootElement.FindAll($Scope::Children, $byPid) |
            Where-Object { $_.Current.AutomationId -eq 'QApplication.MainWindow' } | Select-Object -First 1
        if ($main -and -not $Name) { return $main }
        if ($main) {
            $c = New-Object System.Windows.Automation.AndCondition(
                (New-Object System.Windows.Automation.PropertyCondition($AE::ControlTypeProperty, [System.Windows.Automation.ControlType]::Window)),
                (New-Object System.Windows.Automation.PropertyCondition($AE::NameProperty, $Name)))
            $dlg = $main.FindFirst($Scope::Descendants, $c)
            if (-not $dlg) { $dlg = $AE::RootElement.FindAll($Scope::Children, $byPid) | Where-Object { $_.Current.Name -eq $Name } | Select-Object -First 1 }
            if ($dlg) { return $dlg }
        }
        Start-Sleep -Milliseconds 250
    } while ((Get-Date) -lt $deadline)
    Write-Error "Window '$Name' of pid $($run.Pid) not found"
}

function Find-ViewerElement {
    <# Matches every given property; -Index picks among same-named siblings (Qt names unnamed widgets by class, e.g. QApplication.RawInspectorDialog.QLabel). #>
    param([Parameter(Mandatory)]$Root, [string]$AutomationId, [string]$Name, [string]$ControlType, [int]$Index = 0, [int]$TimeoutSec = 10)
    $conds = @()
    if ($AutomationId) { $conds += New-Object System.Windows.Automation.PropertyCondition($AE::AutomationIdProperty, $AutomationId) }
    if ($Name) { $conds += New-Object System.Windows.Automation.PropertyCondition($AE::NameProperty, $Name) }
    if ($ControlType) { $conds += New-Object System.Windows.Automation.PropertyCondition($AE::ControlTypeProperty, [System.Windows.Automation.ControlType]::$ControlType) }
    $cond = if ($conds.Count -eq 1) { $conds[0] } else { New-Object System.Windows.Automation.AndCondition($conds) }
    $deadline = (Get-Date).AddSeconds($TimeoutSec)
    do {
        $all = $Root.FindAll($Scope::Descendants, $cond)
        if ($all.Count -gt $Index) { return $all[$Index] }
        if ($TimeoutSec -le 0) { return $null }
        Start-Sleep -Milliseconds 250
    } while ((Get-Date) -lt $deadline)
    throw "Element not found: id='$AutomationId' name='$Name' type='$ControlType' index=$Index"
}

function Invoke-ViewerElement {
    param([Parameter(Mandatory)]$Element)
    if (-not $Element.Current.IsEnabled) { throw "Element '$($Element.Current.Name)' ($($Element.Current.AutomationId)) is disabled" }
    $Element.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()
}

function Get-ViewerText {
    <# Labels and buttons expose their text as Name; combo boxes and spin boxes expose it through ValuePattern.
       Qt buttons and check boxes also offer an empty ValuePattern, so an empty value falls back to Name. #>
    param([Parameter(Mandatory)]$Element)
    $vp = $null
    if ($Element.TryGetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern, [ref]$vp) -and $vp.Current.Value) {
        return $vp.Current.Value
    }
    return $Element.Current.Name
}

function Get-ViewerTree {
    <# Lists ControlType | AutomationId | Name under a window. Use it to find handles when the map has none. #>
    param([Parameter(Mandatory)]$Root)
    foreach ($e in $Root.FindAll($Scope::Descendants, [System.Windows.Automation.Condition]::TrueCondition)) {
        '{0,-10} | {1,-70} | {2}' -f $e.Current.ControlType.ProgrammaticName.Replace('ControlType.', ''), $e.Current.AutomationId, $e.Current.Name
    }
}

function Select-ViewerMenuItem {
    <# Opens a menu-bar menu (View, Open) and invokes an item by its text, e.g. 'Open DICOM Viewer...'. #>
    param($Run, [Parameter(Mandatory)][string]$Menu, [Parameter(Mandatory)][string]$Item)
    $run = Resolve-ViewerRun $Run
    $main = Get-ViewerWindow -Run $run
    $bar = Find-ViewerElement -Root $main -AutomationId 'QApplication.MainWindow.menubar'
    $top = Find-ViewerElement -Root $bar -Name $Menu -ControlType MenuItem
    $ec = $null
    if ($top.TryGetCurrentPattern([System.Windows.Automation.ExpandCollapsePattern]::Pattern, [ref]$ec)) { $ec.Expand() }
    else { Invoke-ViewerElement $top }
    $byPid = New-Object System.Windows.Automation.PropertyCondition($AE::ProcessIdProperty, [int]$run.Pid)
    $deadline = (Get-Date).AddSeconds(5)
    while ((Get-Date) -lt $deadline) {
        foreach ($w in $AE::RootElement.FindAll($Scope::Children, $byPid)) {
            $hit = Find-ViewerElement -Root $w -Name $Item -ControlType MenuItem -TimeoutSec 0
            if ($hit) { Invoke-ViewerElement $hit; return }
        }
        Start-Sleep -Milliseconds 200
    }
    throw "Menu item '$Item' not found under '$Menu' (is the switch that shows it, e.g. -all, passed?)"
}

function Set-ViewerFileDialog {
    <# Fills the native Windows file dialog Qt opens (e.g. title 'Open RAW or TIFF') and presses its OK button.
       The dialog's Win32 controls expose no UIA patterns in Windows PowerShell, so this uses WM_SETTEXT on
       the file-name edit and BM_CLICK on button id 1. Open dialogs use edit id 1148 and save dialogs
       ('Choose Recording File') use 1001; both are proven.
       -Path must exist for open dialogs; pass -AllowNew for a save target. #>
    param($Run, [Parameter(Mandatory)][string]$Title, [Parameter(Mandatory)][string]$Path, [switch]$AllowNew)
    if (-not $AllowNew -and -not (Test-Path $Path)) { throw "File to open does not exist: $Path" }
    $full = [IO.Path]::GetFullPath($Path)
    $dlg = Get-ViewerWindow -Run $Run -Name $Title
    $edit = $dlg.FindAll($Scope::Descendants, [System.Windows.Automation.Condition]::TrueCondition) |
        Where-Object { $_.Current.ClassName -eq 'Edit' -and $_.Current.AutomationId -in '1148', '1001' } | Select-Object -First 1
    $open = $dlg.FindAll($Scope::Descendants, (New-Object System.Windows.Automation.PropertyCondition($AE::AutomationIdProperty, '1'))) |
        Where-Object { $_.Current.ClassName -eq 'Button' } | Select-Object -First 1
    if (-not $edit -or -not $open) { throw "Dialog '$Title' has no file-name edit / Open button" }
    [ViewerDriver.Native]::SendMessage([IntPtr]$edit.Current.NativeWindowHandle, 0x000C, [IntPtr]::Zero, $full) | Out-Null
    [ViewerDriver.Native]::PostMessage([IntPtr]$open.Current.NativeWindowHandle, 0x00F5, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null
}

function Move-ViewerPointer {
    <# Hovers the REAL cursor over a point inside a widget (fractions of its width/height), the way a user would.
       Posted WM_MOUSEMOVE messages do not reach Qt's hover handling, so this moves the user's cursor: read what you
       need, then Restore-ViewerPointer with the returned point. Brings the window to the front first and refuses
       to hover if another window still covers the point. #>
    param([Parameter(Mandatory)]$Window, [Parameter(Mandatory)]$Element, [double]$X = 0.5, [double]$Y = 0.5)
    $orig = New-Object System.Drawing.Point
    [ViewerDriver.Native]::GetCursorPos([ref]$orig) | Out-Null
    $Window.SetFocus()
    Start-Sleep -Milliseconds 300
    $r = $Element.Current.BoundingRectangle
    $px = [int]($r.Left + $r.Width * $X); $py = [int]($r.Top + $r.Height * $Y)
    $hit = [ViewerDriver.Native]::GetAncestor([ViewerDriver.Native]::WindowFromPoint((New-Object System.Drawing.Point $px, $py)), 2)
    if ($hit -ne [IntPtr]$Window.Current.NativeWindowHandle) { throw "Point ($px,$py) is covered by another window (hwnd $hit)" }
    # Qt treats the first move into a window as an enter; the second one is the hover the widget sees.
    [ViewerDriver.Native]::SetCursorPos($px - 1, $py) | Out-Null; Start-Sleep -Milliseconds 150
    [ViewerDriver.Native]::SetCursorPos($px, $py) | Out-Null; Start-Sleep -Milliseconds 350
    $orig
}

function Restore-ViewerPointer {
    param([Parameter(Mandatory)]$Point)
    [ViewerDriver.Native]::SetCursorPos($Point.X, $Point.Y) | Out-Null
}

function Save-ViewerScreenshot {
    <# Renders a top-level window (main window or a dialog) to PNG with PrintWindow, so it works when covered. #>
    param([Parameter(Mandatory)]$Window, [Parameter(Mandatory)][string]$Path)
    # PrintWindow draws the whole window rect, which includes the invisible resize borders UIA leaves out.
    $r = New-Object ViewerDriver.Native+RECT
    [ViewerDriver.Native]::GetWindowRect([IntPtr]$Window.Current.NativeWindowHandle, [ref]$r) | Out-Null
    $bmp = New-Object System.Drawing.Bitmap ($r.Right - $r.Left), ($r.Bottom - $r.Top)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $hdc = $g.GetHdc()
    $ok = [ViewerDriver.Native]::PrintWindow([IntPtr]$Window.Current.NativeWindowHandle, $hdc, 2)
    $g.ReleaseHdc($hdc); $g.Dispose()
    if (-not $ok) { $bmp.Dispose(); throw "PrintWindow failed for '$($Window.Current.Name)'" }
    New-Item -ItemType Directory -Force (Split-Path $Path) | Out-Null
    $bmp.Save($Path, [System.Drawing.Imaging.ImageFormat]::Png); $bmp.Dispose()
    Get-Item $Path
}

function Test-VerifyViewer {
    <# Doctor: read-only. Answers whether this instance is worth driving. #>
    param($Run)
    $run = Resolve-ViewerRun $Run
    $proc = Get-Process -Id $run.Pid -ErrorAction SilentlyContinue
    $main = if ($proc) { Get-ViewerWindow -Run $run -TimeoutSec 2 -ErrorAction SilentlyContinue }
    $log = Get-ChildItem $run.LogDir -Filter 'qt6_viewer_*.log' -ErrorAction SilentlyContinue |
        Where-Object { $_.LastWriteTime -ge [datetime]$run.Started } | Sort-Object LastWriteTime | Select-Object -Last 1
    $device = $null; $backend = $null; $deviceCount = $null
    if ($main) {
        $backend = Get-ViewerText (Find-ViewerElement -Root $main -AutomationId 'QApplication.MainWindow.centralwidget.controlPanel.comboBackend')
        $device = Get-ViewerText (Find-ViewerElement -Root $main -AutomationId 'QApplication.MainWindow.centralwidget.controlPanel.comboDevice')
    }
    if ($log) {
        # MainWindow logs "[DeviceList] backend=<n> devices=<count> ..." each time it enumerates.
        $last = Select-String -Path $log.FullName -Pattern '\[DeviceList\].* devices=(\d+)' | Select-Object -Last 1
        if ($last) { $deviceCount = [int]$last.Matches[0].Groups[1].Value }
    }
    $others = Get-Process qt6_viewer -ErrorAction SilentlyContinue | Where-Object { $_.Id -ne $run.Pid } |
        ForEach-Object { "$($_.Id) $($_.Path)" }
    $report = [pscustomobject]@{
        ProcessAlive    = [bool]$proc
        ExeMatches      = [bool]($proc -and $proc.Path -eq $run.Exe)
        MainWindow      = if ($main) { $main.Current.Name } else { $null }
        LogFile         = if ($log) { $log.FullName } else { $null }
        Backend         = $backend
        DeviceCount     = $deviceCount
        SelectedDevice  = $device
        OtherViewers    = $others
    }
    $report | Add-Member -NotePropertyName Healthy -NotePropertyValue ($report.ProcessAlive -and $report.ExeMatches -and $report.MainWindow -and $report.LogFile)
    $report
}

function Save-ViewerLog {
    <# Copies the log files this run wrote into its evidence folder. #>
    param($Run)
    $run = Resolve-ViewerRun $Run
    Get-ChildItem $run.LogDir -Filter 'qt6_viewer_*.log' -ErrorAction SilentlyContinue |
        Where-Object { $_.LastWriteTime -ge [datetime]$run.Started } |
        Copy-Item -Destination $run.EvidenceDir -PassThru
}

function Stop-VerifyViewer {
    <# Closes only the instance this run started: window close first, then kill by pid. Evidence stays. #>
    param($Run, [int]$GraceSec = 10)
    $run = Resolve-ViewerRun $Run
    $proc = Get-Process -Id $run.Pid -ErrorAction SilentlyContinue
    if ($proc -and $proc.Path -eq $run.Exe) {
        Save-ViewerLog -Run $run | Out-Null
        $main = Get-ViewerWindow -Run $run -TimeoutSec 1 -ErrorAction SilentlyContinue
        if ($main) {
            $wp = $null
            if ($main.TryGetCurrentPattern([System.Windows.Automation.WindowPattern]::Pattern, [ref]$wp)) { $wp.Close() }
        }
        if (-not $proc.WaitForExit($GraceSec * 1000)) { Stop-Process -Id $run.Pid -Force }
    }
    Remove-Item (Join-Path $script:RunDir "$($run.Pid).json") -ErrorAction SilentlyContinue
    Get-Item $run.EvidenceDir
}

Export-ModuleMember -Function Start-VerifyViewer, Get-ViewerWindow, Find-ViewerElement, Invoke-ViewerElement, Get-ViewerText,
    Get-ViewerTree, Select-ViewerMenuItem, Set-ViewerFileDialog, Move-ViewerPointer, Restore-ViewerPointer, Save-ViewerScreenshot,
    Test-VerifyViewer, Save-ViewerLog, Stop-VerifyViewer
