<p align="center">
  <img src="src/liveitup.svg" width="96" height="96" alt="LiveItUp logo">
</p>

<h1 align="center">LiveItUp</h1>

<p align="center">A portable live wallpaper manager for Windows.</p>

<p align="center">
  <a href="https://github.com/RezSat/liveitup/releases/tag/v0.1.5-rc.1">v0.1.5-rc.1</a> ·
  <a href="https://github.com/RezSat/liveitup/actions/workflows/windows.yml">Windows build</a> ·
  <a href="LICENSE">MIT</a>
</p>

I built LiveItUp for my Dell Latitude 5400. It has 8 GB of RAM, integrated graphics and spends most of its time running development tools. I wanted animated wallpapers without dedicating another application's worth of resources to the desktop.

It's written in C++17 using Win32, Media Foundation and Direct3D 11. The current x64 executable is **462 KiB**.

## Download

[**LiveItUp for Windows x64 (.zip)**](https://github.com/RezSat/liveitup/releases/download/v0.1.5-rc.1/LiveItUp-win-x64.zip) · [SHA-256](https://github.com/RezSat/liveitup/releases/download/v0.1.5-rc.1/LiveItUp-win-x64.sha256)

Extract to a writable directory and run `LiveItUp.exe`. Tested on Windows 10 x64 with the standard Windows media components.

- Paste a public Pinterest video pin or import a local MP4.
- Select a video, rotate it if necessary, and set it as your wallpaper.
- Manage the library and its disk usage from the system tray.
- Enable **Settings → Launch at startup** to start in the tray at sign-in.
- Enable **Animate on battery** to allow playback while unplugged, including when Windows Battery Saver is active.

Videos and settings live in the `Wallpapers/` directory beside the executable. To move the application, move the entire directory and re-enable startup from the new location.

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

The Pinterest importer extracts progressive MP4 URLs from public pin metadata and downloads the original bytes. A 565,725-byte test video was verified against its CDN source using SHA-256. Files are limited to 100 MiB per video. HLS-only and private pins currently require another source or a local MP4.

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
| Initial idle working set | 13.6 MiB |
| Active GPU playback, v0.1.1 | 99.1 MiB |
| Active private commit | 81.7 MiB |
| Process CPU during playback | 8.1% of one logical core |

The playback benchmark used a rotated 720 × 1280, 30 FPS video on AC power. The idle figure comes from an earlier build. These are process-level measurements; they exclude GPU memory and other system costs.

Active playback memory is the current bottleneck. The experimental DXVA2 renderer presented 29.98 FPS at 79.6 MiB working set and 4.55% of one logical CPU core in a 12-second instrumented test. The software decoder missed the frame-rate target; a lossless delta cache exceeded its 512 MiB storage cap. The original D3D11 GPU renderer remains the default.

Target: under 25 MiB active working set without sacrificing smooth playback or increasing power consumption. Battery discharge has yet to be measured.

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
  lean_player.hpp  Experimental Source Reader renderer
  cache_player.hpp Experimental frame-cache renderer
  dxva_player.hpp  Experimental DXVA2 / D3D9 renderer
  delta_player.hpp Experimental lossless frame-delta replay
  liveitup.svg     Logo artwork
  make-icon.ps1    Windows icon generation
docs/
  benchmarks.md    Hardware test results
tools/
  benchmark.ps1   Repeatable renderer comparison and battery sampling
```

## Development

Development follows my [agent-skills](https://github.com/RezSat/agent-skills) collection, particularly [engineering-style](https://github.com/RezSat/agent-skills/blob/main/skills/rezsat/engineering-style/SKILL.md) and [engineering-delivery](https://github.com/RezSat/agent-skills/blob/main/skills/rezsat/engineering-delivery/SKILL.md). Changes are built on GitHub Actions and tested on the actual laptop where possible.

WorkerW is an undocumented Explorer interface. Independent multi-monitor playback, seamless looping across all sources and battery-life measurements remain open work. Releases are currently prereleases.

## License

[MIT](LICENSE).
