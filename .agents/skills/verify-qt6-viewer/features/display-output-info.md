# Display Output Info

Display Output Info lets a user read which preview path and GPU the viewer uses and what the connected displays
report. A user opens it when a preview looks wrong on one monitor.

## Sub-features

- `doi-open` opens the `Display Info` dialog from the View menu.
- `doi-preview-path` shows the preview path line (`GVFG preview path`, `DirectShow preview path`, or
  `Preview path: unknown`).
- `doi-preview-gpu` shows the GPU line (`Preview GPU: <adapter> (DXGI index n)`, or a `not reported` line when no
  preview is running).

## How to get to it (user POV)

- The `View` menu, then `Display Output Info...`.

## Driving it with ViewerDriver

Preconditions:

- `$run = Start-VerifyViewer -ViewerArgs '-all' -Label 'display-output-info'`, and the doctor reports `Healthy`.

- **Open.** Run `Select-ViewerMenuItem -Run $run -Menu 'View' -Item 'Display Output Info...'`. The window
  `Display Info` (`QApplication.DisplayInfoDialog`) appears.
- **Read.** Run
  `Get-ViewerText (Find-ViewerElement -Root (Get-ViewerWindow -Run $run -Name 'Display Info') -AutomationId 'QApplication.DisplayInfoDialog.plainTextInfo')`.
  With capture idle on the dev PC, the text was:
  `Desktop: 1920x1080 @ 144.00 Hz, 32 bpp`, `Output Color Depth: 8 bpc`, `Output Color Format: RGB`,
  `Output Dynamic Range: Full`, `Color Space / HDR: SDR (BT.709)`, `GVFG preview path`,
  `Preview Render Format: (unknown)`, and `Preview GPU: not reported by GVFG preview helper`.
  Assert on the line labels. Their values depend on the monitor.
- **Close.** Click `OK` (`QApplication.DisplayInfoDialog.buttonBox.QPushButton`, `-Name 'OK'`).
- **Proof.** Save the text to `display-info.txt` and take a screenshot of the dialog.

## Gotchas

- `Get-ViewerText` reads the whole `plainTextInfo` text through `ValuePattern`. Split it on newlines.
- The GPU line only names an adapter while a preview is running. Pair it with the capture recipe on a machine
  with a card.
