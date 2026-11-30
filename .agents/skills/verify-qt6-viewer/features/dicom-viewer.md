# DICOM Viewer

DICOM Viewer lets a user open a DICOM file or scan a folder of series, pick a series and slice, apply a window
center and width, and read stored and displayed pixel values under the cursor.

## Sub-features

- `dcm-open-file` opens one `.dcm` file and shows its size, photometric model, bit depth, and frame index.
- `dcm-open-folder` scans a folder, fills the Series combo, and enables the Slice spin box.
- `dcm-hover-value` shows the stored and display values at the hovered pixel.
- `dcm-window` applies Window Center and Window Width with `Apply Window`.
- `dcm-view` covers `Reset View`, `100%`, and `Fullscreen (F11)`.

## How to get to it (user POV)

- The `Open` menu, then `Open DICOM Viewer...` (visible with `-dicom` or `-all`).
- `Open File...` and `Open Folder...` inside the dialog.

## Driving it with ViewerDriver

Preconditions:

- The fixture exists. Create it once:
  `Add-Type -AssemblyName System.Drawing`, draw a 256x64 24-bit BMP whose column x is gray level x, save it as
  `build\verify-fixtures\ramp256x64.bmp`, and then run
  `E:\Projects\CaptureCard\DCM_\dcmtk-install\bin\img2dcm.exe -i BMP build\verify-fixtures\ramp256x64.bmp build\verify-fixtures\ramp256x64.dcm`.
- `$run = Start-VerifyViewer -ViewerArgs '-dicom' -Label 'dicom-viewer'`, and the doctor reports `Healthy`.

- **Open the dialog.** Run `Select-ViewerMenuItem -Run $run -Menu 'Open' -Item 'Open DICOM Viewer...'`. The
  window `DICOM Viewer` (`QApplication.DicomViewerDialog`) appears, with its pixel label reading
  `Pixel: move cursor over image`.
- **Open a file.** Click `Open File...` (`-Name 'Open File...' -ControlType Button`), and then run
  `Set-ViewerFileDialog -Run $run -Title 'Open DICOM File' -Path build\verify-fixtures\ramp256x64.dcm`. The first
  `QLabel` shows the path, and a `QLabel` reads `256 × 64 | RGB | 8-bit stored | Frame 1/1`.
- **Hover.** Hover the center of `QApplication.DicomViewerDialog.RawPreviewWidget.QWidget` with
  `Move-ViewerPointer`. The label reads
  `Pixel (128,32) | Stored R=128 G=128 B=128 | Display RGB16=32896,32896,32896`, because the stored value equals the
  column and the display value is the stored value * 257.
- **Proof.** Take a screenshot of the dialog, and record the hover text and the file label in `results.json`.

## Gotchas

- The fixture is RGB Secondary Capture. It does not exercise grayscale windowing. `dcm-window` needs a
  MONOCHROME2 file. img2dcm cannot make one from BMP, so get a real CT or MR sample and record its source here.
- `Open Folder...` uses a native folder picker (`Open DICOM Folder`), and `Set-ViewerFileDialog` has not been
  proven on it.
- The hover label uses `(x,y)` with no space, unlike Pixel Inspector's `(x, y)`.
- The `Open DICOM Viewer...` menu item is hidden unless `-dicom` or `-all` is passed.
  `Select-ViewerMenuItem` then fails with a not-found message, not a disabled one.
