param(
 [ValidateSet('Camera','Input','Host','InstalledGame')][string]$Check='Camera',
 [string]$GameExecutable,
 [ValidateRange(5,120)][int]$Seconds=20,
 [switch]$StereoRequired,
 [switch]$UseMockHost,
 [switch]$Motion,
 [switch]$Combat,
 [ValidateSet('640x480','1280x720','1600x900','1920x1080')][string]$RenderResolution='640x480',
 [string]$Scene='Scenes/Singleplayer/C01A/FF-C01A_MAIN.GMS',
 [string]$Toolchain=$env:LLVM_MINGW_ROOT
)
$ErrorActionPreference='Stop'
if ($Check -in @('Camera', 'InstalledGame') -and -not $GameExecutable) {
 throw 'Pass -GameExecutable with the supported GOG Freedom.exe for this check.'
}
$root=Split-Path -Parent $PSScriptRoot
$reportDir=Join-Path $root ('reports\checks-' + [DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss')+'-'+[Guid]::NewGuid().ToString('N').Substring(0,8))
if($Check -ne 'InstalledGame'){New-Item -ItemType Directory -Path $reportDir | Out-Null}
switch($Check){
 'Camera' {
  # Executes original native camera/aim code in Unicorn, no game process.
  & python "$root\tools\test_native_camera_fixture.py" $GameExecutable --unicorn-dir "$root\reports\pydeps" | Tee-Object -FilePath "$reportDir\camera.json"
  if($LASTEXITCODE -ne 0){throw 'Native camera fixture failed. Unicorn 2.x is required (reports/pydeps or Python site-packages).'}
 }
 'Input' {
  if (-not $Toolchain) { throw 'Set LLVM_MINGW_ROOT or pass -Toolchain.' }
  foreach($arch in @('i686','x86_64')){
   $test=Join-Path $reportDir "input-$arch.exe"
   & "$Toolchain\bin\$arch-w64-mingw32-clang++.exe" -std=c++17 -O2 -Wall -Wextra -Werror -static "$root\tests\input_test.cpp" -o $test -luser32
   if($LASTEXITCODE -ne 0){throw 'Input fixture compile failed.'}
   & $test | Tee-Object -FilePath "$reportDir\input-$arch.txt"
   if($LASTEXITCODE -ne 0){throw 'Input fixture failed.'}
  }
 }
 'Host' {
  & "$root\tests\test_host_offline.ps1" -Auto -Typeless -ReportDirectory $reportDir -Toolchain $Toolchain
 }
 'InstalledGame' {
  & "$root\tools\test-installed-background.ps1" -GameExecutable $GameExecutable -Seconds $Seconds -Scene $Scene -Toolchain $Toolchain -StereoRequired:$StereoRequired -UseMockHost:$UseMockHost -Motion:$Motion -Combat:$Combat -RenderResolution $RenderResolution
  return
 }
}
Write-Output "Check=$Check; evidence: $reportDir"
