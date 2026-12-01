# Recording and snapshots

While capture runs, a user can record MP4 to a chosen file (split into 5- or 10-minute segments, with an audio
offset in ms) and save still snapshots in the format chosen under `GVFG RAW output`.

## Sub-features

- `rec-start-stop` covers `Record`, the save dialog `Choose Recording File`, recording, and then `Stop Rec` to
  finish.
- `rec-encoder` covers encoder choice. The recorder tries `h264_qsv` and then `libopenh264`, and uses the first
  that opens.
- `rec-segment` covers the `Recording segment` combo (`5 minutes`, `10 minutes`). Each segment is a separate file.
- `rec-audio-offset` covers the `Recording audio offset` spin box (ms). It persists in
  `HKCU\Software\GIGABYTE\GIGA_Utility`, `recording/gvfgAudioOffsetMs`.
- `snap-save` covers `Snapshot`, which writes four files to `bin\snapshots` and lists them in a message box.
- `folders` covers the `Open` menu entries `Snapshot Folder` and `Record folder`.

## How to get to it (user POV)

- The Capture Actions panel: `Record` (labelled `Stop Rec` while recording), `Snapshot`, `GVFG RAW output`,
  `Recording segment`, and `Recording audio offset`.
- The `Open` menu: `Snapshot Folder` and `Record folder`.

## Driving it with ViewerDriver

Preconditions:

- The GVFG capture recipe has reached the live state in this same run.
- Note the files already in `build\verify-release\bin\recordings` and `bin\snapshots`, so new ones can be told
  apart.

`scripts\journey-gvfg-capture.ps1` drives these steps after the capture steps. Use `-SkipRecording` to leave
recording out.

- **Snapshot.** Click `btnSnapshot`. Within about 1 s four new files appear in `bin\snapshots`:
  `snapshot_<yyyyMMdd_HHmmss_zzz>.png`, `.tiff`, `_source_yuy2.raw` (with `GVFG RAW output` =
  `Source RAW (YUY2/Y210)`), and `_source_yuy2.raw.json`. The JSON holds `width`, `height`, `pixelFormat`,
  `strideBytes`, and `frameId`. The raw size must equal `strideBytes * height` (1920x1080 YUY2: 3840 * 1080 =
  4147200 bytes). A message box titled `Snapshot` (`QApplication.QMessageBox`) lists the saved paths in
  `qt_msgbox_label`. Close it with `OK`. Copy the files into the evidence folder and look at the PNG.
- **Record.** Click `controlPanel.btnRecord`. The native dialog `Choose Recording File` opens in
  `bin\recordings`, suggesting `capture_<yyyyMMdd_HHmmss>.mp4`. Run
  `Set-ViewerFileDialog -Run $run -Title 'Choose Recording File' -Path "$($run.EvidenceDir)\rec.mp4" -AllowNew`
  (save dialogs use edit id 1001). The log shows `[GVFG][record] source_fps=...`,
  `segment_limit=600 s / 2 GiB`, `audio_offset=0 ms`, and then
  `[GVFG][record] video_encoder=<name>`, plus `(skipped: <error>)` when an earlier encoder failed to open.
  Within about 1 s the Recorder tile reads `Recording`. A failed start opens a message box titled `Record`
  instead, and the tile stays at `Standby`.
- **Finish.** After 15 s, click `btnRecord` (`Stop Rec`) again. An information box titled `Record` opens. Its
  text starts with `Record done`, followed by `file:<path>`, the total size, the resolution, the capture FPS,
  the record mode, and the encoder. Close it with `OK`. The Recorder tile returns to `Standby`, and the log
  shows `[GVFG][record] stopped frames_written=<n> frames_dropped=<n>`.
- **Check the file.** Run
  `build\verify-release\bin\ffprobe.exe -v error -show_entries format=duration:stream=codec_type,codec_name -of json <file>`.
  Expect an H.264 video stream at the capture size, with a duration of about 15 s. Expect an AAC stream only when
  the input carries audio. Save the JSON as evidence.
- **Proof.** Save the ffprobe JSON, the snapshot files, screenshots of the Recorder tile before, during and
  after, both message boxes, and the log.

## Gotchas

- On the dev PC (AMD Radeon, no Quick Sync) the log reads
  `video_encoder=libopenh264 (skipped: avcodec_open2 failed for h264_qsv ...)`, and stderr shows
  `[h264_qsv] Error creating a MFX session: -9`. That is expected there. 1080p60 recorded for 15.8 s with
  `frames_dropped=0`. Before the R1 fix (`92dfad8`), the recorder stopped at
  `h264_qsv`, and every recording on such PCs failed with a `Record` error box.
- The dev PC's SDI source carries no embedded audio. A direct SDK read gets 0 audio frames in 3 s, even though
  the audio format reports 48000 Hz, 2 ch, 16 bit. So the MP4 has no audio stream (stderr shows `[aac] Qavg: nan`),
  and the AAC path is still unverified there. Use a source with embedded audio to prove it.
- Clicking `Record` while the `Record` error box is still open opens a second `Choose Recording File` dialog.
  Close each message box as soon as it appears. The journey does this.
- Without a running capture, `Record` and `Snapshot` are still enabled but have nothing to save. Do not take a
  warning there as proof of anything.
- Closing an old segment file runs in one background job, so the next segment and Stop wait for it. A short
  recording can finish a moment after Stop. Poll for the file, and do not sleep for a fixed time.
- The audio offset setting is shared with the developer's own viewer through the registry. Restore its old value
  after changing it.
- The limits are documented in `sdk\recording\RECORDING_SEGMENTS.md` and `RECORDING_SYNC.md`, and the encoder
  order in `docs\FFMPEG_RELEASE.md`. Read them before asserting on segment boundaries, A/V offset, or encoder
  choice.
