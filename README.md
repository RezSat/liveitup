# LiveItUp

A portable Windows 10 x64 live wallpaper manager. Native Win32 interface, Windows Media Foundation video decoding and Direct3D 11 rendering. No Electron, browser runtime, Python, FFmpeg, installer or additional runtime package.

## Use

1. Extract the portable build into any writable folder, including another drive. Run LiveItUp.exe.
2. Paste a public Pinterest video pin (or a direct Pinterest CDN MP4) and click Download. Alternatively import a local MP4.
3. Select the saved video, rotate if needed, and choose Set wallpaper. The manager hides in the system tray.
4. Open the tray icon to change, rotate or delete videos. Stop restores the existing Windows wallpaper. Right-click the tray icon and choose Exit to terminate the app.

The Wallpapers folder beside the executable contains the videos and settings. Move the entire folder to another drive to relocate your library. The displayed storage is the sum of video file sizes as reported by Windows (compressed size where supported), not a measurement of the entire process or disk allocation. Inactive MP4 files are already compressed; the app attempts transparent lossless NTFS compression on import without claiming a guaranteed saving. It never re-encodes or stores separate frames. Individual videos are limited to 100 MiB. Import or download requires rights to use the video.

## Battery and memory

By default animation is disabled on battery, in Windows Battery Saver, when the screen is off, the session is locked, or a foreground application covers the monitor work area. For full-screen coverage the existing renderer pauses and resumes at the same position; for battery, sleep and lock transitions resources are released, leaving the normal Windows wallpaper. Ordinary windowed applications do not pause the wallpaper. Enable Animate on battery, even with Battery Saver if you accept extra power draw. This explicit opt-in overrides both the unplugged and Windows Battery Saver pauses; it does not change the system's Battery Saver setting. Screen-off, locked session, sleep, and covered desktop protections still apply. The library status reports the current pause reason. When eligible, the renderer samples new video frames at the source frame rate where timer and GPU throughput allow (up to roughly 60 FPS), muted, with a maximum 3840-pixel intermediate texture dimension. A modest sharpening filter helps enlarged video, and a short fade to the first decoded frame softens the loop boundary. Neither recreates missing source detail or guarantees gapless decoding. Media Foundation receives a D3D device manager to enable hardware decoding where supported. No software renderer fallback is provided. Decoder throughput is not necessarily limited to 15 FPS.

These are design choices, not measured RAM, power or battery-life results. No live animation can consume zero energy. Coverage detection checks the foreground window against the monitor work area; it does not calculate the combined coverage of multiple windows. Keeping animation active behind windowed apps uses additional power. Explorer's WorkerW integration is undocumented and must be validated on the target Windows 10 build. The desktop video spans the selected WorkerW area; independent multi-monitor support is not implemented.

## Pinterest

The importer follows HTTPS redirects to approved Pinterest hosts, reads publicly returned page content, locates progressive MP4 URLs, then streams the original video to a temporary file. It checks size and MP4 signature before publishing the file. It does not use cookies, account credentials, or third-party download services. HLS-only, GIF, private, login-gated, and external-host pins are not supported. A public page may expose related videos; verify the downloaded video before relying on it. No live pin has been validated yet.

## Build and verification

Build on a Windows development machine with Visual Studio C++ and CMake, not the target laptop:

    cmake -S . -B build -A x64
    cmake --build build --config Release
    ctest --test-dir build -C Release --output-on-failure

GitHub Actions builds the executable and packages a portable ZIP with a SHA-256 checksum. The release workflow can publish a prerelease candidate. Stable release requires target-machine testing.

Parser tests cover escaped MP4 URLs, duplicates, invalid domains, HTTP, port checks, and query strings. The following still require physical Windows 10 verification: public Pinterest video download, cancellation and failed imports, local playback and rotation, desktop show/hide, Explorer restart, power transitions, clean exit, actual executable size, RAM, CPU/GPU usage and battery impact. Compare idle and playback in Task Manager and measure discharge under matched workload and brightness before making performance claims.

## License

MIT.


## Processes and launch at startup

Open Processes from the main window or tray menu. Inspect Dell agents, ChatGPT desktop or Claude desktop to see currently matched processes, working sets and private commit. The sums are estimates, not a promise of recovered physical memory.

Stop Dell utilities requests administrator permission only for that operation. It stops SupportAssistAgent and DellTechHub without changing service startup types, then terminates only known Dell instrumentation, analytics, data manager, Core Services and UCA agents under Dell's Program Files directories. Dell driver updates, Free Fall Data Protection, and unrelated services are not targeted. Dell diagnostics and management tools may be temporarily unavailable, and agents may restart. Restart the services or reboot to restore their normal behavior.

ChatGPT and Claude cleanup matches the known Microsoft Store package family in the current Windows session, not browser tabs or generic WebView processes. Each action previews the matching processes and requires confirmation before closing them. Unsaved app work may be lost; apps may restart. Non-Store installations without the known package identity are not targeted.

Settings > Launch at startup (also available from the tray) adds or removes a current-user Windows Run entry. On sign-in LiveItUp starts in the tray, retaining the selected wallpaper and power policy. Startup is opt-in. Moving the portable executable requires re-enabling the option from its new location. No process monitoring or automatic cleanup runs in the background.

The experimental low-memory renderers remain opt-in via command-line flags; the GPU renderer is still the default. See docs/benchmarks.md for measured limitations.
