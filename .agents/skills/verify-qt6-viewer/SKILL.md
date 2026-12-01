---
name: verify-qt6-viewer
description: 'Drive the srcroot Qt 6 viewer (qt6_viewer.exe, "GIGABYTE Video Capture utility") the way a user does, through Windows UI Automation, and capture proof. Use it to prove a change to apps/qt6_viewer or its SDKs works in the real app: Pixel Inspector, DICOM Viewer, info dialogs, and, on a machine with a GVFG card and live signal, capture, preview, recording and snapshots.'
---

# Verify qt6_viewer

The viewer is a Qt Widgets desktop app. Every widget is reachable through Windows UI Automation (UIA) by an
AutomationId built from Qt object names, e.g. `QApplication.MainWindow.centralwidget.controlPanel.btnStart`.
The helpers are plain Windows PowerShell 5.1 and need nothing installed beyond the build toolchain.

Paths below are relative to the srcroot repository root (`E:\Projects\CaptureCard\srcroot`).
`$skill` means `.agents\skills\verify-qt6-viewer`.

## Hardware boundary (read first)

Capture, preview, recording, snapshot, EDID and signal info need a GVFG capture card, its driver, and a live
input signal. Without them the device list is empty and **Start stays disabled**. The doctor reports
`DeviceCount`. When it is `0`, report the capture features as **not verified: no GVFG device on this machine**.
Never call that a pass, and never swap in an offline feature as proof of a capture change.
The dev PC (AMD Radeon graphics) has a GIGABYTE SDI VFG100 with a 1920x1080 60 fps SDI signal.
`scripts\journey-gvfg-capture.ps1` proves capture, snapshots, stop/restart and recording there. Recording uses
`libopenh264`, because that PC has no Intel Quick Sync, and the source carries no embedded audio (see
features/recording-snapshot.md). Pixel Inspector, DICOM Viewer and Display Output Info need no card.

## Running it from Codex

Codex reads this skill from `.agents/skills/` (repo scope). Its Windows sandbox (`[windows] sandbox = "elevated"`)
runs commands as a separate low-privilege user on a private desktop.

- `scripts\build.ps1` writes only under `build\`, and reads Qt, CMake and Visual Studio from their install
  folders, so it should run inside the sandbox.
- Anything that launches or drives the viewer needs the real interactive desktop: `Start-VerifyViewer`, the
  doctor, and both journeys. The capture journey also needs the card. In the sandbox the viewer opens on the
  private desktop, where UI Automation, the real-cursor hover and the D3D preview do not behave like the user's
  desktop. Run these commands outside the sandbox: approve the escalation when Codex asks, or use full access for
  that command.
- The behaviour above follows the Codex docs. It has not been tried in Codex yet, so if a command fails in the
  sandbox with access, desktop or device errors, rerun it outside before you suspect the viewer.

## Launch

1. Build into an isolated folder. This never touches the Qt Creator build
   (`build\Desktop_Qt_6_10_2_MSVC2022_64bit-Release`). It links the same GVFG SDK build that the Qt Creator build
   uses, read from that build's CMakeCache:

   ```powershell
   powershell -NoProfile -ExecutionPolicy Bypass -File .agents\skills\verify-qt6-viewer\scripts\build.ps1
   ```

   The last line is the exe: `build\verify-release\bin\qt6_viewer.exe`. Add `-Clean` after changing SDK headers
   or shared class layouts (README: mixed objects corrupt memory). Add `-GvfgBuildDir <dir>` to link another
   `GVFG_Standalone\GVFG_SDK\build\<name>`. The build needs Qt 6.10.2 msvc2022_64 at `C:\Qt`, Qt's CMake and
   Ninja, and VS 2022 Build Tools. The script finds Build Tools with vswhere.

2. Start an instance and wait until it is ready:

   ```powershell
   Import-Module .\.agents\skills\verify-qt6-viewer\scripts\ViewerDriver.psm1 -Force
   $run = Start-VerifyViewer -ViewerArgs '-all' -Label 'my-change'
   ```

   Ready means the main window answers UIA (the status bar is found), not just that the process started.
   Command-line switches gate the tools: `-raw` (Pixel Inspector), `-dicom` (DICOM Viewer), `-osd`
   (GVFG OSD Tool), `-register` (GVFG Registers), `-all` (all of them). Launch with the switch the feature needs.
   Each PowerShell tool call is a new process. `$run` is saved as `build\verify-run\<pid>.json`, and every helper
   accepts `-Run <pid>`, so a later call can use `-Run 4360`.

3. Teardown is `Stop-VerifyViewer -Run $run` (see Cleanup).

## Doctor

```powershell
Test-VerifyViewer -Run $run
```

The doctor is read-only. `Healthy` requires all of these: the process is alive, its path is the exe this run
launched, the main window is present, and a log file was written since launch. It also reports `Backend`
(`GVFG Direct` by default), `DeviceCount` (from the log's `[DeviceList] ... devices=N` line), `SelectedDevice`,
and `OtherViewers` (other qt6_viewer processes). Run it first, and again whenever anything looks off. Never start
capture while `OtherViewers` is non-empty: the card is exclusive, and you would fight the developer's own instance.

## Drive

| Helper | Use |
| --- | --- |
| `Get-ViewerWindow -Run $run [-Name 'Pixel Inspector']` | The main window, or a dialog by its title. Qt dialogs and native file dialogs both sit under the main window. |
| `Find-ViewerElement -Root $w -AutomationId <id> [-Name <text>] [-ControlType Button] [-Index n]` | Waits up to 10 s. Unnamed widgets share an id (`QApplication.RawInspectorDialog.QLabel`). Use `-Name`, or `-Index` in tree order. |
| `Invoke-ViewerElement $e` | Click a button or menu action. Throws if the element is disabled, which is itself evidence. |
| `Get-ViewerText $e` | A label's text, or a combo box or spin box value (`ValuePattern`). |
| `Select-ViewerMenuItem -Run $run -Menu Open -Item 'Open DICOM Viewer...'` | Menu bar navigation. |
| `Set-ViewerFileDialog -Run $run -Title 'Open RAW or TIFF' -Path <file>` | Fills Qt's native Windows file dialog and presses its OK button. |
| `Move-ViewerPointer -Window $dlg -Element $e -X 0.5 -Y 0.5` / `Restore-ViewerPointer $orig` | Real hover. Read the result between the two calls. |
| `Get-ViewerTree -Root $w` | Dumps ControlType, AutomationId and Name. Use it to find handles that the feature map lacks. |
| `Save-ViewerScreenshot -Window $w -Path <png>` | PrintWindow capture. It works while the window is covered and includes D3D image views. |

Main-window handles (prefix `QApplication.MainWindow.centralwidget.`):
`controlPanel.comboDevice`, `controlPanel.comboBackend`, `controlPanel.comboPixelFormat`,
`controlPanel.comboPreviewBitDepth`, `controlPanel.checkZeroCopy`, `controlPanel.checkAudioMonitoring`,
`controlPanel.checkGvfgAvSync`, `controlPanel.btnStart`, `controlPanel.btnStop`, `controlPanel.btnRecord`,
`controlPanel.btnSnapshot`, `controlPanel.comboRecordingSegment`, `controlPanel.spinRecordingAudioOffset`,
`controlPanel.btnShowEdid`, `controlPanel.btnOpenRawInspector`, `previewPanel.btnPreview`, `previewPanel.previewHint`,
`statusPanel.statusTile.metricValue` (Signal), `statusPanel.statusTile2.metricValue2` (Frame Rate),
`statusPanel.statusTile3.metricValue3` (Format), `statusPanel.statusTileAudio.metricValueAudio` (Audio),
`statusPanel.statusTile4.metricValue4` (Recorder), and `heroHeader.statusBadge`. The status bar is
`QApplication.MainWindow.statusbar`, and its Name is the current message. The menu bar menus are `View` and `Open`.

Per-feature recipes are in [features/README.md](features/README.md). Read it before you drive a feature, and
drive every entry point that the feature's file lists.

## Evidence

Each run writes to `build\verify-evidence\<yyyyMMdd_HHmmss>_<label>\`. `Start-VerifyViewer` captures
`stdout.txt` and `stderr.txt` there. `Stop-VerifyViewer` copies the viewer's `logs\qt6_viewer_<ts>.log` in. Put
screenshots, `results.json`, and copies of the files the app produced (recordings, snapshots) in the same folder.
The folder sits under the ignored `build\`, and cleanup never deletes it.

A proof has to meet these standards:

- Act through the user's path: buttons, menus and file dialogs. Never call internals or test hooks.
- Record the action and the state it produced. For example, record the hovered column and the value the label
  shows, not just a final screenshot.
- Check side effects next to what is visible. A recording is only proven when the file in `bin\recordings` opens
  in `bin\ffprobe.exe` with the expected streams. A snapshot is only proven when its file exists in
  `bin\snapshots`.
- Use known fixtures with known values: `test_assets\gray10_in_16bit_{lsb,msb}_1024x256_full_gradient.tif`.
- When a check fails, report it with its evidence. Never loosen the expectation to make it pass.

## Cleanup

```powershell
Stop-VerifyViewer -Run $run
```

The helper closes the main window first, waits 10 s, and then kills **only the pid this run started**, after
checking that the process path matches. It removes the run file and keeps the evidence folder, whose path it
returns. Never kill by process name: the developer may be running their own qt6_viewer. After a failed or
aborted run, list `build\verify-run\*.json` and stop each listed pid with `Stop-VerifyViewer -Run <pid>`. Files
the app writes into `build\verify-release\bin\{logs,recordings,snapshots}` belong to the verify build. Copy what
you need into the evidence folder. Deleting the rest is optional.

## Helpers

- `scripts\build.ps1`: the isolated build (see Launch).
- `scripts\ViewerDriver.psm1`: the functions above. Import it with `Import-Module ... -Force` in every call.
- `scripts\journey-pixel-inspector.ps1`: a full worked journey (launch, doctor, drive, evidence, cleanup) and
  the template for new journeys. It exits 0 only when every check passes:

  ```powershell
  powershell -NoProfile -ExecutionPolicy Bypass -File .agents\skills\verify-qt6-viewer\scripts\journey-pixel-inspector.ps1
  ```

- `scripts\journey-gvfg-capture.ps1`: the hardware journey. It covers idle, Start, live tiles, frames flowing,
  Snapshot, Stop, Start again, and Record (add `-SkipRecording` to leave recording out). Exit 0 means every check
  passed, 1 means a check failed (its `results.json` names the check), and 2 means it could not be verified here
  (no device, or another viewer holds the card):

  ```powershell
  powershell -NoProfile -ExecutionPolicy Bypass -File .agents\skills\verify-qt6-viewer\scripts\journey-gvfg-capture.ps1
  ```

Script pitfalls that already cost a run:

- Windows PowerShell 5.1 reads BOM-less `.ps1` files as ANSI. A literal `·` or `×` in a pattern never matches
  the viewer's text, so keep patterns ASCII (`.`) or save the script with a UTF-8 BOM.
- Native file dialog controls expose no UIA patterns here, which is why `Set-ViewerFileDialog` uses Win32
  messages. The dialogs follow the Windows display language (Chinese on the dev PC), so match them by control
  id, never by caption.
- `Move-ViewerPointer` moves the user's real cursor and brings the dialog to the front. Posted mouse messages
  do not reach Qt's hover handling. Do not run hover journeys while someone is using the mouse.
- The verify build uses the console subsystem (`GVFG_VIEWER_ENABLE_CONSOLE=ON`), so a console window titled with
  the exe path opens beside the viewer. Closing it ends the viewer.
- UIA can still click main-window buttons while a modal message box is open. Close every `QMessageBox`
  (`Snapshot`, `Record`) as soon as it appears, or dialogs stack up.
- Widgets hidden for the current backend (for example `comboPreviewBitDepth` under GVFG) are missing from the UIA
  tree. Look them up with `-TimeoutSec 0` and treat `$null` as "hidden".
