# Stereo and controller tracking research — 2026-11-07

This is local development work. No game launch, gameplay input, or release
publication is part of this validation pass. The native game adapter, host,
and tests must all be rebuilt together because the wire version is now 2.

## Image transport and native acknowledgements

The game owns `Local\FreedomFightersVR-<pid>`. `SharedFrame` remains 8,294,528
bytes: a 128-byte `FrameHeader`, followed by at most 1920×1080 opaque BGRA8
pixels. Width, height, stride, frame number, capture metadata and pixels are
protected by one odd/even interlocked sequence. A reader accepts a snapshot
only if the sequence is even and unchanged after copying.

The existing header prefix through `hostError` is preserved. Version 2 uses
the former reserved area as follows:

| Byte offset | Type | Field |
| ---: | --- | --- |
| 60 | uint32 | eyeIndex: left 0, right 1, mono 2 |
| 64 | uint64 | pairId |
| 72 | uint64 | requestId |
| 80 | uint64 | sampleId of the frozen render request |
| 88 | uint32 | requestTick, milliseconds from GetTickCount |
| 92 | uint32 | captureFlags |
| 96 | uint32[8] | reserved |

`captureFlags` must include both `kCaptureCameraApplied` (1) and
`kCaptureProjectionApplied` (2). The game producer must echo an ID only when
the native adapter applied that specific eye pose and asymmetric projection
to the game frame being captured. An unmodified image, stale request, or
camera-only modification cannot complete an immersive pair.

The host holds exactly one outstanding eye request. It freezes two views from
one `xrLocateViews` call, including pose, asymmetric FOV, predicted display time,
sample ID and body-turn yaw. It requests left first, accepts the matching
acknowledgement, then requests right with a new request ID. Only both accepted
images can replace the displayed pair. The next pair receives a new pair ID.
Late left images cannot become right images, and a game frame ID cannot serve
both eyes. Native code also freezes its player/camera anchor for this pair;
see the native camera research document for that adapter.

The default requested image is exactly 1280×720. The host rejects unexpected
dimensions or stride. The producer supports bounded resampling into that
requested rectangle; the asymmetric projection describes the whole image,
so the host applies no independent image crop.

This is alternating-eye stereo. The game simulation still advances between
the left and right renders. It is not a simultaneous two-eye rerender of one
frozen simulation frame. Default limits are 150 ms from request-pair creation
and 100 ms between the eye captures. Late, future-dated, expired or mismatched
captures are rejected. The host records measured eye delta and pair age.
These limits are prototype bounds, not a claim of acceptable headset latency.

## Tracking transport

The host owns `Local\FreedomFightersVR-Tracking-<pid>`. `SharedTracking` is
392 bytes, including a 24-byte mapping header and a 368-byte `TrackingPose`.
It uses an independent sequence lock. A second publisher is refused; an
existing game session must be closed before restarting its host. Mapping
creation failures release the acquired handle.

The first 64 bytes of `TrackingPose` retain the HMD orientation, position,
focus/gameplay flags, timestamp, recenter ID, cumulative turn yaw and host PID.
The appended layout is:

| TrackingPose offset | Type | Field |
| ---: | --- | --- |
| 64 | TrackedHand[2], 72 bytes each | hands, left then right |
| 208 | EyeView[2], 44 bytes each | frozen eyes |
| 296 | int64 | predictedDisplayTime for live HMD and controllers |
| 304 | uint64 | live sampleId |
| 312 | int64 | renderPredictedDisplayTime for the frozen eye pair |
| 320 | uint64 | renderSampleId |
| 328 | uint64 | pairId |
| 336 | uint64 | requestId |
| 344 | uint32 | requestedEye |
| 348 | uint32 | renderFlags: Stereo 1, RequestValid 2 |
| 352 | uint32 | requestTick |
| 356 | uint32 | renderWidth |
| 360 | uint32 | renderHeight |
| 364 | float | renderTurnYaw, frozen with the eye pair |

`WirePose` has quaternion x/y/z/w followed by position x/y/z. Positions are
metres in OpenXR LOCAL space, right handed, with forward along -Z. Each
`TrackedHand` contains separate grip and aim flags, full grip and aim poses,
trigger value and squeeze value. Each `EyeView` contains a full pose and FOV
angles in left/right/up/down order.

Grip and aim action spaces, HMD space and current runtime views are located
using the same predicted display time and the same LOCAL reference space.
The live HMD/controllers continue updating while the separate render request
remains frozen. The host publishes actual validity/tracking bits: orientation
valid 1, position valid 2, orientation tracked 16, position tracked 32.

Action synchronization must return `XR_SUCCESS`, not merely a nonnegative
result: `XR_SESSION_NOT_FOCUSED` is positive and must not preserve cached input.
Controller input and visible controller proxies require all four grip pose
flags. Lost hands release their own actions, and reacquiring a held trigger,
button or stick requires that hand to return to neutral. A valid other hand
can continue operating. Invalid or stale controller geometry is hidden.

When native controller aiming supplies the movement basis, head-relative
stick input uses HMD right-positive yaw minus right-aim right-positive yaw.
Both orientations come from the same live sample. This compensation is enabled
only with `[Camera] ControllerAim` and `[Input] HeadRelativeMovement`.

Recenter cancels pending and displayed stereo pairs before accepting more
captures. LOCAL reference-space change events suspend new requests until
their change time, then recenter and create a new pair. This prevents one eye
from an old calibration being paired with another from a new calibration.

## OpenXR rendering and settings

Menus use the explicit mono quad panel. With `[VR] Stereo=1`, gameplay uses a
two-view `XrCompositionLayerProjection` only after native acknowledgements
complete a fresh pair. Each view retains the pose and FOV used to capture it.
If a pair is missing or stale, gameplay does not relabel a mono image as stereo.
`Stereo=0` is an explicit diagnostic mono mode, including during gameplay.

Each eye has its own swapchain and cached game texture. The host copies the
cached game image into the acquired eye texture, then draws the current tracked
controller proxies using that captured eye's pose and FOV. `[VR] Hands=0`
disables this overlay. These are procedural controller-driven proxies with
grip translation, aim rotation and finger curl. They are not the game's native
hand skeleton or weapon/muzzle transforms, and no game depth is transported
for world occlusion.

The loader remains standard OpenXR. Meta Link/Air Link, VDXR and SteamVR
selection stays process-local in the launcher. The D3D11 adapter is selected
from the runtime's graphics-requirements LUID. BGRA/RGBA UNORM and SRGB
swapchain formats are supported.

F6 remains a context-switch fallback. Holding both thumbsticks is the controller
context-switch chord; the chord itself emits no Escape or gameplay actions.
A gameplay pause request switches to Menu context after its Escape pulse.

## Automated checks and their scope

`tests/stereo_test.cpp` checks the request state machine, both confirmation
flags, IDs, eye ordering, duplicate frames, requested dimensions/stride,
future/stale timestamps, bounded inter-eye delta, tick wraparound, invalid
source quaternion/FOV, identical source eyes, and context cancellation.
The current run passed 35 checks.

The x86 writer/x64 reader test exchanges every appended tracking field,
64-bit IDs/timestamps, image metadata and pixels under concurrent sequence
locks. The final full development build accepted 3,866 frames and 6,093 tracking packets with
no incoherent snapshot. Static assertions confirm 128-byte frame headers and
392-byte tracking mappings in both architectures.

Commands used from the project root, with the installed compiler directory:

```powershell
$compiler = '..\hitman-blood-money-vr\tools\llvm-mingw-20261006-ucrt-x86_64\bin'
& "$compiler\x86_64-w64-mingw32-clang++.exe" -std=c++17 -O2 -Wall -Wextra -Werror -static tests/stereo_test.cpp -o build-tracking-dev/stereo-test.exe
& '.\build-tracking-dev\stereo-test.exe'
& "$compiler\i686-w64-mingw32-clang++.exe" -std=c++17 -O2 -Wall -Wextra -Werror -static -municode tests/ffvr_ipc_test.cpp -o build-tracking-dev/ffvr-ipc-writer.exe
& "$compiler\x86_64-w64-mingw32-clang++.exe" -std=c++17 -O2 -Wall -Wextra -Werror -static -municode tests/ffvr_ipc_test.cpp -o build-tracking-dev/ffvr-ipc-reader.exe
& '.\build-tracking-dev\ffvr-ipc-reader.exe' "$PWD\build-tracking-dev\ffvr-ipc-writer.exe"
```

The offline full-host fixture uses a test-only `openxr_loader.dll` in an
isolated folder. It never replaces `vendor/openxr_loader.dll`. That mock
provides synthetic headset/controller poses and real D3D11 swapchain textures,
while an x86 publisher supplies distinct grayscale eye images and explicit
synthetic native acknowledgements. Host `--smoke-seconds` disables input
emission and exits through the session lifecycle. The reproducible harness
uses a unique report filename for each run, checks every lifecycle counter,
verifies both proxy colors in both eye readbacks, and confirms that the tested
binary matches the requested development binary by SHA256. The production
loader hash is checked before and after the isolated test.

Run the final development binary through the offline harness:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File tools/test-background.ps1 -Check Host -Toolchain '<LLVM-MinGW directory>'
```

`ExecutionPolicy Bypass` applies only to this child PowerShell process; the
machine/user execution policy is not changed. The mock loader is compiled only
into `build-tracking-dev/offline-fixture/openxr_loader.dll`. The real vendor
loader and development candidate's real loader remain separate.

The final 10-second run passed:

| Observation | Result |
| --- | ---: |
| x86 synthetic publisher images | 322, 161 left and 161 right |
| completed frozen stereo pairs | 161 |
| valid projection frames | 640 |
| acquired/waited/released eye images | 1,280 / 1,280 / 1,280 |
| HMD and each grip/aim valid samples | 643 |
| controller proxy eye draws | 1,280 |
| maximum proxy vertices per eye | 1,440 |
| maximum accepted inter-eye delta | 47 ms |
| maximum accepted pair age | 78 ms |
| rejected/expired captures or pairs | 0 / 0 |
| mock runtime failures | 0 |
| session begin/end | 1 / 1 |

Readback of the actual D3D11 eye textures found 11,189 / 11,790 blue proxy
pixels and 7,409 / 7,357 orange proxy pixels, respectively, over the grayscale
left/right source images. This verifies that the integrated host drew both
controller proxies into both projection views rather than only publishing
pose data. The mock reported `sceneFinish=true`, and the host exited with 0.

An earlier parallel-load run expired three requests and rejected their late
captures; it still submitted only valid bounded pairs. This is expected
timeout behavior, not evidence that game-frame synchronization was tested.

The final and isolated host binaries from that run both had SHA256
`B154B69F0362DAEAB95A40F364732D8CC46AA0A5F3328656B774A5BFE6E2C705`.
The harness writes a fresh host log, mock runtime report and binary hash for
each run.

These automated checks validate the code path and transport. Synthetic native
acknowledgements do not prove the game's camera hooks or real controller
calibration. Physical headset and controller calibration still need testing.
