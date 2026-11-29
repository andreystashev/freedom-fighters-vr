param(
    [string]$Toolchain = $env:LLVM_MINGW_ROOT,
    [string]$OutputDirectory = 'build-stereo-dev',
    [string]$GameExecutable,
    [ValidateSet('Changed','Probe','Host','Settings','Launcher','All')][string]$Component='Changed',
    [ValidateSet('Affected','All','None')][string]$Tests='Affected',
    [switch]$Rebuild
)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$taskRootItem = Get-Item -LiteralPath $root -Force
if ($taskRootItem.Attributes -band [IO.FileAttributes]::ReparsePoint) {
    $taskTargets = @($taskRootItem.Target)
    if ($taskTargets.Count -ne 1 -or -not $taskTargets[0]) { throw 'Cannot resolve the checkout directory link.' }
    $taskCanonicalRoot = if ([IO.Path]::IsPathRooted($taskTargets[0])) { $taskTargets[0] } else { Join-Path (Split-Path -Parent $root) $taskTargets[0] }
    $taskCanonicalRoot = [IO.Path]::GetFullPath($taskCanonicalRoot)
    if (-not (Test-Path -LiteralPath $taskCanonicalRoot -PathType Container) -or
        -not (Test-Path -LiteralPath (Join-Path $taskCanonicalRoot 'src/probe.cpp') -PathType Leaf)) {
        throw 'The checkout directory link does not target Freedom Fighters VR sources.'
    }
    $root = $taskCanonicalRoot
}
if (-not $Toolchain) { $Toolchain = $env:VR_TOOLCHAIN }
if (-not $Toolchain) { throw 'Set LLVM_MINGW_ROOT or pass -Toolchain with the extracted Windows LLVM-MinGW directory.' }
$cc = Join-Path $Toolchain 'bin\i686-w64-mingw32-clang.exe'
$cxx = Join-Path $Toolchain 'bin\i686-w64-mingw32-clang++.exe'
$cxx64 = Join-Path $Toolchain 'bin\x86_64-w64-mingw32-clang++.exe'
foreach ($compiler in @($cc, $cxx, $cxx64)) {
    if (-not (Test-Path -LiteralPath $compiler)) { throw "Missing compiler: $compiler" }
}
$dist = if ([IO.Path]::IsPathRooted($OutputDirectory)) { $OutputDirectory } else { Join-Path $root $OutputDirectory }

$cache = Join-Path $root 'build-ps-x86'
New-Item -ItemType Directory -Force $dist, $cache | Out-Null
$minhook = Join-Path $root 'vendor\minhook'
$statePath=Join-Path $cache 'incremental-state.json'
$state=@{}
if(Test-Path -LiteralPath $statePath){$loaded=Get-Content -LiteralPath $statePath -Raw | ConvertFrom-Json;foreach($entry in $loaded.PSObject.Properties){$state[$entry.Name]=$entry.Value}}
$buildReport=[ordered]@{startedUtc=[DateTime]::UtcNow.ToString('o');outputDirectory=$dist;component=$Component;testMode=$Tests;success=$false;compiled=@();linked=@();testsRun=@();skipped=@()}
$includes=@("$root\src","$root\vendor","$minhook\include","$root\vendor\vr-mod-shared\include")
$compilerId=(& $cxx64 --version | Select-Object -First 1)
function Dependencies([string[]]$Files){
 $seen=@{};$queue=New-Object 'System.Collections.Generic.Queue[string]'
 foreach($item in $Files){if(-not [string]::IsNullOrWhiteSpace($item)){$queue.Enqueue([IO.Path]::GetFullPath($item))}}
 while($queue.Count){
  $item=$queue.Dequeue();if($seen.ContainsKey($item)){continue};if(-not(Test-Path -LiteralPath $item -PathType Leaf)){throw "Missing dependency: $item"};$seen[$item]=$true
  if([IO.Path]::GetExtension($item) -in @('.cpp','.c','.h','.hpp','.S')){
   foreach($match in [regex]::Matches([IO.File]::ReadAllText($item),'(?m)^\s*#\s*include\s*"([^"\r\n]+)"')){
    $header=$match.Groups[1].Value
    foreach($directory in @((Split-Path -Parent $item))+$includes){$candidate=Join-Path $directory $header;if(Test-Path -LiteralPath $candidate -PathType Leaf){$queue.Enqueue([IO.Path]::GetFullPath($candidate));break}}
   }
  }
 }
 return @($seen.Keys | Sort-Object)
}
function Fingerprint([string[]]$Files,[string]$Command){
 $parts=@($compilerId,$Command);foreach($file in (Dependencies $Files)){$parts+=($file+'='+ (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash)}
 $algorithm=[Security.Cryptography.SHA256]::Create();try{return ([BitConverter]::ToString($algorithm.ComputeHash([Text.Encoding]::UTF8.GetBytes(($parts -join "`n"))))).Replace('-','')}finally{$algorithm.Dispose()}
}
function Invoke-Cached([string]$Key,[string]$Compiler,[string[]]$Arguments,[string[]]$Files,[string]$Output,[string]$Kind='compiled'){
 $signature=Fingerprint $Files ($Compiler+' '+($Arguments -join '|'))
 $previous=$state[$Key];$currentHash=if(Test-Path -LiteralPath $Output){(Get-FileHash -LiteralPath $Output -Algorithm SHA256).Hash}else{''}
 if(-not $Rebuild -and $previous -and $previous.signature -eq $signature -and $previous.outputHash -eq $currentHash){$buildReport.skipped+= $Key;return}
 Write-Host "$Kind`: $Key"
 & $Compiler @Arguments
 if($LASTEXITCODE -ne 0){throw "Failed: $Key"}
 $state[$Key]=@{signature=$signature;outputHash=(Get-FileHash -LiteralPath $Output -Algorithm SHA256).Hash}
 $buildReport[$Kind]+=$Key
}
function Test-Cached([string]$Key,[string]$Executable,[string[]]$Arguments,[string[]]$Files){
 $signature=Fingerprint (@($Executable)+$Files) ($Arguments -join '|');$previous=$state['pass-'+$Key]
 if($Tests -ne 'All' -and -not $Rebuild -and -not $state['pending-test-'+$Key] -and $previous -and $previous.signature -eq $signature){$buildReport.skipped+='test-'+$Key;return}
 & $Executable @Arguments
 if($LASTEXITCODE -ne 0){throw "Test failed: $Key"}
 $state['pass-'+$Key]=@{signature=$signature};$state.Remove('pending-test-'+$Key);$buildReport.testsRun+=$Key
}
function Test-Affected([string]$Key,[string]$Executable,[string[]]$Files){
 if($Tests -eq 'All' -or $Rebuild -or $state['pending-test-'+$Key]){$state['pending-test-'+$Key]=$true;return $true}
 $signature=Fingerprint $Files 'test-source-dependencies';$previous=$state['seen-test-'+$Key]
 $affected=if($previous){$previous.signature -ne $signature}else{
  if(-not(Test-Path -LiteralPath $Executable)){$true}else{$built=(Get-Item -LiteralPath $Executable).LastWriteTimeUtc;[bool](@(Dependencies $Files | Where-Object {(Get-Item -LiteralPath $_).LastWriteTimeUtc -gt $built}).Count)}
 }
 if($affected){$state['pending-test-'+$Key]=$true;return $true}
 # Baseline an existing unchanged fixture, without claiming a new test pass.
 $state['seen-test-'+$Key]=@{signature=$signature};$buildReport.skipped+='unaffected-test-'+$Key;return $false
}
$flags=@('-std=c++17','-O2','-Wall','-Wextra','-Werror')
$selected=if($Component -in @('All','Changed')){@('Probe','Host','Launcher','Settings')}else{@($Component)}
try {
 if($selected -contains 'Probe'){
  $objects=@()
  foreach($source in @('buffer.c','hook.c','trampoline.c','hde\hde32.c')){
   $obj=Join-Path $cache (([IO.Path]::GetFileNameWithoutExtension($source))+'.obj');$src=Join-Path "$minhook\src" $source
   Invoke-Cached "minhook-$source" $cc @('-O2','-c',$src,'-o',$obj) @($src) $obj
   $objects+=$obj
  }
  foreach($source in @('probe','ffvr_capture','ffvr_native_camera')){
   $src="$root\src\$source.cpp";$obj="$cache\$source.obj"
   Invoke-Cached $source $cxx ($flags+@('-I',"$minhook\include",'-c',$src,'-o',$obj)) @($src) $obj
   $objects+=$obj
  }
  $src="$root\src\ffvr_camera_hook.S";$obj="$cache\camera-hook.obj"
  Invoke-Cached 'camera-hook' $cc @('-c',$src,'-o',$obj) @($src) $obj;$objects+=$obj
  $out="$dist\FreedomFightersVRProbe.dll"
  Invoke-Cached ('probe-link-'+$dist) $cxx (@('-shared','-static')+$objects+@("$root\src\probe.def",'-o',$out,'-luser32','-lbcrypt')) ($objects+@("$root\src\probe.def")) $out 'linked'
 }
 if($selected -contains 'Launcher'){
  $src="$root\src\launcher.cpp";$out="$dist\LaunchProbe.exe"
  Invoke-Cached ('launcher-'+$dist) $cxx ($flags+@('-static','-municode',$src,'-o',$out)) @($src) $out 'linked'
 }
 if($selected -contains 'Host'){
  $objects=@()
  foreach($source in @('ffvr_host','ffvr_hands_renderer')){
   $src="$root\src\$source.cpp";$obj="$cache\$source-x64.obj"
   Invoke-Cached $source $cxx64 ($flags+@('-Wno-missing-field-initializers','-I',"$root\vendor",'-c',$src,'-o',$obj)) @($src) $obj
   $objects+=$obj
  }
  $out="$dist\FFVRHost.exe"
  Invoke-Cached ('host-link-'+$dist) $cxx64 (@('-static','-municode')+$objects+@('-o',$out,'-ld3d11','-ldxgi','-luser32','-lgdi32')) $objects $out 'linked'
 }
 if($selected -contains 'Settings'){
  $src="$root\src\ffvr_settings.cpp";$out="$dist\FFVRSettings.exe"
  Invoke-Cached ('settings-'+$dist) $cxx64 ($flags+@('-static','-municode','-mwindows','-I',"$root\vendor\vr-mod-shared\include",$src,'-o',$out,'-lcomctl32','-lcomdlg32','-lshell32','-lole32','-lgdi32','-luser32','-ladvapi32','-ldwmapi','-luxtheme','-lbcrypt')) @($src) $out 'linked'
 }
 if($Tests -ne 'None'){
  # Affected tests follow their include graph, plus the implementations exercised.
  foreach($arch in @('i686','x86_64')){
   $compiler=Join-Path $Toolchain "bin\$arch-w64-mingw32-clang++.exe"
   foreach($test in @('input_test','pixels_test','overlay_test','ffvr_camera_test','capture_policy_test','hands_math_test','character_math_test','native_character_test','buffer_shadow_test','stereo_test','tracking_space_test','context_diagnostics_test')){
    $src="$root\tests\$test.cpp";$out="$cache\$test-$arch.exe"
    $related=switch($test){'ffvr_camera_test'{@("$root\src\ffvr_native_camera.cpp")};'capture_policy_test'{@("$root\src\ffvr_capture.cpp")};default{@()}}
    if(-not(Test-Affected "$test-$arch" $out (@($src)+$related))){continue}
    $testLibraries=@('-luser32');if($test -eq 'overlay_test'){$testLibraries+='-lgdi32'}
    Invoke-Cached "$test-$arch" $compiler ($flags+@('-static',$src,'-o',$out)+$testLibraries) @($src) $out
    Test-Cached -Key "$test-$arch" -Executable $out -Arguments @() -Files @($related)
    $state['seen-test-'+"$test-$arch"]=@{signature=(Fingerprint (@($src)+$related) 'test-source-dependencies')}
   }
  }
  $ipcAffected=Test-Affected 'ipc' "$cache\ipc-x86_64.exe" @("$root\tests\ffvr_ipc_test.cpp")
  if($ipcAffected){foreach($arch in @('i686','x86_64')){
   $src="$root\tests\ffvr_ipc_test.cpp";$out="$cache\ipc-$arch.exe";$compiler=Join-Path $Toolchain "bin\$arch-w64-mingw32-clang++.exe"
   Invoke-Cached "ipc-$arch" $compiler ($flags+@('-static','-municode',$src,'-o',$out)) @($src) $out
  }
  Test-Cached 'ipc' "$cache\ipc-x86_64.exe" @("$cache\ipc-i686.exe") @("$cache\ipc-i686.exe")
  $state['seen-test-ipc']=@{signature=(Fingerprint @("$root\tests\ffvr_ipc_test.cpp") 'test-source-dependencies')}
  }
  $out="$cache\hands-renderer-test.exe";$sources=@("$root\tests\hands_renderer_test.cpp","$root\src\ffvr_hands_renderer.cpp")
  if(Test-Affected 'hands-renderer' $out $sources){
   Invoke-Cached 'hands-renderer' $cxx64 ($flags+@('-static','-municode')+$sources+@('-o',$out,'-ld3d11')) $sources $out
   Test-Cached 'hands-renderer' $out @("$cache\hands-fixture") @()
   $state['seen-test-hands-renderer']=@{signature=(Fingerprint $sources 'test-source-dependencies')}
  }
  $pythonFiles=@("$root\tests\test_inspect_game.py","$root\tools\inspect_game.py")
  $pythonSig=Fingerprint $pythonFiles 'python-pe-tests'
  if($Tests -eq 'All' -or -not $state['python-pe'] -or $state['python-pe'].signature -ne $pythonSig){
   & python -m unittest discover -s "$root\tests" -p test_inspect_game.py -q;if($LASTEXITCODE -ne 0){throw 'PE parser tests failed'}
   $state['python-pe']=@{signature=$pythonSig};$buildReport.testsRun+='python-pe'
  }
 }
 if($GameExecutable -and $Tests -ne 'None'){
  $fixtureSig=Fingerprint @($GameExecutable,"$root\tools\verify_native_camera.py","$root\tools\inspect_game.py") 'native-fingerprint'
  if($Tests -eq 'All' -or -not $state['native-fingerprint'] -or $state['native-fingerprint'].signature -ne $fixtureSig){
   & python "$root\tools\verify_native_camera.py" $GameExecutable;if($LASTEXITCODE -ne 0){throw 'Native camera game fixture did not match'}
   $state['native-fingerprint']=@{signature=$fixtureSig};$buildReport.testsRun+='native-fingerprint'
  }
 }
 foreach($pair in @(@("$root\docs\PROTOTYPE-QUICKSTART.txt","$dist\README.txt"),@("$root\vendor\openxr_loader.dll","$dist\openxr_loader.dll"),@("$root\vendor\OPENXR-LICENSE","$dist\OPENXR-LICENSE.txt"),@("$root\vendor\JSONCPP-LICENSE","$dist\JSONCPP-LICENSE.txt"),@("$root\THIRD_PARTY_NOTICES.md","$dist\THIRD_PARTY_NOTICES.md"),@("$minhook\LICENSE.txt","$dist\MINHOOK-LICENSE.txt"))){
  if(-not(Test-Path -LiteralPath $pair[1]) -or (Get-FileHash -LiteralPath $pair[0]).Hash -ne (Get-FileHash -LiteralPath $pair[1]).Hash){Copy-Item -LiteralPath $pair[0] -Destination $pair[1] -Force}
 }
 Copy-Item -LiteralPath "$root\LICENSE" -Destination "$dist\LICENSE"
 Copy-Item -LiteralPath "$root\vendor\vr-mod-shared\LICENSE" -Destination "$dist\VR-MOD-SHARED-LICENSE.txt"
 if(-not(Test-Path -LiteralPath "$dist\ffvr.ini")){Copy-Item -LiteralPath "$root\profiles\ffvr.ini" -Destination "$dist\ffvr.ini"}
 if(-not(Test-Path -LiteralPath "$dist\licenses")){Copy-Item -LiteralPath "$root\licenses" -Destination $dist -Recurse}
 $sourceHead = if ((Test-Path -LiteralPath (Join-Path $root '.git')) -and (Get-Command git -ErrorAction SilentlyContinue)) {
  & git -C $root rev-parse HEAD
 }
 $manifest=[ordered]@{version='0.3.2-dev';sourceHead=$sourceHead;sourceState='development source';compiler=$compilerId;gameplayValidated=$false;artifacts=@()}
 foreach($name in @('FreedomFightersVRProbe.dll','LaunchProbe.exe','FFVRHost.exe','FFVRSettings.exe','openxr_loader.dll')){
  if(Test-Path -LiteralPath "$dist\$name"){$manifest.artifacts+=@{name=$name;sha256=(Get-FileHash -LiteralPath "$dist\$name" -Algorithm SHA256).Hash.ToLowerInvariant()}}
 }
 $manifest | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath "$dist\build-manifest.json" -Encoding utf8
 $buildReport.finishedUtc=[DateTime]::UtcNow.ToString('o')
 $buildReport.success=$true
 Write-Host "Working development build: $dist; compiled=$($buildReport.compiled.Count) linked=$($buildReport.linked.Count) tests=$($buildReport.testsRun.Count)"
} catch {
 $buildReport.failure=$_.Exception.Message;throw
} finally {
 $state | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath $statePath -Encoding utf8
 $buildReport | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath "$dist\build-run-latest.json" -Encoding utf8
}
