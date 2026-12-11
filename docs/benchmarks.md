# Pinterest benchmark

## Pin 1078612179540486076

URL: https://www.pinterest.com/pin/1078612179540486076/

Test date: 2026-12-11. Device: Dell Latitude 5400. Application: v0.1.0-rc.1.

Acceptance: paste the pin into the app, download the intended video, save a valid MP4, report its storage size, then verify playback and rotation on the desktop. No additional software installation.

Observed:
- Submitted the URL to the real Windows GUI via Win32 window messages.
- App reported: "No public MP4 found. Try a direct Pinterest MP4 link or import a local MP4."
- Library remained empty (0 videos, 0 B).
- A separate anonymous browser-user-agent HTTP request received HTTP 200 with an empty title and no matching MP4, M3U8 or GIF URLs.
- The anonymous PinResource request received HTTP 403. No attempt was made to circumvent that denial.
- The public Pinterest widget metadata endpoint returned HTTP 200 with `{"error":"Not found","id":"1078612179540486076"}`.

Result: download acceptance failed. The pin may be unavailable to anonymous clients; the exact reason is not established. Playback, rotation, video storage and active power measurements cannot be evaluated from this pin yet. Retest with a publicly accessible video pin or a user-provided authorized MP4. Do not label this benchmark passed based on a different pin or a synthetic video.

## Retest after pin was made public

The owner confirmed the pin had accidentally been private and made it public. Retested on the same Dell and same release candidate without code changes or third-party software installation.

- Real GUI download completed with "Video saved. Select it and set wallpaper."
- Library displayed 1 video / 552.5 KB stored.
- Saved file: Wallpaper-20261211-191055.mp4, 565725 bytes.
- The public page exposed one progressive MP4: https://v1.pinimg.com/videos/iht/expMp4/62/16/5a/62165a0f66af6a0db73b8a7763e8cf30_720w.mp4
- Independent CDN fetch and local file SHA-256 comparison matched exactly.
- Windows Shell media properties: 736 x 414, 30 fps, duration 5.109 seconds, video bitrate 828952 bits/s.
- Set wallpaper command persisted the correct active file in settings.ini.
- Laptop was running on battery (PowerLineStatus Offline). Battery animation remains disabled by default. Active rendering and rotation were not verified.
- With the active selection saved but playback paused, process working set was 18194432 bytes and private memory 4448256 bytes (single snapshot).

Result: public pin download, byte integrity, file metadata, storage reporting and active selection passed. Desktop rendering, rotation and active playback power measurement remain outstanding.

## 0.1.1 release candidate: desktop playback retest

Device: same Dell Latitude 5400, 1366 × 768 screen, connected to AC power. Benchmark source remains 736 × 414 at 30 FPS. Public pin exposes only one progressive MP4; its HLS master lists a maximum resolution of 736 × 414. No higher-resolution source was obtained. Sharpening improves perceived edges but cannot restore source detail.

- Build 48795761922: compilation, parser test and package passed. Executable: 410624 bytes; published ZIP: 208398 bytes.
- Upgraded existing portable executable after ZIP checksum and self-test passed; preserved library.
- Captured actual wallpaper from desktop. Over 11.75 seconds (more than two source video durations), 12/12 sampled exposed-region image hashes differed and all 12 wallpaper window handles were identical. This does not establish frame-perfect or gapless looping.
- Opened a new 420 × 260 Notepad window. Notepad had foreground focus for 7/7 samples; exposed desktop region changed in all 7 samples and the wallpaper HWND remained unchanged. Inspected screenshot showing Notepad over the animated wallpaper.
- Active playback snapshot: working set 110755840 bytes, private memory 84074496 bytes. Process CPU time increased 1.41 seconds during 11.75 seconds wall time (approximately 12% of one logical core). These are short observations, not battery-discharge measurements.
- Full-screen pause/resume transition and crossfade visual smoothness still need targeted verification. Icon is embedded in the binary; artwork source is src/liveitup.svg. No dependencies were installed on the Dell.

## Memory comparison: 720p rotated video

Dell Latitude 5400, Intel i5-8265U, UHD Graphics 620, 1366 × 768 display, AC power. Source: 720 × 1280, 30 fps, 10.242 seconds, 2403647 bytes; rotation 270 degrees.

The test exposed the desktop behind a small Notepad window and sampled ten working-set/private-memory measurements and screen-region hashes over about 10.4 seconds. CPU is process CPU time divided by elapsed wall time, expressed relative to one logical processor.

| Renderer | Mean working set | Mean private committed | Process CPU | Distinct frames |
| --- | ---: | ---: | ---: | ---: |
| 0.1.1 GPU | 99.1 MiB | 81.7 MiB | 8.1% | 10/10 |
| Invalid alternate launch (GPU actually selected) | 94.4 MiB | 76.6 MiB | 3.9% | 10/10 |

The alternate launch was invalid: PowerShell appended a trailing space and exact raw-command-line matching selected GPU instead. This row is retained solely for audit history, not a comparison. Short CPU measurements do not measure GPU or battery power. The separate cache experiment is intended to remove MP4 decoding from the steady-state process. GPU remains the default until comparison and workflow validation support a change.

### Corrected experiment results

The initial cache benchmark also inadvertently launched GPU due to the same argument parsing issue. Launch flags are now parsed with CommandLineToArgvW (commit 27e16d1), removing that ambiguity.

- The native cache builder in 0.1.3-rc.1 failed with exit code 9. A diagnostic build records the underlying error, but has not been tested on the device.
- A reference cache produced using an already-installed FFmpeg contained 306 JPEG frames and was 27.59 MiB. This is a benchmark-only workaround, not an app dependency or proof that native preparation works.
- Confirmed cache renderer (window title and WindowsCodecs module): mean working set 18.7 MiB, private commit 7.2 MiB, CPU 90.6% of one logical core over 10.3 seconds. The final screenshot showed another application covering the desktop, so visible animation/frame throughput was not validated. Not approved for default use.
- Confirmed Source Reader renderer: 21.6 MiB working set, 4.6 MiB private commit, but the desktop was covered throughout and CPU was 0%; this is not an active-playback measurement.
- Original 0.1.1 application was restored and temporary experiment binaries/reference cache removed. Original videos and settings preserved. No additional software installed.

Result: GPU baseline is verified, low-memory architecture is promising, but active playback RAM and power acceptance remain unmet. Do not claim a production memory improvement based on these experiments.


## Instrumented renderer comparison (0.1.6 RC1/RC2)

Same Latitude 5400 and rotated 720p benchmark. A standalone full-screen playback window renders for 3 seconds of warm-up followed by 12 seconds of instrumented measurement. Actual presentation calls are counted and timed; process memory is sampled every 500 ms. No normal LiveItUp instance runs concurrently.

| Renderer | Mean working set | Sampled peak | Private commit | CPU, one logical core | Presented FPS | P95 gap | Max gap |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| D3D11 Media Engine | 86.249 MiB | 87.387 MiB | 76.351 MiB | 7.55% | 29.08 | 47.13 ms | 440.10 ms |
| DXVA2 / D3D9 | 79.634 MiB | 80.344 MiB | 76.459 MiB | 4.55% | 29.98 | 37.88 ms | 42.09 ms |
| Source Reader RGB / GDI | 38.908 MiB | 39.457 MiB | 26.188 MiB | 83.50% | 12.53 | 121.51 ms | 148.95 ms |

The initial RC1 Source Reader paths failed on format negotiation. RC2 handles output media type changes and produced the measurements above. Early link failures were corrected before RC1. All successful tests were on AC; battery discharge unavailable. Presentation counts are application-level, not optical display timing. DXVA2 is smoother in this short run and uses less process CPU, but remains above the 25 MiB target. Source Reader RGB is unsuitable at this frame rate. No working-set trimming or memory-accounting workaround was used. The original installed application was restored after the comparison.


### Lossless delta replay (0.1.6 RC3)

The offline experiment renders each source frame at the display size and rotation into a 24-bit DIB, XORs it against the preceding frame and compresses the delta using the Windows XPRESS API. Playback is designed to decode into a bounded scratch buffer and present a persistent bitmap without Media Foundation or a Direct3D device.

The Windows build and self-test passed. On the target laptop the preparation exited with code 9 after 16.5 seconds: the cache exceeded its 512 MiB cap. No playback RAM, frame-rate or power results were collected. This design is not acceptable for the original storage constraint and remains a benchmark-only experiment. Temporary cache files and the test executable were removed; the installed 0.1.5 application was restored.

The reproducible comparison command is `LiveItUp.exe --benchmark gpu|dxva|lean|delta <video> <rotation:0-3> <log>` (choose one renderer). The optional `tools/benchmark.ps1` script runs alternating comparisons and samples battery discharge when AC is disconnected. Its battery measurement has not yet been executed on the target; short discharge-rate samples alone do not establish battery life. The acceptance target (under 25 MiB during smooth active playback without increased power draw) remains unmet.
