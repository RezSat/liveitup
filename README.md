<p align="center">
  <img src="src/liveitup.svg" width="96" height="96" alt="LiveItUp logo">
</p>

<h1 align="center">LiveItUp</h1>

<p align="center">A portable live wallpaper manager for Windows.</p>

<p align="center">
  <a href="https://github.com/RezSat/liveitup/releases/tag/v0.1.9">v0.1.9</a> ·
  <a href="https://github.com/RezSat/liveitup/actions/workflows/windows.yml">Windows build</a> ·
  <a href="LICENSE">MIT</a>
</p>

I built LiveItUp for my Dell Latitude 5400. It has 8 GB of RAM, integrated graphics and spends most of its time running development tools. I wanted animated wallpapers without dedicating another application's worth of resources to the desktop.

It's written in C++17 using Win32, Media Foundation and Direct3D 11. The v0.1.5 x64 executable was 462 KiB.

## Download and usage

[**LiveItUp for Windows x64 (.zip)**](https://github.com/RezSat/liveitup/releases/download/v0.1.9/LiveItUp-win-x64.zip) · [SHA-256](https://github.com/RezSat/liveitup/releases/download/v0.1.9/LiveItUp-win-x64.sha256)

Extract the ZIP to a writable folder, such as `%USERPROFILE%\Documents\LiveItUp`, and run `LiveItUp.exe`. The current version appears in the window title and the executable's Windows Properties → Details tab. Tested on Windows 10 x64 with standard Windows media components.

1. Paste a public Pinterest video pin and click **Download**, or click **Import MP4** to add a local video.
2. Select a video in the library. Use **Rotate 90 deg** if needed, then click **Set wallpaper**.
3. Close the library window to keep LiveItUp in the tray. Right-click its icon to reopen the library, stop the wallpaper or exit.
4. Enable **Settings → Launch at startup** if you want LiveItUp to start when you sign in.
5. Enable **Animate on battery** if you want playback while unplugged, including with Windows Battery Saver enabled. Leave it unchecked to conserve power.

The library displays storage usage; **Delete** removes the selected video after confirmation. **Stop wallpaper** restores the normal Windows desktop without deleting videos.

Videos and preferences live in `Wallpapers/` beside the executable. Back up that directory before upgrading. Exit LiveItUp before replacing the executable or moving its folder; re-enable startup from the new location.

Verify the ZIP against the supplied SHA-256 file before extracting:

```powershell
(Get-FileHash .\LiveItUp-win-x64.zip -Algorithm SHA256).Hash -eq (Get-Content .\LiveItUp-win-x64.sha256 -Raw).Trim()
```

Use the [stable release](https://github.com/RezSat/liveitup/releases/latest) for everyday use. Experimental builds remain available for research as prereleases.

## Engineering

| Component | Implementation |
| --- | --- |
| Interface | Native Win32 controls and system tray |
| Downloads | WinHTTP, bounded streaming to temporary files |
| Video | Media Foundation with a Direct3D 11 device manager |
| Rendering | GPU texture transfer, aspect-fill shader, rotation and sharpening |
| Desktop | Explorer's WorkerW window layer |
| Storage | Original MP4 files with optional NTFS compression |
| Packaging | MSVC static C++ runtime, CMake, embedded multi-resolution icon |

The Pinterest importer prefers the highest-resolution progressive MP4 variants associated with the requested pin, using video dimensions where available and CDN filename hints as a fallback. It downloads the original bytes. When metadata is incomplete, selection is best-effort; the source may still be low resolution. A 565,725-byte test video was verified against its CDN source using SHA-256. Files are limited to 100 MiB per video. HLS-only and private pins currently require another source or a local MP4.

Playback pauses when a foreground window covers the monitor's work area, while ordinary windowed applications can remain open over the animation. The renderer is released on sleep, session lock, display-off and battery restrictions. A short crossfade softens the loop boundary. Actual continuity depends on the source and decoder.

## Processes

The Processes menu also exposes a small, on-demand cleanup utility.

| Target | Action |
| --- | --- |
| Dell utilities | Inspect instrumentation, analytics, data manager and other allowlisted agents; stop TechHub and SupportAssist with administrator approval |
| ChatGPT / Claude | Inspect and close processes belonging to the recognized Microsoft Store packages |

Process inspection reports working-set and private committed memory. Cleanup requires confirmation and may close unsaved work. Dell diagnostics may be temporarily unavailable, and services can restart. Driver updates and Free Fall Data Protection remain outside the cleanup scope. Service startup types are unchanged.

## Performance

Measured on the Latitude 5400 (i5-8265U, Intel UHD 620, 8 GB RAM, 1366 × 768 display).

| Metric | Result |
| --- | ---: |
| Executable, v0.1.5 | 462 KiB |
| Idle working set, v0.1.5 | 14.2 MiB |
| Idle private commit, v0.1.5 | 3.1 MiB |
| Active GPU playback, v0.1.1 | 99.1 MiB |
| Active private commit | 81.7 MiB |
| Process CPU during playback | 8.1% of one logical core |

The playback benchmark used a rotated 720 × 1280, 30 FPS video on AC power. The idle figures were measured with animation stopped after restoring v0.1.5. These are process-level measurements; they exclude GPU memory and other system costs.

Active playback memory is the current bottleneck. The D3D11 renderer is the sole production playback engine. Later optimization experiments are preserved on the [renderer experiments archive](https://github.com/RezSat/liveitup/tree/archive/renderer-experiments-2026-12-11); none met the combined resource and playback requirements.

Target: under 25 MiB active working set without sacrificing smooth playback or increasing power consumption. Comparative battery-life performance has not been established for the stable release.

[Benchmark notes and experimental results](docs/benchmarks.md)

## Build

Windows, Visual Studio C++ with the Windows SDK, and CMake 3.24+.

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

The executable is generated at `build/Release/LiveItUp.exe`. CMake generates the Windows icon during configuration. GitHub Actions builds, runs the self-test and packages the portable ZIP with its checksum.

```text
src/
  main.cpp          Application, desktop lifecycle and power policy
  player.hpp       Direct3D / Media Foundation renderer
  media.hpp        Pinterest extraction, downloads and storage
  processes.hpp    Process inspection, cleanup and startup
  liveitup.svg     Logo artwork
  make-icon.ps1    Windows icon generation
  version.hpp.in   Build version string
  version.rc.in    Windows version resource
docs/
  benchmarks.md    Hardware test results
```

## Development

Development follows my [agent-skills](https://github.com/RezSat/agent-skills) collection, particularly [engineering-style](https://github.com/RezSat/agent-skills/blob/main/skills/rezsat/engineering-style/SKILL.md) and [engineering-delivery](https://github.com/RezSat/agent-skills/blob/main/skills/rezsat/engineering-delivery/SKILL.md). Changes are built on GitHub Actions and tested on the actual laptop where possible.

WorkerW is an undocumented Explorer interface. Independent multi-monitor playback, seamless looping across all sources and battery-life measurements remain open work. The stable 0.1.9 release retains the 0.1.5 Direct3D playback engine, improves download selection, and excludes experimental renderers and cache preparation commands. The stable designation does not imply the active-memory target has been achieved.

## License

[MIT](LICENSE).
