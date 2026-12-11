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
