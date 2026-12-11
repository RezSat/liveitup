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
