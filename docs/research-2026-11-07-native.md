# Freedom Fighters: native camera, lens and player look research

Research date: **7 November 2026, Europe/Moscow**. Canonical checkout:
`Documents\VR-Mods\freedom-fighters-vr`. This records the evidence behind the
development source changes, including limitations and unsuccessful assumptions.
It does not mark the new VR pipeline as visually accepted.

## Scope and evidence levels

The local GOG executable is the only supported native-write profile:
`<game directory>\Freedom.exe`, 3,353,080 bytes, PE32 I386, preferred base
`0x400000`, SHA256
`EAEAB2ED4431FDC528864C81E2A410F47E1FF3A783D671DA84D3AF721E7E506F`.
Every address below is an RVA unless an absolute preferred-base VA is written.
The module is relocated by ASLR; native code adds the current module base.

Evidence is kept separate:

- **Static:** original EXE disassembly, registered route names, vtables and
  original mouse-input writer instructions. Verified by the profile fixture.
- **Read-only observation before the user restricted work to code/tests:** an
  existing game process contained the route/owner/helper chain described below.
  The observed actor had the internal name `Ground`; this name is not used as
  a player identification rule. Its vtable was RVA `0x2AC050`, and its native
  pose getter matched the supported base method. No writes were made by this
  investigation.
- **Autonomous execution:** original native functions execute in an isolated
  x86 Unicorn fixture using synthetic memory, without starting the game.
- **Pending:** gameplay and headset verification of the newly added hooks,
  actual shot direction, hand/weapon alignment, visibility and transitions.
  No game process/UI actions were performed after the user requested code and
  autonomous tests only.

## Camera ownership and first person

The existing native pose seam is documented in
[native-camera-firstperson.md](native-camera-firstperson.md). At `0xFD7A4`
the original main camera controller has obtained a source pose and is about to
call the render camera's native world-pose setter. Saved EBX is the source;
saved EDI is the main controller; `[EDI+0x44]` is its render camera. Nine
F/U/R floats are at `[EBP-0x44]`, position at `[EBP-0x20]`.

The source must have base `ZCAMERA` vtable `0x27D738` or `ZFFCameraClass`
vtable `0x2B1640`. Its `FindRoute` slot `+0x100` must target `0x5E0F0`.
`FindRoute("FFCamera1")` must return vtable `0x2B4BD8`, with route owner
`+0x44` equal to the source. The concrete name matters: `FindRoute` performs
string matching; searching for its base-class name `MainCameraControl` was an
incorrect initial assumption and returned no route. Registration at `0x1B2F0`
uses string `FFCamera1` at `0x2ACFFC`.

Follow update `0x1C9EF0` stores the selected native actor handle at route
`+0x368` and resolves it with the game manager's `+0x58` virtual method. The
adapter uses the same resolver. Actor pose getter `+0x80` must equal `0x5ECB0`,
which delegates to geometry world-pose getter `0xDB2E0` and handles parents.
Raw actor-local translation is insufficient: the observed actor had identity
local geometry and a nonzero world transform in a parent.

F/U/R identity is `(0,0,1), (0,1,0), (1,0,0)`, with negative determinant.
OpenXR vectors map as `x*right + y*up - z*forward`. Initial eye anchor remains
native actor world origin plus actor up times `EyeHeight=165` game units.
`UnitsPerMeter=100` and eye height are provisional calibration values; no eye
bone or exact world/metre scale has been measured.

Head orientation/translation use their own calibrated native reference basis.
Controller aim can change the ordinary source camera; that changing source
basis is deliberately not multiplied into the HMD orientation again. The
reference resets on actor/host/recenter changes and tracking/context loss.

## Native player look and aim

FFCamera1 route `+0x471` points to the actor's `ZCamHelper` route. Its exact
vtable is `0x2B4DC4`, owner `+0x44` is the followed actor, and that actor's
cached route at `+0x85A` must point back to it. Source instructions at
`0x1CB338..0x1CB35E` show lookup of `ZCamHelper` and this cache assignment.

| Helper field | Observed purpose/evidence |
|---|---|
| `+0xA54` | Desired yaw; native normalized mouse path adjusts it at `0x18C6C9`. |
| `+0xA5C` | Desired pitch; same path adjusts it at `0x18C6E2..0x18C6EF`. |
| `+0xAE9` | Current/smoothed yaw; mouse route adjusts it at `0x18C687`. |
| `+0xAED` | Current/smoothed pitch; mouse route adjusts it at `0x18C6A9..0x18C6B6`. |
| `+0xA96`, `+0xA9A` | Native pitch min/max; constructor defaults approximately -70 and +60 degrees, with other modes using +/-75 degrees. |
| `+0xC89` | Native F/U/R aim basis. Getter `0x1CF100` copies this plus position `+0xC71`. |

Updater `0x1D23C0` consumes desired/current angles, filters and wraps yaw, then
clamps pitch against these native bounds. Its input ABI is `void __thiscall
(ZCamHelper*)`. Negative yaw is valid: the updater wraps at +/-pi using the
original 2*pi constant. The subsequent native block `0x1CF8EB..0x1CF976`
constructs the forward vector:

```text
(cos(yaw)*cos(pitch), sin(pitch), sin(yaw)*cos(pitch))
```

The inverse is therefore `atan2(forward.z,forward.x)`, `asin(forward.y)`.
`AimHook` applies right-controller orientation through the calibrated body
reference, writes the same four fields used by the original mouse path, then
executes the original updater. The native game continues to generate its own
aim basis and player state. It does not rotate only the final render camera.
The right grip must have valid+tracked position and orientation; aim must have
valid+tracked orientation. Missing/old/unfocused gameplay packets perform no
native aim writes. The helper's owner/cache/type and a recent camera-ownership
witness are checked each time. Pitch uses the actor's current native limits.

This is stronger evidence than synthetic mouse counts, but it is not a live
acceptance test of bullets/muzzle direction for every weapon. Native weapon
attachment, shot origin, body animation and skeletal hands remain separate
unresolved work. The visible host hand proxy is not an original-game hand bone.

The host rotates locomotion by HMD yaw minus right-controller aim yaw before
quantizing keyboard movement, so looking and aiming can be independent. The
common body turn cancels in that difference. New settings are
`Tracking=1`, `BodyTurn=1`, `ControllerAim=1`; body turn is now incorporated in
the native look target as well as the head view. These are development defaults.

## CPU frustum and cached renderer projection

Native frustum rebuild `0x463E0` has ABI:

```text
void __thiscall(camera, fovRadians, near, far, width:int, height:int, scale)
```

Relevant camera fields: flags `+0x48` (bit 0 orthographic, bit 1 lens dirty),
aspect scalar `+0x40`, perspective scalar `+0x58`, FOV `+0x5C`, near `+0x64`,
far `+0x68`, viewport factor read at `+0x181`, clip container `+0x78`, six
normalized plane equations starting at `+0xB0`. The precise high-level name
of `+0x181` is not recovered; its role in this function is verified.

For horizontal tangent `H`, vertical tangent `V`, width `W`, height `Q` and
viewport factor `R`, passing `FOV=2*atan(H)` and
`scale=(V/H)*(W/Q)/R` yields native perspective scalar `.5/H` and native
aspect scalar `R*H/V`. The fixture executes the original function and checks
all six resulting native half-spaces, including portrait/nonsquare viewports
and factors other than one. The mod uses the conservative union of frozen
left/right tangent limits plus a 5% guard.

The first investigated asymmetric builder, `0x210650`, exists but has no
direct callers in the EXE. It was not treated as proof that world rendering
actually consumes it. The actual cached projection setter `0x210750` copies a
16-float matrix to renderer `+0x142A` and sends it to D3D8. World/view paths
call it directly (for example `0x2175ED`); cached projection also feeds shader
paths. Its ABI is `void __thiscall(renderer,const float* matrix)`.

`ProjectionHook` requires exact renderer vtable `0x2BC894`, current native
camera visibility witness, matching native focal scales `2*camera[0x58]`
and that value times `camera[0x40]`, matching near depth and a symmetric
perspective source matrix. HUD, shadow, optics and unknown lenses are left
unchanged. Unknown matching is logged/counted and never acknowledges a stereo
projection. The replacement uses each frozen eye's asymmetric tangents and
preserves original depth mapping. Boundary-ray tests verify both skew signs.

After capture, `EndFrame` rebuilds the authored native frustum through the
original ABI. Camera type, controller-to-camera ownership and readable native
geometry are checked before restoration. Cached projection is restored only
if the renderer still has the exact matrix installed by this override; a
later HUD lens is preserved. `Stop` on the worker thread performs no native
engine restoration calls. Original FOV setter `0x469C0` also copies the source
FOV and marks the camera dirty on ordinary native camera updates.

## Stereo request protocol and limits

IPC v2 carries both hands, live head pose, frozen eye poses/FOV, frozen
`renderTurnYaw`, pair/request/sample IDs and a request timestamp. Only a fresh,
focused explicit gameplay packet can change the camera. Native stereo requests
expire after 150 ms, require complete IDs and bounded render dimensions.

The first eye request for a pair freezes the native player eye anchor. Both
eyes reuse it and the same calibrated reference basis; actor/host/recenter
changes invalidate the pair. Each request changes an actual native camera
pose; projection acknowledgement requires both CPU frustum and a matched
cached native projection call in the same Present interval.
`GetRenderMetadata` exposes camera/projection flags and IDs to capture;
`EndFrame` clears them after every Present. An unmatched eye never receives
synthetic success flags.

The original game still advances simulation between the two eye renders.
Freezing tracking and native player anchor avoids additional camera disparity,
but moving world objects can differ between eyes. This is **temporal stereo**,
not two renders of one simulation tick. Host timing/pair rejection and later
headset validation remain necessary. The new pipeline has not been visually
verified in a level or headset during this code-only phase.

## Reproducible autonomous checks

```powershell
python tools\verify_native_camera.py '<game directory>\Freedom.exe'
python tools\test_native_camera_fixture.py '<game directory>\Freedom.exe' --unicorn-dir reports\pydeps
```

The first command passes 17 hash/ABI/signature/name/vtable checks. The second
uses Unicorn 2.1.4 installed only under ignored `reports\pydeps` and passes
three original native frustum cases, four original yaw/pitch updater cases and
four executions of the original aim-basis construction block. It maps the
user's EXE in an emulator and stubs only the identified CRT tan/cos/sin/memset
leaves. It does not ship/copy the commercial executable or start its process.

`tests/ffvr_camera_test.cpp` passes on x86 and x64, covering first-person
anchoring, invalid inputs, axis mapping, head/body turns, recenter composition,
native aim inverse math, asymmetric boundary rays, unchanged depth mapping and
visibility coverage. Native source/stub compile with `-Wall -Wextra -Werror`.
These tests establish the bounded code/ABI claims above, not visual comfort,
correctness of the final captured scene or complete original-game hand/weapon
integration.
