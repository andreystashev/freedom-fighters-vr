param([string]$BuildDirectory='', [string]$OutputDirectory='')
$ErrorActionPreference='Stop'
$root=Split-Path -Parent $PSScriptRoot
if(-not $BuildDirectory){$BuildDirectory=Join-Path $root 'build-stereo-dev'}
$build=[IO.Path]::GetFullPath($BuildDirectory)
if(-not $OutputDirectory){$OutputDirectory=Join-Path $root 'reports\diagnostics-latest'}
$output=[IO.Path]::GetFullPath($OutputDirectory)
if($output -eq $build){throw 'Diagnostic output must be separate from the working build.'}
New-Item -ItemType Directory -Force -Path $output | Out-Null
$entries=@();$invalid=0
$status=Join-Path $build 'FFVR-status.jsonl'
if(Test-Path -LiteralPath $status){foreach($line in (Get-Content -LiteralPath $status -Tail 12000 -Encoding utf8)){try{$entries+=($line | ConvertFrom-Json)}catch{$invalid++}}}
$reasons=@();foreach($group in ($entries | Group-Object reason)){$reasons+=@{reason=$group.Name;samples=$group.Count}}
$summary=[ordered]@{collectedUtc=[DateTime]::UtcNow.ToString('o');buildDirectory=$build;statusSamples=$entries.Count;partialOrInvalidLines=$invalid;reasons=$reasons;lastStatus=if($entries.Count){$entries[-1]}else{$null};highWater=@{};findings=@();artifacts=@()}
$summary.binaryHashScope='Current files in the selected directory; historical logs may describe earlier binaries.'
foreach($field in @('captured','pairs','projectionFrames','handEyeViews','nativeObserved','nativeApplied','nativeProjection','nativeAim','nativeAimCalls','nativeRigCalls','nativeRigRejected','headAnchors','headHidden','skinPalettes','nativeSkinDraws','weaponTargetCalls','weaponTargets','weaponPoseCalls','weaponPoses','weaponRejected','rejectedEyes','expiredPairs','eyeDeltaMaxMs','pairAgeMaxMs')){
 $available=@($entries | Where-Object {$null -ne $_.PSObject.Properties[$field]})
 if($available.Count){$summary.highWater[$field]=($available | Measure-Object -Property $field -Maximum).Maximum}
}
$rigEntries=@($entries | Where-Object {$_.nativeRigApplied -and $_.nativeRigApplied.Count -eq 2})
if($rigEntries.Count){$summary.highWater.nativeRigApplied=@((($rigEntries | ForEach-Object {$_.nativeRigApplied[0]}) | Measure-Object -Maximum).Maximum,(($rigEntries | ForEach-Object {$_.nativeRigApplied[1]}) | Measure-Object -Maximum).Maximum)}
$summary.nativeSkinFailureSamples=@($entries | Where-Object {$_.nativeSkinFailed -eq $true}).Count
$summary.testNoInputSamples=@($entries | Where-Object {$_.testNoInput -eq $true}).Count
$summary.weaponCalibratedSamples=@($entries | Where-Object {$_.weaponCalibrated -eq $true}).Count
$summary.muzzleReticleSamples=@($entries | Where-Object {$_.muzzleReticle -eq $true}).Count
$summary.inventorySamples=@($entries | Where-Object {$_.inventoryActive -eq $true}).Count
$summary.renderSources=@($entries | Where-Object {$_.renderSource -and $_.renderSource.Count -eq 2} | ForEach-Object { "$($_.renderSource[0])x$($_.renderSource[1])" } | Sort-Object -Unique)
if($summary.highWater.ContainsKey('weaponPoses') -and $summary.highWater.weaponPoses -eq 0){$summary.findings+='The recorded run did not exercise the tracked wrist attachment output. Equipped weapon alignment is unverified.'}
$trace=Join-Path $build 'FreedomFightersVR.trace.jsonl'
if(Test-Path -LiteralPath $trace){foreach($line in (Get-Content -LiteralPath $trace -Tail 5000 -Encoding utf8)){
 try{$event=$line|ConvertFrom-Json}catch{continue}
 if($event.event -eq 'capture_performance' -and $event.detail -match 'frames=(\d+) source=(\d+)x(\d+) readbackTotalUs=(\d+) resizeTotalUs=(\d+) sourceBytes=(\d+)'){
  $frames=[double]$matches[1];if($frames -gt 0){$summary.capturePerformance=@{frames=$frames;sourceWidth=[int]$matches[2];sourceHeight=[int]$matches[3];meanReadbackMs=[double]$matches[4]/$frames/1000;meanResizeMs=[double]$matches[5]/$frames/1000;sourceBytes=[long]$matches[6]}}
 }
}}
$hostLog=Join-Path $build 'FFVRHost.log'
if($summary.capturePerformance -and $summary.capturePerformance.sourceWidth -ge 3840){$summary.findings+='Actual capture source is 4K or larger. Check the native game ini resolution; the command-line override alone may be ignored.'}
if(Test-Path -LiteralPath $hostLog){
 $text=Get-Content -LiteralPath $hostLog -Raw -Encoding utf8
 if($text -match 'Initial context=menu' -and $text -notmatch 'Input context=gameplay'){$summary.findings+='The recorded host stayed in manual Menu for the whole run; no immersive request was enabled.'}
 if($text -match 'CreateRenderTargetView.*failed'){$summary.findings+='Host failed while creating a render target.'}
 $summary.runtime=if($text -match 'OpenXR runtime: ([^;\r\n]+)'){$matches[1]}else{'unknown'}
}
if($entries.Count -and $summary.highWater.pairs -eq 0){$summary.findings+='No accepted stereo pairs in this run. See reason samples and nativeGate.'}
if($entries.Count -and $summary.highWater.nativeAimCalls -eq 0){
 if($summary.highWater.nativeAim -gt 0){$summary.findings+='The legacy aim updater was not called; native look writes were observed through the owned camera route. Shot direction remains unverified.'}
 else{$summary.findings+='Neither legacy aim updater calls nor native look writes were observed; shot direction is unverified.'}
}
foreach($name in @('FFVRHost.log','FFVR-status.jsonl','FreedomFightersVR.trace.jsonl','build-manifest.json','build-run-latest.json','ffvr.ini','settings-check.txt')){
 $path=Join-Path $build $name
 if(Test-Path -LiteralPath $path){Copy-Item -LiteralPath $path -Destination (Join-Path $output $name) -Force;$summary.artifacts+=$name}
}
foreach($name in @('FFVRHost.exe','FreedomFightersVRProbe.dll','FFVRSettings.exe','LaunchProbe.exe','openxr_loader.dll')){
 $path=Join-Path $build $name;if(Test-Path -LiteralPath $path){$summary.artifacts+=@{binary=$name;sha256=(Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash}}
}
$summary | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $output 'summary.json') -Encoding utf8
Write-Output "Diagnostics: $output\summary.json"
foreach($finding in $summary.findings){Write-Output $finding}
