param([string]$Toolchain=$env:LLVM_MINGW_ROOT)
$ErrorActionPreference='Stop'
if (-not $Toolchain) { throw 'Set LLVM_MINGW_ROOT or pass -Toolchain.' }
$root=Split-Path -Parent $PSScriptRoot
$revision='255338f698c8270b537f0a91a13f795f4f988250'
$build=Join-Path $root 'build-background-tests'
$source=Join-Path $build 'd3d8to9-255338f'
$patch=Join-Path $root 'tools\patches\d3d8to9-background.patch'
New-Item -ItemType Directory -Force -Path $build | Out-Null
if(-not(Test-Path -LiteralPath $source)){
 & git clone --no-checkout https://github.com/crosire/d3d8to9.git $source
 if($LASTEXITCODE -ne 0){throw 'Could not fetch the background renderer source.'}
 & git -C $source checkout --detach $revision
 if($LASTEXITCODE -ne 0){throw 'Could not select the pinned source revision.'}
}
if((& git -C $source rev-parse HEAD) -ne $revision){throw 'Unexpected cached translator revision.'}
$savedPreference=$ErrorActionPreference
try {
 $ErrorActionPreference='Continue'
 & git -C $source apply --reverse --check $patch 2>$null
 $alreadyApplied=$LASTEXITCODE -eq 0
} finally { $ErrorActionPreference=$savedPreference }
if(-not $alreadyApplied){
 & git -C $source diff --quiet
 if($LASTEXITCODE -ne 0){throw 'Unrecognized edits in the cached translator source; refusing to overwrite.'}
 & git -C $source apply $patch
 if($LASTEXITCODE -ne 0){throw 'Could not apply the test-only background patch.'}
}
$observedPatch=Join-Path $build 'observed-translator.patch'
& git -C $source diff --binary --output=$observedPatch
if($LASTEXITCODE -ne 0 -or (Get-FileHash -LiteralPath $observedPatch -Algorithm SHA256).Hash -ne (Get-FileHash -LiteralPath $patch -Algorithm SHA256).Hash){throw 'Cached source differs from the exact pinned test patch.'}
$compiler=Join-Path $Toolchain 'bin\i686-w64-mingw32-clang++.exe'
$sources=Get-ChildItem -LiteralPath "$source\source" -Filter '*.cpp' | ForEach-Object {$_.FullName}
& $compiler -std=c++17 -O2 -DD3D8TO9NOLOG -shared -static @sources "$root\tests\background_profile.cpp" "$source\res\d3d8.def" -o "$build\d3d8.dll" -ld3d9 -lgdi32 -luser32 -lshell32 -lole32 -luuid -ldxguid
if($LASTEXITCODE -ne 0){throw 'Background translator build failed.'}
Copy-Item -LiteralPath "$source\LICENSE.md" -Destination "$build\D3D8TO9-LICENSE.md" -Force
[ordered]@{
 source='https://github.com/crosire/d3d8to9';revision=$revision
 patchSha256=(Get-FileHash -LiteralPath $patch -Algorithm SHA256).Hash
 profileShimSha256=(Get-FileHash -LiteralPath "$root\tests\background_profile.cpp" -Algorithm SHA256).Hash
 diagnosticsSha256=(Get-FileHash -LiteralPath "$root\src\ffvr_diagnostics.hpp" -Algorithm SHA256).Hash
 dllSha256=(Get-FileHash -LiteralPath "$build\d3d8.dll" -Algorithm SHA256).Hash
 purpose='Test-only D3D8 to D3D9Ex; private desktop; managed pool behavior experimental'
} | ConvertTo-Json | Set-Content -LiteralPath "$build\background-renderer.json" -Encoding utf8
Write-Output "Experimental background renderer built: $build\d3d8.dll"
