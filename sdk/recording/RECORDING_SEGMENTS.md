# Recording segment limits

- GVFG and DirectShow both use the shared FFmpeg recorder with two limits:
  the selected 5/10-minute duration and a 2 GiB capacity limit.
- Whichever limit is reached first requests a new segment at the next video keyframe.
- The selected filename is the first segment; later segments append `_002`, `_003`, etc.
- Switch containers on a video key packet, without resetting the video/AAC encoders.
- Finalize the previous container on one background worker so writing its trailer
  and closing the file do not block encoding the new segment. Background errors
  are reported during subsequent writes or Stop; Stop waits for completion.
  At most one old container is pending. If it is still finishing at the next
  rollover, wait rather than accumulate workers or open files. Opening the new
  file and writing ordinary packets can still block on storage.
- Timestamps in each segment are rebased to the new video keyframe; negative AAC
  preroll timestamps are possible at the boundary.
- Begin looking for a keyframe 64 MiB before the target. If no keyframe arrives
  before the safety threshold, stop rather than exceed the target.
- Check available space at start and at most once per second during writes.
  Reserve 256 MiB for queued packets and finalization. This cannot prevent an
  unrelated application from exhausting the disk between checks.
- Never overwrite an existing subsequent segment. Report write, trailer, and
  file-close failures; do not claim a failed segment is playable.

## Automated verification (2026-10-27)

Synthetic H.264/AAC and video-only recordings passed independent segment decoding
and timestamp checks. A test-local 1.5-second trailer delay blocked the original
writer for about 1.5 seconds; with background finalization, tested writes remained
below 5 ms and Stop waited for the outstanding trailer. Tests also covered five
consecutive segments, background failure reporting on writes and Stop, reopening
after failure, and refusing to overwrite an existing `_002` file. These tests do
not replace live capture/storage validation.

## Manual verification (hardware validation still required)

1. Build in Qt Creator. For a short capacity test, temporarily set
   `cfg.segment_bytes` to `8ULL * 1024 * 1024`, record several segments with
   audio, then restore `2ULL * 1024 * 1024 * 1024` before normal use.
2. Check every segment with `ffprobe` and play each independently. Check the
   first video frame, the end of the old segment, AAC timestamps, and audible
   A/V alignment across boundaries. Encoder key flags must produce independently
   decodable segments on the actual installed encoder.
3. Pre-create a `_002` file: recording must stop with an error and preserve it.
4. Use a disposable test volume with less than 256 MiB free: recording must
   refuse to start. With a nearly full test volume, verify clean stop while recording.
   Do not fill the system disk for this test.
5. Perform a real long recording on FAT32; verify files stay below its limit.
6. For both GVFG and DirectShow, verify the 5-minute and 10-minute choices,
   cancellation, ordinary Stop, and capture format changes. Confirm that the
   duration and capacity limits can each independently trigger rollover.

No hardware, runtime, build, or recovery guarantee follows from source checks.
