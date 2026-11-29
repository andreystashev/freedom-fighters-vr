param(
 [Parameter(Mandatory=$true)][string]$GameExecutable,
 [string]$ProbeDirectory='',
 [ValidateRange(5,120)][int]$Seconds=20,
 [ValidatePattern('^Scenes/[A-Za-z0-9_/-]+\.GMS$')][string]$Scene='Scenes/Singleplayer/C01A/FF-C01A_MAIN.GMS',
 [string]$Toolchain=$env:LLVM_MINGW_ROOT,
 [switch]$StereoRequired,
 [switch]$UseMockHost,
 [switch]$ThirdPersonReference,
 [switch]$Motion,
 [switch]$Combat,
 [ValidateSet('640x480','1280x720','1600x900','1920x1080')][string]$RenderResolution='640x480',
 [ValidateSet('Native','D3D9ExExperimental')][string]$Renderer='D3D9ExExperimental',
 [ValidateSet('Plain','Dash','Defines','AttachedDefines')][string]$ArgumentStyle='Defines'
)
$ErrorActionPreference='Stop'
if($Combat -and (-not $UseMockHost -or $ThirdPersonReference -or $Seconds -lt 25)){throw '-Combat requires the isolated mock host, first person, and at least 25 seconds.'}
if($Motion -and (-not $UseMockHost -or $ThirdPersonReference -or $Seconds -lt 20)){throw '-Motion requires -UseMockHost, first person, and at least 20 seconds to cover gameplay after scene loading.'}
$root=Split-Path -Parent $PSScriptRoot
$game=[IO.Path]::GetFullPath($GameExecutable)
if(Get-Process -Name Freedom -ErrorAction SilentlyContinue){throw 'Close the existing Freedom Fighters process before an isolated diagnostic. Other games may remain running.'}
if((Get-FileHash -LiteralPath $game -Algorithm SHA256).Hash -ne 'EAEAB2ED4431FDC528864C81E2A410F47E1FF3A783D671DA84D3AF721E7E506F'){throw 'Unsupported game EXE. This diagnostic only supports the fingerprinted GOG version.'}
if($Scene.Contains('..')){throw 'Scene traversal is not allowed.'}
$archive=Join-Path (Split-Path -Parent $game) ([IO.Path]::ChangeExtension($Scene,'.ZIP'))
if(-not(Test-Path -LiteralPath $archive -PathType Leaf)){throw "Installed scene archive missing: $archive"}
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zip=[IO.Compression.ZipFile]::OpenRead($archive)
try{if(-not($zip.Entries | Where-Object {$_.FullName -ieq $Scene})){throw 'Requested scene is not listed in the installed archive.'}}finally{$zip.Dispose()}
if (-not $Toolchain) { throw 'Set LLVM_MINGW_ROOT or pass -Toolchain.' }
$build=Join-Path $root 'build-background-tests'
New-Item -ItemType Directory -Force -Path $build | Out-Null
if(-not $ProbeDirectory){
 $ProbeDirectory=Join-Path $root 'build-stereo-dev'
 & "$root\build-vr.ps1" -OutputDirectory $ProbeDirectory -GameExecutable $GameExecutable -Toolchain $Toolchain
}
if($UseMockHost){
 & "$root\tests\test_host_offline.ps1" -HostExecutable (Join-Path $ProbeDirectory 'FFVRHost.exe') -PrepareOnly -Toolchain $Toolchain
 $mockHost=Join-Path $root 'build-tracking-dev\offline-fixture\FFVRHost.exe'
}
if($Renderer -eq 'D3D9ExExperimental'){
 $manifestPath=Join-Path $build 'background-renderer.json'
 $needRenderer=-not(Test-Path -LiteralPath "$build\d3d8.dll") -or -not(Test-Path -LiteralPath $manifestPath)
 if(-not $needRenderer){
  $backend=Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json
  $needRenderer=$backend.patchSha256 -ne (Get-FileHash "$root\tools\patches\d3d8to9-background.patch" -Algorithm SHA256).Hash -or $backend.profileShimSha256 -ne (Get-FileHash "$root\tests\background_profile.cpp" -Algorithm SHA256).Hash -or $backend.diagnosticsSha256 -ne (Get-FileHash "$root\src\ffvr_diagnostics.hpp" -Algorithm SHA256).Hash -or $backend.dllSha256 -ne (Get-FileHash "$build\d3d8.dll" -Algorithm SHA256).Hash
 }
 if($needRenderer){& "$root\tools\build-background-renderer.ps1" -Toolchain $Toolchain}
 if(-not(Test-Path -LiteralPath "$env:WINDIR\SysWOW64\d3dx9_43.dll")){throw 'The test backend requires the installed x86 DirectX D3DX9 runtime.'}
 $mirror=Join-Path $build 'game-d3d9ex'
 New-Item -ItemType Directory -Force -Path $mirror | Out-Null
 $gameFolder=Split-Path -Parent $game
 foreach($name in @('Freedom.Exe','eax.dll','streams.wav')){
  if(-not(Test-Path -LiteralPath (Join-Path $mirror $name))){Copy-Item -LiteralPath (Join-Path $gameFolder $name) -Destination $mirror}
 }
 $scenes=Join-Path $mirror 'Scenes'
 if(-not(Test-Path -LiteralPath $scenes)){New-Item -ItemType Junction -Path $scenes -Value (Join-Path $gameFolder 'Scenes') | Out-Null}
 if((Get-Item -LiteralPath $scenes -Force).Target -ne (Join-Path $gameFolder 'Scenes')){throw 'Unexpected scene junction target in test mirror.'}
 Copy-Item -LiteralPath "$build\d3d8.dll" -Destination $mirror -Force
 Copy-Item -LiteralPath "$build\D3D8TO9-LICENSE.md" -Destination $mirror -ErrorAction Stop
 $game=Join-Path $mirror 'Freedom.Exe'
 if((Get-FileHash -LiteralPath $game -Algorithm SHA256).Hash -ne 'EAEAB2ED4431FDC528864C81E2A410F47E1FF3A783D671DA84D3AF721E7E506F'){throw 'Test mirror EXE differs from the supported game.'}
}
$runnerExecutable=Join-Path $build 'background-runner.exe'
$runnerInputs=@("$root\tests\background_runner.cpp","$root\src\ffvr_ipc.hpp","$root\src\ffvr_stereo.hpp")
if(-not(Test-Path -LiteralPath $runnerExecutable) -or ($runnerInputs | Where-Object {(Get-Item -LiteralPath $_).LastWriteTimeUtc -gt (Get-Item -LiteralPath $runnerExecutable).LastWriteTimeUtc})){
 & "$Toolchain\bin\x86_64-w64-mingw32-clang++.exe" -std=c++17 -O2 -Wall -Wextra -Werror -static -municode "$root\tests\background_runner.cpp" -o $runnerExecutable -luser32 -lole32 -luuid
 if($LASTEXITCODE -ne 0){throw 'Background runner build failed.'}
}
$run=Join-Path $root ('reports\background-' + (Get-Date -Format 'yyyyMMdd-HHmmss') + '-' + [Guid]::NewGuid().ToString('N').Substring(0,8))
New-Item -ItemType Directory -Path $run | Out-Null
$profile=Join-Path $run 'profile\IO Interactive\Freedom Fighters'
New-Item -ItemType Directory -Force -Path $profile | Out-Null
$engineScene=$Scene.Substring('Scenes/'.Length).Replace('/','\')
@('Window 1',('Resolution '+$RenderResolution),'Antialias 0',('DefaultScene '+$engineScene),'SoundDll nosounddll') | Set-Content -LiteralPath (Join-Path $profile 'freedom.ini') -Encoding ascii
Copy-Item -LiteralPath (Join-Path $ProbeDirectory 'LaunchProbe.exe') -Destination "$run\LaunchProbe.exe"
Copy-Item -LiteralPath (Join-Path $ProbeDirectory 'FreedomFightersVRProbe.dll') -Destination $run
Copy-Item -LiteralPath "$root\profiles\ffvr.ini" -Destination "$run\ffvr.ini"
if($ThirdPersonReference){$configuration=[IO.File]::ReadAllText("$run\ffvr.ini");[IO.File]::WriteAllText("$run\ffvr.ini",$configuration.Replace('FirstPerson=1','FirstPerson=0'))}
function Quote-Argument([string]$Value){
 $result='"';$slashes=0
 foreach($character in $Value.ToCharArray()){
  if($character -eq '\'){$slashes++;continue}
  if($character -eq '"'){$result+=('\\'*$slashes)+'\"'}else{$result+=('\'*$slashes)+$character}
  $slashes=0
 }
 return $result+('\\'*$slashes)+'"'
}
# Engine command line is interpreted only by Freedom.Exe, never by a shell.
# Request a private SavePath. Resolution of this engine option is not yet
# dynamically verified. The test backend redirects known folders instead.
# No real headset host or input is started.
$engineArgs='DefaultScene='+$Scene+' Window=1 Resolution='+$RenderResolution+' SoundDll=nosounddll SavePath="'+$run.Replace('\','/')+'/saves"'
if($ArgumentStyle -eq 'Dash'){$engineArgs='-'+$engineArgs.Replace(' Window=',' -Window=').Replace(' Resolution=',' -Resolution=').Replace(' SoundDll=',' -SoundDll=').Replace(' SavePath=',' -SavePath=')}
if($ArgumentStyle -eq 'Defines'){$engineArgs='-D '+$engineArgs.Replace(' Window=',' -D Window=').Replace(' Resolution=',' -D Resolution=').Replace(' SoundDll=',' -D SoundDll=').Replace(' SavePath=',' -D SavePath=')}
if($ArgumentStyle -eq 'AttachedDefines'){$engineArgs='-D'+$engineArgs.Replace(' Window=',' -DWindow=').Replace(' Resolution=',' -DResolution=').Replace(' SoundDll=',' -DSoundDll=').Replace(' SavePath=',' -DSavePath=')}
$argsLine=(Quote-Argument "$run\LaunchProbe.exe")+' '+(Quote-Argument $game)+' '+$Seconds+' '+(Quote-Argument $engineArgs)
if($UseMockHost){$argsLine+=' '+(Quote-Argument $mockHost)}
$userIni=Join-Path ([Environment]::GetFolderPath('ApplicationData')) 'IO Interactive\Freedom Fighters\freedom.ini'
$userIniBefore=if(Test-Path -LiteralPath $userIni){(Get-FileHash -LiteralPath $userIni -Algorithm SHA256).Hash}else{''}
$previousMotion=$env:FFVR_MOCK_MOTION
$previousCombat=$env:FFVR_COMBAT_TEST
try{
 $env:FFVR_MOCK_MOTION=if($Motion){'1'}else{'0'}
 $env:FFVR_COMBAT_TEST=if($Combat){'1'}else{'0'}
 $child=Start-Process -FilePath "$build\background-runner.exe" -ArgumentList $argsLine -WorkingDirectory $run -WindowStyle Hidden -PassThru -RedirectStandardOutput "$run\runner.stdout.txt" -RedirectStandardError "$run\runner.stderr.txt"
}finally{$env:FFVR_MOCK_MOTION=$previousMotion;$env:FFVR_COMBAT_TEST=$previousCombat}
$null=$child.Handle
if(-not $child.WaitForExit(($Seconds+45)*1000)){$child.Kill();$child.WaitForExit();throw "Runner timeout; its owned job was closed. Evidence: $run"}
$child.WaitForExit()
Get-Content -LiteralPath "$run\runner.stdout.txt"
Get-Content -LiteralPath "$run\runner.stderr.txt"
if(Test-Path -LiteralPath "$run\background-report.json"){
 $report=Get-Content -LiteralPath "$run\background-report.json" -Raw | ConvertFrom-Json
 $report | Add-Member -NotePropertyName requestedScene -NotePropertyValue $Scene
 $report | Add-Member -NotePropertyName gameSha256 -NotePropertyValue (Get-FileHash -LiteralPath $game -Algorithm SHA256).Hash
 $report | Add-Member -NotePropertyName renderer -NotePropertyValue $Renderer
 $report | Add-Member -NotePropertyName motion -NotePropertyValue ([bool]$Motion)
 $report | Add-Member -NotePropertyName combatScript -NotePropertyValue ([bool]$Combat)
 $report | Add-Member -NotePropertyName requestedResolution -NotePropertyValue $RenderResolution
 $report | Add-Member -NotePropertyName thirdPersonReference -NotePropertyValue ([bool]$ThirdPersonReference)
 $userIniAfter=if(Test-Path -LiteralPath $userIni){(Get-FileHash -LiteralPath $userIni -Algorithm SHA256).Hash}else{''}
 $report | Add-Member -NotePropertyName sharedSettingsUnchanged -NotePropertyValue ($userIniBefore -eq $userIniAfter)
 if($Renderer -eq 'D3D9ExExperimental'){$report | Add-Member -NotePropertyName rendererSha256 -NotePropertyValue (Get-FileHash -LiteralPath "$build\d3d8.dll" -Algorithm SHA256).Hash}
 $report | ConvertTo-Json | Set-Content -LiteralPath "$run\background-report.json" -Encoding utf8
}
Write-Output "Evidence directory: $run"
if($UseMockHost){
 foreach($name in @('FFVRHost.log','FFVR-status.jsonl')){Copy-Item -LiteralPath (Join-Path (Split-Path -Parent $mockHost) $name) -Destination $run -Force}
 if(-not(Test-Path -LiteralPath "$run\mock-runtime.json")){throw 'Mock host did not finish its frame/session lifecycle.'}
 $mockReport=Get-Content -LiteralPath "$run\mock-runtime.json" -Raw | ConvertFrom-Json
 if($mockReport.failures -or (-not $ThirdPersonReference -and $mockReport.projectionFrames -lt 2) -or ($ThirdPersonReference -and $mockReport.quadFrames -lt 1)){throw 'Real-game capture did not reach the expected OpenXR layers in the isolated mock host.'}
 $hostLog=Get-Content -LiteralPath "$run\FFVRHost.log" -Raw
 $statuses=@(Get-Content -LiteralPath "$run\FFVR-status.jsonl" | ForEach-Object {$_ | ConvertFrom-Json})
 $nativeRig=@($statuses | Where-Object {$_.nativeRigApplied[0] -gt 0 -and $_.nativeRigApplied[1] -gt 0 -and $_.headAnchors -gt 0 -and $_.headHidden -gt 0 -and $_.skinPalettes -gt 0 -and $_.nativeSkinDraws -gt 0})
 if($Combat){
  if(-not(Test-Path "$run\profile\input-script.json")){throw 'The private window script did not run; no gameplay input result can be inferred.'}
  $inputReport=Get-Content "$run\profile\input-script.json" -Raw|ConvertFrom-Json
  if(-not $inputReport.giveAll -or -not $inputReport.ownedWindow -or $inputReport.events -lt 10){throw 'Incomplete private command/window-message evidence.'}
  $weaponTargets=($statuses|Measure-Object weaponTargets -Maximum).Maximum;$weaponPoses=($statuses|Measure-Object weaponPoses -Maximum).Maximum
  if($Motion -and $weaponTargets -lt 1){throw 'Synthetic trigger phases did not reach the native weapon target setter.'}
  Write-Output "Private script delivered $($inputReport.events) window messages; native targets=$weaponTargets attachments=$weaponPoses. Message delivery does not prove walking or firing."
 }
 if(-not $ThirdPersonReference -and ($hostLog -notmatch 'Input context=gameplay \(policy=auto nativeCameraReady=1\)' -or -not $nativeRig.Count -or ($statuses | Where-Object nativeSkinFailed))){throw 'Missing automatic gameplay transition, native arm IK, head anchor or successful native colour draw.'}
 if($Motion){
  $activeMotion=@($statuses | Where-Object {$_.nativeApplied -gt 0 -and $_.nativeSkinDraws -gt 0 -and $_.cameraReady})
  $headX=@($activeMotion | ForEach-Object {$_.headPosition[0]}) | Measure-Object -Minimum -Maximum
  $leftY=@($activeMotion | ForEach-Object {$_.gripPositions[0][1]}) | Measure-Object -Minimum -Maximum
  $rightY=@($activeMotion | ForEach-Object {$_.gripPositions[1][1]}) | Measure-Object -Minimum -Maximum
  $turn=@($activeMotion | ForEach-Object {$_.turnYaw}) | Measure-Object -Minimum -Maximum
  $heading=@($activeMotion | ForEach-Object {$_.movementYaw}) | Measure-Object -Minimum -Maximum
  $lost=@($activeMotion | Where-Object {$_.gripFlags[0] -gt 0 -and $_.gripFlags[1] -eq 0 -and $_.nativeRigApplied[1] -gt 0})
  $independentLoss=$false
  foreach($entry in $lost){$recovered=$activeMotion | Where-Object {$_.tick -gt $entry.tick -and $_.gripFlags[1] -gt 0} | Select-Object -First 1
   if($recovered -and $recovered.nativeRigApplied[0] -gt $entry.nativeRigApplied[0] -and $recovered.nativeRigApplied[1]-$entry.nativeRigApplied[1] -le 2){$independentLoss=$true}}
  if($mockReport.motionPhases -ne 31 -or $mockReport.rightLostQueries -lt 1 -or $headX.Maximum-$headX.Minimum -lt .05 -or
      $leftY.Maximum-$leftY.Minimum -lt .1 -or $rightY.Maximum-$rightY.Minimum -lt .1 -or $turn.Maximum-$turn.Minimum -lt .4 -or $heading.Maximum-$heading.Minimum -lt .15 -or -not $independentLoss){throw 'Incomplete motion, snap turn, independent hands or right-hand tracking-loss evidence during native gameplay.'}
  Write-Output 'Motion regression: HMD 6DoF, independent grip poses, snap turn, movement heading and right-hand tracking loss observed. No system input was emitted.'
 }
}
if($report -and $report.probeUnavailable){throw "D3D8 diagnostic unavailable on the isolated desktop. No foreground fallback was attempted. Evidence: $run"}
if($report -and -not $report.sharedSettingsUnchanged){throw 'The normal game settings changed during the test; no attempt was made to overwrite concurrent changes.'}
if($child.ExitCode -ne 0){throw "Background test exit $($child.ExitCode). See evidence directory."}
if($StereoRequired -and -not $ThirdPersonReference -and $report.stereoPairs -lt 1){throw 'Game rendered in the background, but no native stereo pair was acknowledged.'}
