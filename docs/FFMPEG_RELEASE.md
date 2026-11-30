# FFmpeg Release Requirements

Customer release packages must use an LGPL shared FFmpeg build.

Required FFmpeg build properties:

- Shared libraries/DLLs are used.
- The FFmpeg configure line does not contain `--enable-gpl`.
- The FFmpeg configure line does not contain `--enable-nonfree`.
- GPL-only encoders are not used by the SDK recorder.

The SDK recorder (GVFG and DShow recording) tries LGPL-compatible FFmpeg encoders in this order and
uses the first one that opens:

- `h264_qsv`, then `libopenh264`, for 8-bit H.264/AVC output.
- `hevc_qsv`, then `libkvazaar`, for HEVC/H.265 output from 10-bit input formats (DShow only;
  GVFG recording always writes H.264).

The Quick Sync encoders open only on PCs with Intel graphics. Other PCs fall back to the software
encoder, and the viewer log shows `[GVFG][record] video_encoder=<name>`, with the encoder that failed
to open under `skipped:`. `libkvazaar` in the bundled build encodes 8-bit 4:2:0 only, so without Quick
Sync a 10-bit source is recorded as HEVC Main (8-bit), not Main10.

Before shipping:

1. Run `third_party\ffmpeg\bin\ffmpeg.exe -version`.
2. Confirm the `configuration:` line does not include `--enable-gpl` or `--enable-nonfree`.
3. Include FFmpeg notices, LGPL license text, source availability, and the exact
   FFmpeg build/source information with the customer package.
4. Configure normally. CMake always rejects missing, uninspectable, GPL, or nonfree FFmpeg builds.

`pack_qt6_viewer.bat` also checks the local FFmpeg build and stops packaging when
GPL or nonfree flags are detected.

## Recording filter graph and commercial distribution

The recorder uses libavfilter buffer/abuffer, fps, aresample, aformat and
buffer sinks. These do not require enabling GPL or nonfree components.
Both GVFG and DirectShow share this recorder. Runtime checks reject non-LGPL
avcodec, avformat, avfilter and swscale libraries. The executable configure
check and DLL license check are safeguards, not a full dependency license audit.

The bundled build inspected on 2026-11-04 identifies as
N-125019-g6698195dc4-20260614, has --enable-version3 --enable-shared
--disable-static, and its LICENSE.txt is LGPL v3. Do not describe this specific
build as LGPL 2.1. Recheck the actual shipped DLLs whenever the build changes.

Commercial/closed-source distribution is possible under the applicable LGPL
conditions. Before selling/distributing a package:

- Include the actual LGPL license and required copyright/third-party notices.
- Provide the exact corresponding FFmpeg source, modifications, configuration
  and build materials in a manner satisfying the applicable LGPL/GPL terms.
  A generic ffmpeg.org link or git revision alone is not a source distribution.
- Preserve the user's ability to replace the dynamically linked LGPL libraries;
  ensure the EULA permits the required reverse engineering for debugging
  modifications. Check installation-information obligations if applicable.
- Audit enabled external libraries separately. H.264, HEVC and AAC patent/license
  obligations are separate from the FFmpeg software copyright license.

pack_qt6_viewer.bat includes LICENSE.txt, this guide and ffmpeg -version output.
It does not obtain corresponding source or verify patent grants, EULA compliance,
all third-party notices, or an entire product's legal compliance. Source and
release-document completion remain shipment requirements.

References: https://ffmpeg.org/legal.html and https://ffmpeg.org/doxygen/trunk/md_LICENSE.html
