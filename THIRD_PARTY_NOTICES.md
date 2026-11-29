# Third-party notices

- MinHook v1.3.4 is pinned to commit
  [c3fcafdc](https://github.com/TsudaKageyu/minhook/tree/c3fcafdc10146beb5919319d0683e44e3c30d537).
  The [MinHook license](vendor/minhook/LICENSE.txt) includes its HDE notices.
- The OpenXR headers and x64 Windows loader are built from Khronos OpenXR SDK
  1.1.65. See the [loader provenance](vendor/openxr/provenance.json),
  [OpenXR license](vendor/OPENXR-LICENSE) and [JsonCpp license](vendor/JSONCPP-LICENSE).
- The settings app uses [MIT-licensed VR Mod Shared headers](vendor/vr-mod-shared/README.md).
- LLVM-MinGW links runtime code into development binaries.
  [LLVM-MinGW runtime notices](licenses/llvm-mingw)
- The optional installed-game fixture builds a patched copy of d3d8to9
  pinned to [255338f6](https://github.com/crosire/d3d8to9/tree/255338f698c8270b537f0a91a13f795f4f988250).
  It keeps Patrick Mours' BSD 2-Clause license beside the test DLL.

Bring your own copy of the game and an installed OpenXR runtime.
