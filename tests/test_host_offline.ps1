param(
    [string]$Toolchain = $env:LLVM_MINGW_ROOT,
    [string]$HostExecutable = '',
    [string]$ReportDirectory = '',
    [switch]$Typeless,
    [switch]$NoEye,
    [switch]$Auto,
    [switch]$PrepareOnly
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
if (-not $Toolchain) {
    throw 'Set LLVM_MINGW_ROOT or pass -Toolchain.'
}
$cxx64 = Join-Path $Toolchain 'bin\x86_64-w64-mingw32-clang++.exe'
$cxx32 = Join-Path $Toolchain 'bin\i686-w64-mingw32-clang++.exe'
foreach ($compiler in @($cxx64, $cxx32)) { if (-not (Test-Path -LiteralPath $compiler)) { throw "Missing compiler: $compiler" } }
# This fixed test directory is deliberate: never put the mock loader in vendor
# or a player candidate. No real OpenXR loader/runtime or game is accessed.
$output = Join-Path $root 'build-tracking-dev\offline-fixture'
New-Item -ItemType Directory -Force -Path $output | Out-Null
$hostExe = Join-Path $output 'FFVRHost.exe'
$publisher = Join-Path $output 'publisher.exe'
$productionLoader = Join-Path $root 'vendor\openxr_loader.dll'
$loaderHash = (Get-FileHash -LiteralPath $productionLoader -Algorithm SHA256).Hash
if(-not $HostExecutable){
 & "$root\build-vr.ps1" -Component Host -Tests None -Toolchain $Toolchain
 $HostExecutable=Join-Path $root 'build-stereo-dev\FFVRHost.exe'
}
if ($HostExecutable) {
    if ((Split-Path -Leaf $HostExecutable) -ne 'FFVRHost.exe' -or -not (Test-Path -LiteralPath $HostExecutable)) { throw 'Choose a built FFVRHost.exe for the offline test.' }
    if ([IO.Path]::GetFullPath($HostExecutable) -ne [IO.Path]::GetFullPath($hostExe)) { Copy-Item -LiteralPath $HostExecutable -Destination $hostExe -Force }
} else {
    throw 'A working development host is required.'
}
if(-not(Test-Path -LiteralPath "$output\openxr_loader.dll") -or (Get-Item "$root\tests\ffvr_mock_openxr.cpp").LastWriteTimeUtc -gt (Get-Item "$output\openxr_loader.dll").LastWriteTimeUtc){
 & $cxx64 -std=c++17 -O2 -Wall -Wextra -Werror -Wno-missing-field-initializers -shared -static -I "$root\vendor" "$root\tests\ffvr_mock_openxr.cpp" -o "$output\openxr_loader.dll" -ld3d11 -ldxgi
 if ($LASTEXITCODE -ne 0) { throw 'Mock OpenXR loader compile failed.' }
}
if(-not(Test-Path -LiteralPath $publisher) -or (@("$root\tests\ffvr_panel_fixture.cpp","$root\src\ffvr_ipc.hpp","$root\src\ffvr_diagnostics.hpp") | Where-Object {(Get-Item $_).LastWriteTimeUtc -gt (Get-Item $publisher).LastWriteTimeUtc})){
 & $cxx32 -std=c++17 -O2 -Wall -Wextra -Werror -static -municode "$root\tests\ffvr_panel_fixture.cpp" -o $publisher
 if ($LASTEXITCODE -ne 0) { throw 'Synthetic x86 publisher compile failed.' }
}
$fixtureHandMode=if($PrepareOnly){'Native'}else{'DiagnosticProxies'}
@('[VR]', 'Stereo=1', 'Hands=1',"HandMode=$fixtureHandMode", 'StereoMaxPairAgeMs=150', 'StereoMaxEyeDeltaMs=100', '[Camera]', 'ControllerAim=1', '[Input]', 'Enabled=1', 'Context=Gameplay', 'HeadRelativeMovement=1') |
    Set-Content -LiteralPath "$output\ffvr.ini" -Encoding ascii
if($PrepareOnly){Write-Output "Prepared isolated mock: $output";return}
$oldReport = $env:FFVR_MOCK_REPORT
$oldTypeless = $env:FFVR_MOCK_TYPELESS
$mockReportPath = Join-Path $output ("mock-report-" + [Guid]::NewGuid().ToString('N') + '.json')
try {
    $env:FFVR_MOCK_REPORT = $mockReportPath
    $env:FFVR_MOCK_TYPELESS = if ($Typeless) { '1' } else { '0' }
    $fixtureMode = if ($NoEye) { '--no-eye' } elseif($Auto){'--auto'} else { '--stereo' }
    & $publisher $hostExe $fixtureMode
    if ($LASTEXITCODE -ne 0) { throw "Offline fixture failed with exit $LASTEXITCODE." }
} finally { $env:FFVR_MOCK_REPORT = $oldReport; $env:FFVR_MOCK_TYPELESS = $oldTypeless }
$report = Get-Content -LiteralPath $mockReportPath -Raw | ConvertFrom-Json
$reports = if ($ReportDirectory) { [IO.Path]::GetFullPath($ReportDirectory) } else { Join-Path $root 'reports' }
New-Item -ItemType Directory -Force -Path $reports | Out-Null
# Keep evidence even when a later assertion fails.
Copy-Item -LiteralPath "$output\FFVRHost.log" -Destination "$reports\offline-host-stereo-latest.log" -Force
Copy-Item -LiteralPath $mockReportPath -Destination "$reports\offline-host-stereo-latest.json" -Force
Copy-Item -LiteralPath "$output\FFVR-status.jsonl" -Destination "$reports\FFVR-status.jsonl" -Force
if (-not $report.mock -or $report.failures -ne 0 -or -not $report.sceneFinish) { throw 'Mock runtime reported a failure or unfinished session.' }
if ($report.sessionBegin -ne 1 -or $report.sessionEnd -ne 1) { throw 'Session lifecycle did not finish exactly once.' }
if ($NoEye) {
    if ($report.quadFrames -lt 2 -or $report.projectionFrames -ne 0) { throw 'Missing-eye case must show a flat panel without a fabricated stereo projection.' }
    if ($report.bluePixels[0] -lt 10 -or $report.orangePixels[0] -lt 10) { throw 'The fallback panel did not contain the captured test image.' }
} elseif ($report.projectionFrames -lt 2 -or $report.validProjectionFrames -ne $report.projectionFrames -or (!$Auto -and $report.quadFrames -ne 0) -or ($Auto -and $report.quadAfterProjection -ne 0)) { throw 'Invalid stereo layers, or a flat panel returned after automatic stereo activation.' }
$extraAcquires=$report.acquires-2*$report.projectionFrames
if ($report.acquires -ne $report.waits -or $report.waits -ne $report.releases -or (!$NoEye -and !$Auto -and $extraAcquires -ne 0) -or ($Auto -and ($extraAcquires -lt 0 -or $extraAcquires -gt $report.quadFrames))) { throw 'Swapchain lifecycle was unbalanced.' }
if ($report.waitFrames -ne $report.beginFrames -or $report.beginFrames -ne $report.endFrames) { throw 'Frame lifecycle was unbalanced.' }
if ($report.gripQueries -lt 4 -or $report.aimQueries -lt 4) { throw 'Both controller grip/aim spaces were not sampled.' }
if (!$NoEye) {
    foreach ($eye in 0, 1) {
        if ($report.bluePixels[$eye] -lt 10 -or $report.orangePixels[$eye] -lt 10) { throw "Eye $eye did not contain both colored controller proxies over its grayscale source image." }
    }
}
$log = Get-Content -LiteralPath "$output\FFVRHost.log" -Raw
if($Auto -and ($log -notmatch 'Input context=gameplay \(policy=auto nativeCameraReady=1\)' -or $log -match 'manual F6 selection|both-thumbstick chord\)')){throw 'Auto mode failed to enter gameplay without manual input.'}
if ($log -notmatch 'controller input emission disabled' -or (!$NoEye -and $log -notmatch 'Hands stats: mode=DiagnosticProxies .*proxyEyeViews=[1-9][0-9]* proxyMaxVertices=[1-9][0-9]*') -or ($NoEye -and $log -notmatch 'Stereo unavailable')) { throw 'Missing input-disable or expected render-path evidence.' }
if ((Get-FileHash -LiteralPath $productionLoader -Algorithm SHA256).Hash -ne $loaderHash) { throw 'Production OpenXR loader changed during an isolated fixture.' }
(Get-FileHash -LiteralPath $hostExe -Algorithm SHA256).Hash | Set-Content -LiteralPath "$reports\offline-host-binary.sha256" -Encoding ascii
if ($HostExecutable -and (Get-FileHash -LiteralPath $HostExecutable -Algorithm SHA256).Hash -ne (Get-FileHash -LiteralPath $hostExe -Algorithm SHA256).Hash) { throw 'The tested isolated host differs from the requested development binary.' }
if ($NoEye) { Write-Output "Offline fallback passed: $($report.quadFrames) flat-panel frames, no fabricated stereo." }
else { Write-Output "Offline host integration passed: $($report.validProjectionFrames) stereo frames, both controller proxies in both eye readbacks, balanced session/frame/swapchain lifecycle." }
