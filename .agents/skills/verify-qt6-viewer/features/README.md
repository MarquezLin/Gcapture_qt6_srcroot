# qt6_viewer verification map

This folder is the maintained source for verifying what a user can do in qt6_viewer. Read this index before you
drive the app. Then follow the matching feature file as the recipe, and cover every entry point it lists.

## Baseline preconditions

- `scripts\build.ps1` has built `build\verify-release\bin\qt6_viewer.exe` from the working tree under test.
- `Import-Module .\.agents\skills\verify-qt6-viewer\scripts\ViewerDriver.psm1 -Force` runs in every PowerShell call.
- Each recipe launches its own instance with `Start-VerifyViewer` and the switch the feature needs (`-raw`, `-dicom`,
  `-osd`, `-register`, or `-all`), and passes `-Label <feature-id>`.
- `Test-VerifyViewer -Run $run` reports `Healthy : True` before any driving.
- Capture features also need `DeviceCount` of 1 or more and an empty `OtherViewers`. Without both, report the
  feature as not verified, with the doctor output attached.
- Never drive an instance this run did not start.

## Driving conventions

- Find widgets by AutomationId (`QApplication.<Window>.<objectName path>`). For unnamed widgets that share an id,
  match by `-Name` (the button text). Never drive by screen coordinates, except for a hover inside an image view,
  which uses fractions of that view.
- Wait for the observable state with `Find-ViewerElement` or a polling loop, not with fixed sleeps.
- Native file dialogs: `Set-ViewerFileDialog` with the dialog title the app sets (`Open RAW or TIFF`,
  `Open DICOM File`, `Choose Recording File`).
- Fixtures: `test_assets\gray10_in_16bit_{lsb,msb}_1024x256_full_gradient.tif` (repository) and
  `build\verify-fixtures\ramp256x64.dcm`, which the DICOM recipe generates.

## Proof and skip reporting

- Save proof under `$run.EvidenceDir`: one screenshot per proven state, a `results.json` that pairs each action
  with the observed text, `doctor.json`, and the viewer log that `Stop-VerifyViewer` copies there.
- A state change needs both the action and the resulting text, for example the hovered column and the value the
  label shows.
- Files the app writes (recordings, snapshots) are part of the proof. Copy them, or their `ffprobe` output, into
  the evidence folder.
- Report an unreachable entry point with the attempted step and the unmet precondition. Do not count it as
  verified through another path.

## Feature entry contract

Each feature file has an H1 title, one paragraph on the user-visible behavior, and then exactly these H2 sections
in this order: `Sub-features`, `How to get to it (user POV)`, `Driving it with ViewerDriver`, `Gotchas`.

## Features

- [Pixel Inspector](./pixel-inspector.md) opens RAW and TIFF frames and shows decoded sample values under the
  cursor. Runs offline. Proven by `scripts\journey-pixel-inspector.ps1`.
- [DICOM Viewer](./dicom-viewer.md) opens DICOM files and folders, steps through series and slices, applies
  window center and width, and shows pixel values on hover. Runs offline with a generated fixture.
- [Display Output Info](./display-output-info.md) shows the preview path, GPU, and connected display details.
  Runs offline.
- [GVFG capture and preview](./gvfg-capture.md) covers device selection, Start and Stop, live status tiles, and
  fullscreen preview. Needs a card and a signal. Proven by `scripts\journey-gvfg-capture.ps1`.
- [Recording and snapshots](./recording-snapshot.md) covers MP4 recording with segments and audio offset, and
  snapshots to `bin\snapshots`. Needs a card and a signal. Snapshots and H.264 recording are proven, the latter
  through the software-encoder fallback. Recorded audio is not proven yet, because the dev PC's source has none.
