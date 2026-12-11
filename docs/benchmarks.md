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
