# Pixel Inspector

Pixel Inspector lets a user open a captured RAW frame or a TIFF, see it fitted in the view, hover to read the
decoded sample value at any pixel, and zoom, reset, or go fullscreen to inspect it.

## Sub-features

- `pi-open-tiff` opens a TIFF through the file dialog and reports its size.
- `pi-hover-value` shows `Pixel (x, y) . 16-bit decoded values . v` for the pixel under the cursor.
- `pi-open-raw` opens a `.raw` frame using the Format, Width, Height, and Stride fields and `Load / Apply`.
- `pi-navigate` steps to the previous or next file in the same folder.
- `pi-view` covers `Reset View`, `100%`, `Fullscreen (F11)`, Esc to leave fullscreen, and the zoom label.

## How to get to it (user POV)

- The `Open Pixel Inspector` button in Capture Actions (visible with `-raw` or `-all`).
- The `Open` menu, then `Open Pixel Inspector...` (same switches).
- `Open File...`, `Previous`, and `Next` inside the dialog.

## Driving it with ViewerDriver

Preconditions:

- `$run = Start-VerifyViewer -ViewerArgs '-raw' -Label 'pixel-inspector'`, and the doctor reports `Healthy`.
- The test_assets TIFFs exist. Each holds a 10-bit ramp across 1024 columns. The LSB file stores the column, and
  the MSB file stores column * 64.

- **Open from the button.** Click `Open Pixel Inspector`. Run
  `Invoke-ViewerElement (Find-ViewerElement -Root (Get-ViewerWindow -Run $run) -AutomationId 'QApplication.MainWindow.centralwidget.controlPanel.btnOpenRawInspector')`.
  The native dialog `Open RAW or TIFF` opens immediately.
- **Pick the file.** Run
  `Set-ViewerFileDialog -Run $run -Title 'Open RAW or TIFF' -Path test_assets\gray10_in_16bit_lsb_1024x256_full_gradient.tif`.
  The window `Pixel Inspector` (`QApplication.RawInspectorDialog`) shows the path in its first `QLabel`, and the
  status `QLabel` reads `TIFF · 1024 × 256`. Format, Width, Height, Stride, and `Load / Apply` are disabled for TIFF.
- **Hover.** Run
  `$orig = Move-ViewerPointer -Window $dlg -Element (Find-ViewerElement -Root $dlg -AutomationId 'QApplication.RawInspectorDialog.RawPreviewWidget.QWidget') -X 0.5 -Y 0.5`,
  read the status label, and then run `Restore-ViewerPointer $orig`. At the center the label reads
  `Pixel (512, 128) · 16-bit decoded values · 512`. For the MSB file the value is `32768`.
- **Second file through the dialog's own entry.** Click `Open File...` in the dialog
  (`Find-ViewerElement -Root $dlg -Name 'Open File...' -ControlType Button`) and pick the MSB file. `Previous`
  becomes enabled, and `Next` is disabled because the MSB file is the last one in the folder.
- **Proof.** Run `Save-ViewerScreenshot -Window $dlg -Path "$($run.EvidenceDir)\pixel-inspector-<file>.png"` per
  file, and write the hover table to `results.json`. All of this is scripted in
  `scripts\journey-pixel-inspector.ps1` (3 columns x 2 files, exit 0 = proven).

## Gotchas

- Opening from the button goes straight to the file dialog. If you cancel it, the inspector still opens, empty.
- The first pointer move into the window is taken as an enter. `Move-ViewerPointer` moves twice for this reason.
  A single `SetCursorPos` leaves the label at `TIFF · ...`.
- The image view is a native D3D child window. Posted `WM_MOUSEMOVE` messages to it, or to the dialog, never
  update the label. Only a real cursor move does.
- LSB-aligned 10-bit data looks almost black at 16-bit scale. That is correct. Use the MSB file for a visual check.
- The labels contain `·` and `×`. Windows PowerShell 5.1 scripts without a BOM must match them with `.`.
- `pi-open-raw`, `pi-view`, and fullscreen are not yet scripted. Drive them with the same helpers, and add
  observed texts here.
