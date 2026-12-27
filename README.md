# Freedom Fighters VR

An experimental OpenXR mod for the Windows PC release of *Freedom Fighters*
(2003). It adds first-person head tracking, per-eye gameplay projection and
controller-driven arms to the original Glacier engine.

The native adapter supports the fingerprinted English GOG `Freedom.exe`.
Menus appear on a floating panel. Gameplay stereo pairs consecutive game
frames, so movement can differ between the eyes. Physical controller
locomotion, equipped weapon alignment and full mission compatibility still
need headset testing.

Support development on Boosty with a **[one-time donation](https://boosty.to/andreystashev/donate)** (no subscription required) or a [monthly subscription](https://boosty.to/andreystashev).

## Build and run

On 64-bit Windows, install LLVM-MinGW (tested with 20261006 UCRT) and Python 3.
The build and offline tests can run without the game or a headset.

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\build-vr.ps1 -Toolchain '<LLVM-MinGW directory>' -Tests All
```

Open `build-stereo-dev/FFVRSettings.exe` and select your game executable and
headset connection. The settings app can check the supported game fingerprint
and OpenXR manifest. Follow the [quickstart](docs/PROTOTYPE-QUICKSTART.txt)
for the controller mapping and automatic gameplay activation.

## Development

- [Architecture, diagnostics and testing](docs/DEVELOPMENT.md)
- [Native camera profile](docs/native-camera-firstperson.md)
- [Camera, aiming and lens research](docs/research-2026-11-07-native.md)
- [Stereo and tracking research](docs/stereo-tracking-research.md)

Project code is available under the [MIT license](LICENSE).
[Third-party notices](THIRD_PARTY_NOTICES.md) cover the vendored dependencies.
