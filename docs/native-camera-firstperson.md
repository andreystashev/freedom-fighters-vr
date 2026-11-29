# Native first-person camera: local GOG profile

**Current development update:** see
[7 November native camera/aim/lens research](research-2026-11-07-native.md)
for the new native player look updater, CPU frustum, cached renderer projection,
IPC v2 temporal stereo and autonomous original-code fixtures. The first-stage
description below records the origin of the prototype; its initial defaults
and missing integrations have been superseded by that update.

Identified on the local installation on 6 November 2026:

- `<game directory>\Freedom.exe`, GOG English, PE32 I386, 3,353,080 bytes.
- SHA256 `EAEAB2ED4431FDC528864C81E2A410F47E1FF3A783D671DA84D3AF721E7E506F`.
- Preferred image base `0x400000`; actual module base is relocated by ASLR.
- Engine and D3D8 renderer are inside this executable. Hitman DLL addresses
  are not used as Freedom Fighters addresses.

## Native seam and ownership

The main camera controller routine at RVA `0xFD700` selects a source
`ZCAMERA` object in EBX and owns its render camera at `[EDI+0x44]`.
At `0xFD79E` it calls the source virtual getter at slot `+0x80` into the
caller stack locals: nine floats at `[EBP-0x44]` and three at `[EBP-0x20]`.
At `0xFD7B1` it calls the render camera's native pose setter at slot `+0x7C`
with these exact locals. The hook is placed at `0xFD7A4`, between those calls.
The original controller proceeds to copy FOV, near/far, flags and fog settings.

Validated bytes at the hook:

```text
8B 4F 44 8D 55 E0 52 8D 55 BC 52 8B 01 FF 50 7C
mov ecx,[edi+44]; lea edx,[ebp-20]; push edx
lea edx,[ebp-44]; push edx; mov eax,[ecx]; call [eax+7C]
```

`ZCAMERA` constructor RVA `0x44E20` sets vtable RVA `0x27D738`.
`ZFFCameraClass` derives from it, sets vtable RVA `0x2B1640` in constructor
RVA `0x1B1B40`. Both tables use:

| Slot | Target RVA | Observed role |
|---|---:|---|
| `+0x7C` | `0x5F9A0` | Native world-pose setter wrapper, delegates to geometry `0xDCBA0`. |
| `+0x80` | `0x5ECB0` | Native world-pose getter wrapper, delegates to geometry `0xDB2E0`. |
| `+0x100` | `0x5E0F0` | Find attached route by name, one stack argument, `ret 4`. |
| `+0x26C` | `0x463E0` | Camera frustum rebuild; FOV `+0x5C`, near `+0x64`, far `+0x68`. |

The geometry getter at `0xDB2E0` explicitly initializes matrix rows to
forward `(0,0,1)`, up `(0,1,0)`, right `(1,0,0)` before transforming them
through parent geometry. This verifies F/U/R row order and its negative
determinant. OpenXR axes are mapped by `x*right + y*up - z*forward`.

The hook requires `source.FindRoute("FFCamera1")` to return the exact
`ZCAMERA_FFCamera1` route vtable RVA `0x2B4BD8`; route owner `+0x44` must
equal the source camera. The concrete route registration at RVA `0x1B2F0`
sets its name to `FFCamera1` (string RVA `0x2ACFFC`). `FindRoute` calls string
matcher RVA `0xCC470`; it does not match inherited class names such as
`MainCameraControl`. Common follow update RVA `0x1C9EF0` takes the native
follow actor handle from `[route+0x60]+0x48`, stores it at `route+0x368`, and
resolves it through the game manager's virtual `+0x58` method. The first-person
adapter uses this native handle and the actor's native world-pose getter.
Nonmatching menu, preview and dialog routes remain pass-through. An intro may
still use `FFCamera1`, so native type and follow actor alone do not authorize a
pose modification. Every write additionally requires a fresh (500 ms maximum)
host sample with focused-session and explicit gameplay-context flags. The
host clears gameplay context on a menu/pause transition; F6 sets the manual
gameplay/menu context. Without the host's gameplay witness the original camera
is left unchanged, including when `FirstPerson=1`.

## Implemented prototype

`ffvr_native_camera.cpp` validates the full on-disk SHA256 and three code
signatures before installing any native hook. Its x86 stub preserves flags,
general registers, x87 and SSE state. Only the known pose stack locals are
changed, so the native setter updates the camera through the original engine
path. It does not perform final D3D matrix-only replacement. Exact visibility
ordering and frustum correctness still need live gameplay/culling validation.

`[Camera] FirstPerson=1` moves the eye to the followed actor's native origin
plus actor up multiplied by `EyeHeight` (default 165 game units). The native
game camera orientation remains the body/mouse orientation. Fresh focused
OpenXR head tracking adds relative orientation and translation when
`Tracking=1`; this defaults to 0 while the game is shown on a mono VR panel.
`BodyTurn=1` independently consumes stick `turnYaw` to rotate the native view,
even with HMD tracking disabled. This view-only experiment defaults to 0:
native player facing, movement and weapon aim are not yet coupled to it.
Recenter, actor change, stale or invalid
head tracking reset the head reference while preserving stick yaw. Host PID
changes rebase the cumulative turn stream. Missing tracking leaves the native
camera unchanged.

`EyeHeight=165` and `UnitsPerMeter=100` are initial calibration values;
they are not measurements of the installed avatar skeleton. This is an
experimental origin-based eye anchor, not a confirmed eye bone attachment.
Avatar/head visibility, crouching, camera collision and aiming/cutscene
transitions still require gameplay validation. No body/weapon writes or
stereo rendering have been implemented by this camera module.
Stick turning currently rotates the native render-camera pose; player
locomotion/facing and weapon aim still use the original game's input path.

## Verification

`python tools\verify_native_camera.py "<game directory>\Freedom.exe"`
checks hash, code, vtable slots and follow-update target against the local
game without changing it. It copies no game bytes into the repository.

Portable C++ tests cover actor anchoring, F/U/R handedness, tracking axis
mapping, a 90-degree head rotation, recenter quaternion composition and
rejection of invalid/quarantined inputs. The source and hook stub compile
for x86 with `-Wall -Wextra -Werror`. These checks do not substitute for
visual verification in a gameplay scene and in the headset.
