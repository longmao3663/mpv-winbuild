#requires -Version 7.2
# SPDX-License-Identifier: GPL-2.0-or-later
# Builds only in the already provisioned V9 QA and existing Flutter build trees.
# The publisher uses an in-memory signing key, not a new machine certificate.
# No HDMI, sound-device open, trial directory, physical approval or live dispatch.
[CmdletBinding()]param([switch]$VerifySignerOnly,[switch]$Cb1Master=$true)
$ErrorActionPreference='Stop'
$r=(Resolve-Path "$PSScriptRoot/../../../..").Path;$q=(Resolve-Path "$r/qa/v9-core15").Path
$app=(Resolve-Path "$r/FlyNarwhal-dvinfo").Path
$build=(Resolve-Path "$app/build/windows/x64/runner/Release").Path
$cand=Join-Path $q 'yu-tvled-p1-trial.exe'
$utf=[Text.UTF8Encoding]::new($false)
function hash([string]$path){(Get-FileHash -LiteralPath $path -Algorithm SHA256 -ErrorAction Stop).Hash.ToLowerInvariant()}
function hex([byte[]]$bytes){[Convert]::ToHexString($bytes).ToLowerInvariant()}
function expect([string]$path,[string]$digest){if((hash $path) -ne $digest){throw "Pinned input mismatch: $path"}}
. (Join-Path $PSScriptRoot 'Invoke-V8NativeLogged.ps1')
$archive=Join-Path $r 'dual-hwdec-qa/mpv-dv-v8-cb1hdr10-a3537c1-sdk-x64.7z'
$lock=Join-Path $r 'dual-hwdec-qa/windows-engine-v8-cb1hdr10-a3537c1.lock.json'
expect $archive '817b995d83dfee0ad888406e3d5ef2deaf2a523c8dab6726f339849686e512ca'
expect $lock 'f8b700334046e92fd268ec1d457dfb9db6ffd86b074deba92212456558601ed9'
$film='2bfd4545d109b3d253353f2bf5cf41d8106e11425ebf10b6e98147f800269537'
$pat='5ecc72a70a14af909e038b7c853ac02942237aebd2c4a66df2ebb96ea9e6e266'
$old='1440395356d3fddb3468c9bb37e7af78eab757f8266dfd710c8f15d5de0b13d8'
expect "$q/yu-tvled-v9-hdr42212-p7-stream15-once.exe" $film
expect "$r/qa/v9-pattern/KodiTvled-WCG-HDR42212-Off.exe" $pat
expect "$r/qa/v9-core/yu-tvled-v9.exe" $old
$mutex=[Threading.Mutex]::new($false,'Local\YU_V8_COMPILE_WORKTREE');$mine=$false;$key=$null
$before=@{};$names=@('FLYNARWHAL_LOCAL_LIBMPV_ARCHIVE','FLYNARWHAL_LOCAL_LIBMPV_SDK','FLYNARWHAL_V8_COMPILE_ONLY_LOCK','YU_P1_SIGNED_TRIAL_BUILD')
foreach($n in $names){$before[$n]=[Environment]::GetEnvironmentVariable($n,'Process')}
try{
 try{$mine=$mutex.WaitOne(0)}catch [Threading.AbandonedMutexException]{$mine=$true}
 if(!$mine){throw 'Another app build currently owns this checkout'}
 # Keep any earlier completed release valid. Use a new separately approved
 # release slot or explicitly archive it outside this script before rebuilding.
 if((Test-Path -LiteralPath "$q/p1-release-cohort.manifest") -or (Test-Path -LiteralPath "$q/p1-release-cohort.sig")){throw 'Prior signed release exists; it will not be overwritten.'}
 $key=[Security.Cryptography.ECDsa]::Create([Security.Cryptography.ECCurve+NamedCurves]::nistP256)
 $public=$key.ExportParameters($false).Q
 [byte[]]$xy=@($public.X)+@($public.Y)
 if($xy.Count -ne 64){throw 'Wrong publisher public key'}
 $cohort=hex ([Security.Cryptography.SHA256]::HashData($xy))
 $inc='inline constexpr std::array<uint8_t,64> release_public_xy{'+(($xy|ForEach-Object {'0x{0:x2}'-f$_}) -join ',')+"};"
 [IO.File]::WriteAllText("$q/p1-trial-p256-public.inc",$inc+[char]10,$utf)
 & "$PSScriptRoot/p1-trial-build.ps1" -WithPinnedReleaseKey -Cb1Master:$Cb1Master
 if($LASTEXITCODE){throw 'Native build rejected'}
 $chs=hash $cand
 $fixture=[Text.Encoding]::ASCII.GetBytes("YU P1 standard signing functional fixture $cohort")
 $sig=$key.SignData($fixture,[Security.Cryptography.HashAlgorithmName]::SHA256,[Security.Cryptography.DSASignatureFormat]::IeeeP1363FixedFieldConcatenation)
 if($sig.Count -ne 64){throw 'Bad fixed signature length'}
 [IO.File]::WriteAllBytes("$q/p1-signing-fixture.bin",$fixture);[IO.File]::WriteAllBytes("$q/p1-signing-fixture.sig",$sig)
 & $cand --p1-release-signature-selftest
 if($LASTEXITCODE){throw 'Standard verifier failed its interoperability or changed-input rejection check'}
 if($VerifySignerOnly){Write-Output "Signer-only functional tests completed. No release manifest issued, app build not started.";return}
 $env:YU_P1_SIGNED_TRIAL_BUILD="1"
 $env:FLYNARWHAL_LOCAL_LIBMPV_ARCHIVE=$archive
 [Environment]::SetEnvironmentVariable('FLYNARWHAL_LOCAL_LIBMPV_SDK',$null,'Process')
 $env:FLYNARWHAL_V8_COMPILE_ONLY_LOCK=$lock
 $ff=Get-Command flutter.bat -CommandType Application -ErrorAction Stop | Select-Object -First 1
 $defs=@('YU_WINDOWS_CB1_D3D11=true','YU_WINDOWS_CB1_HDR10=true','YU_WINDOWS_DV_DUAL_LAYER_DECODE=true','YU_WINDOWS_DV_DUAL_LAYER_NATIVE_DECODE=true','YU_WINDOWS_DV_DUAL_LAYER_NATIVE_CB1_SDR=true','YU_WINDOWS_DV_DUAL_LAYER_COPYBACK_CB1_SDR=true','YU_WINDOWS_DV_DUAL_LAYER_NATIVE_CB1_HDR10=true','YU_WINDOWS_DV_DUAL_LAYER_COPYBACK_CB1_HDR10=true','YU_WINDOWS_TVLED_V8_FILM_EXPERIMENT=false','YU_WINDOWS_TVLED_V8_UI_PREVIEW=true',"YU_WINDOWS_TVLED_V9_STATUS_SHA256=$old",'YU_WINDOWS_TVLED_V9_FILM_TEST=true',"YU_WINDOWS_TVLED_V9_FILM_SHA256=$film","YU_WINDOWS_TVLED_V9_PATTERN_SHA256=$pat",'YU_WINDOWS_TVLED_P1_TRIAL_UI=true','YU_WINDOWS_TVLED_P1_TRIAL_NATIVE_ENABLED=true',"YU_WINDOWS_TVLED_P1_TRIAL_SHA256=$chs","YU_WINDOWS_TVLED_P1_TRIAL_COHORT=$cohort")|ForEach-Object{"--dart-define=$_"}
 $log="$q/p1-app-build-$cohort.log"
 Push-Location -LiteralPath $app
 try{Invoke-V8NativeLogged -File $ff.Source -Arguments (@('build','windows','--release','--no-pub')+@($defs)) -LogPath $log}
 finally{Pop-Location}
 if(!(Select-String -LiteralPath "$app/build/windows/x64/CMakeCache.txt" -Pattern '^YU_P1_APP_BRIDGE_ENABLE:BOOL=ON$' -Quiet)){throw 'Required native P1 trial bridge was not built; refusing to sign.'}
 $appExe=(Resolve-Path "$build/YUPlayer.exe").Path
 expect "$build/libmpv-2.dll" '7d344c460a1a240de73fa612c21ad38336862d4e32e8cbf9a8b3181339770c7e'
 if(!(Test-Path -LiteralPath "$build/data/app.so") -or !(Test-Path -LiteralPath "$build/media_kit_libs_windows_video_plugin.dll")){throw 'Incomplete Flutter installation'}
 $lines=[Collections.Generic.List[string]]::new()
 foreach($l in @('YU-TVLED-P1-RELEASE/1',"cohort=$cohort","app_path=$appExe","app=$(hash $appExe)","candidate=$chs","sdk_pins=$(hash "$q/candidate-pins.inc")","audio=$(hash "$q/libmpv-p1-audio.dll")",'endpoint_policy=same-sony-exact-active-recheck')){$lines.Add($l)}
 if($Cb1Master){
    $lines.Add("cb1_master=$(hash "$q/master/p1-master.dll")")
    $lines.Add("cb1_placebo=$(hash "$r/qa/libplacebo-tvled-candidate.dll")")
 }
 $files=@(Get-ChildItem -LiteralPath $build -Recurse -File |Where-Object Extension -in '.dll','.exe','.so'|Sort-Object -Property FullName)
 if($files.Count -lt 5 -or $files.Count -gt 512){throw 'Unexpected Windows code inventory'}
 foreach($f in $files){$rel=[IO.Path]::GetRelativePath($build,$f.FullName).Replace('\','/')
  if($rel -notmatch '^[a-zA-Z0-9+._ /-]+$' -or $rel.Contains('..') -or ($f.Attributes -band [IO.FileAttributes]::ReparsePoint)){throw 'Unsupported code filename/reparse point'}
  $lines.Add("$(hash $f.FullName) $rel")
 }
 [byte[]]$raw=$utf.GetBytes(($lines -join [char]10)+[char]10)
 [byte[]]$signature=$key.SignData($raw,[Security.Cryptography.HashAlgorithmName]::SHA256,[Security.Cryptography.DSASignatureFormat]::IeeeP1363FixedFieldConcatenation)
 if($signature.Count -ne 64){throw 'Invalid release signature'}
 # Staging has no public physical authority. Verify every signed installed file
 # before consuming the two final CREATE_NEW names. Do not overwrite final code.
 [IO.File]::WriteAllBytes("$q/p1-release-staging.manifest",$raw)
 [IO.File]::WriteAllBytes("$q/p1-release-staging.sig",$signature)
 & $cand --p1-release-staging-verify
 if($LASTEXITCODE){throw 'Independent staging verification rejected; no final cohort published.'}
 # Existing names were refused above; CREATE_NEW prevents concurrent replacement.
 foreach($record in @(@("$q/p1-release-cohort.manifest",$raw),@("$q/p1-release-cohort.sig",$signature))){
  $f=[IO.File]::Open($record[0],[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::Read);try{$f.Write($record[1],0,$record[1].Length);$f.Flush($true)}finally{$f.Dispose()}
 }
 & $cand --p1-release-verify
 if($LASTEXITCODE){throw 'Final independent native cohort verification rejected: do not launch'}
 "signed_cohort=$cohort candidate_sha256=$chs code_files=$($files.Count) app=$appExe physical=false"
}finally{
 if($key){$key.Dispose()}
 foreach($n in $names){[Environment]::SetEnvironmentVariable($n,$before[$n],'Process')}
 if($mine){$mutex.ReleaseMutex()};$mutex.Dispose()
}
