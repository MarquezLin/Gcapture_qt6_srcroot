# GVFG capture and preview

Capture lets a user pick a GVFG card channel and pixel format, start a live preview, watch the signal, frame
rate, format, and audio tiles update, toggle fullscreen preview, and stop cleanly so capture can restart.

## Sub-features

- `cap-device` lists GVFG devices in `comboDevice` under backend `GVFG Direct`.
- `cap-start` starts capture and preview. The tiles go live within about 2 s.
- `cap-status` covers the Signal, Frame Rate, Format, Audio, and Recorder tiles while capturing.
- `cap-restart` covers Stop and then Start again on the same device, with no stale state.
- `cap-preview-fullscreen` covers the `Fullscreen` button in Live Preview.
- `cap-options` covers Pixel format, Zero-copy, audio monitoring, Volume, and A/V sync, all chosen before Start.
  The Preview bit-depth combo is hidden under the GVFG backend, so UIA does not list it.

## How to get to it (user POV)

- The Video Source panel: Device, Backend, Pixel, Zero-copy, Audio, Volume, and A/V sync.
- The Capture Actions panel: `Start` and `Stop`.
- The Live Preview panel: `Fullscreen`.

## Driving it with ViewerDriver

Preconditions:

- A GVFG card is installed, its driver is loaded, and a live signal is on channel 0. Record the source and format
  in the evidence. On the dev PC the card is `GIGABYTE SDI VFG100 WDF #1`, with SDI 1920x1080 at 60 fps from
  another PC's desktop.
- `$run = Start-VerifyViewer -ViewerArgs '-all' -Label 'gvfg-capture'`. `Test-VerifyViewer` reports `Healthy`,
  `DeviceCount` of 1 or more, and an empty `OtherViewers`.

`scripts\journey-gvfg-capture.ps1` drives every step below and asserts the texts quoted here.

- **Idle baseline.** The tiles read Signal `Waiting`, Frame Rate `-- fps`, Format `Preview: Auto`, Recorder
  `Standby`, and badge `READY FOR SIGNAL`. The status bar reads `Idle`, and `previewHint` reads
  `No active capture session.`. The Audio tile reads `Disabled` before the first start and `Standby` after a stop.
- **Pick the device.** `Get-ViewerText` on `comboDevice` must name the card. To change it, expand the combo
  (`ExpandCollapsePattern`) and invoke the list item by its name.
- **Start.** Run `Invoke-ViewerElement` on `controlPanel.btnStart`. Within about 1 s, Signal reads
  `Waiting for frame` and Format reads `--`. Within about 2 s the tiles are live: Signal `1920 x 1080`, Frame Rate
  `60.00 fps | #<frame>`, Format `YUY2 · 8-bit`, Audio `Monitoring (GVFG WASAPI)`, and badge `CAPTURING`. The
  status bar reads `GVFG | 60.00 fps | frames=<n> | Zero-copy`, and `previewHint` reads
  `Live render is active in the center preview.`. Assert the pattern (`^\d+ x \d+$`, `^\d+(\.\d+)? fps \| #\d+$`),
  not the 60, because the rate depends on the source.
- **Frames flow.** Read Frame Rate twice, 3 s apart. The `#` counter must grow, by about 180 at 60 fps.
- **Stop.** Run `Invoke-ViewerElement` on `controlPanel.btnStop`. Within about 1 s every tile is back at its
  idle value, and the status bar reads `Idle`.
- **Restart.** Start again. The tiles are live again within about 2 s (seen at 59.99 to 60.01 fps). This proves
  teardown left nothing behind.
- **Proof.** Save a screenshot per state (idle, running, stopped, running again), the tile texts in
  `results.json`, and the log. The log shows `[GVFG] started deviceIndex=0 channel=0` and a `[GVFG][signal]` block
  with `connected=1 ... width=1920 height=1080 format=YUY2 bit_depth=8`.

## Gotchas

- With no device, `btnStart` is disabled. `Invoke-ViewerElement` throws `is disabled`. Report that as not
  verified, not as failed. The journey exits 2 in that case.
- `btnStart` stays enabled while capturing. Pressing it again is ignored, and the status bar shows
  `Capture is already running.`.
- Audio monitoring follows the viewer's saved setting (on, on the dev PC), so starting capture plays the input's
  sound on the PC.
- A/V sync is disabled while capturing or when audio monitoring is off. Set it before Start.
- The card is exclusive. A second viewer (the developer's own, or a stale verify instance) makes Start fail.
  Check `OtherViewers`.
- If the audio output fails, monitoring turns off with one non-modal warning while video continues. Do not treat
  that warning as a capture failure.
- `cap-preview-fullscreen`, the other pixel formats (Y210), and Zero-copy off are not scripted yet. Drive them
  with the same helpers, and add the observed texts here.
