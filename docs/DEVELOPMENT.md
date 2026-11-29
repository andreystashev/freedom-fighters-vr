# Development

## Components

- `src/probe.cpp` and `src/ffvr_capture.cpp` load into the x86 game and capture
  Direct3D 8 frames. The launcher and adapter are built for x86.
- `src/ffvr_native_camera.cpp` applies native camera and lens settings. The
  x64 OpenXR host and x86 adapter exchange tracking and frame data via IPC.
- `src/ffvr_native_character.hpp` drives the native character's arm IK.
  `src/ffvr_native_skin_render.hpp` replays the original GPU stream and shader.
- `src/ffvr_host.cpp` owns the OpenXR session, projection and menu layers,
  and controller mapping. `src/ffvr_settings.cpp` owns the settings window.
- `profiles/ffvr.ini` is the default profile. Builds preserve the INI in their
  output directory. Keep diagnostic output and user profiles outside Git.

Auto context waits for a supported native player camera before enabling
gameplay. F6 or a two-thumbstick hold selects a manual override. Camera
availability alone cannot classify every cutscene or pause state.

## Checks

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\build-vr.ps1 -Toolchain '<LLVM-MinGW directory>' -Tests All
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\test-background.ps1 -Check Host -Toolchain '<LLVM-MinGW directory>'
```

The build script supports focused checks with `-Component Host`, `Probe`,
`Settings` or `Launcher`. Its default test mode reruns affected fixtures.
The host integration uses synthetic poses and an isolated mock OpenXR loader.
It checks distinct eye readbacks, controller overlays and balanced session,
frame and swapchain calls. The mock lives under `build-tracking-dev/offline-fixture`.

The optional `Camera` check requires the supported GOG executable and Python
Unicorn 2.x. The optional `InstalledGame` check also needs the game assets and
the x86 Microsoft DirectX runtime with `d3dx9_43.dll`. Both take
`-GameExecutable '<path to Freedom.exe>'`. The installed-game test uses a
private desktop, mirrors the game and never installs its experimental d3d8to9
renderer in the game directory. `-UseMockHost -StereoRequired` checks whether
the scene produced acknowledged native stereo pairs with synthetic tracking.

Earlier installed-game tests observed paired frames in scenes C01A and C02A.
That evidence and the host integration leave physical headset performance,
locomotion and weapon calibration open.

`FFVR-status.jsonl` explains whether the host is waiting for a camera or a
valid stereo pair. `FFVRHost.log` and `FreedomFightersVR.trace.jsonl` provide
host and adapter details. `tools/collect-diagnostics.ps1` reads local logs
without starting the game.
