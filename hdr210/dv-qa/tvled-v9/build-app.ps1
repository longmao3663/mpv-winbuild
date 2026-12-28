# Windows PowerShell 5.1 / pwsh compatible compile-only application build.
[CmdletBinding()]
param([string]$Root='D:\tvled-workspace\br_dev_dv',[string]$GuardSha256='',[switch]$SkipTests,[switch]$FilmTest)
$ErrorActionPreference='Stop'
$root=(Resolve-Path -LiteralPath $Root).ProviderPath
$app=Join-Path $root 'FlyNarwhal-dvinfo';$qa=Join-Path $root 'qa';$cache=Join-Path $root 'dual-hwdec-qa'
. (Join-Path $PSScriptRoot 'Invoke-V8NativeLogged.ps1')
$engineArchive=Join-Path $cache 'mpv-dv-v8-cb1hdr10-a3537c1-sdk-x64.7z'
$engineLock=Join-Path $cache 'windows-engine-v8-cb1hdr10-a3537c1.lock.json'
$archiveSHA='817b995d83dfee0ad888406e3d5ef2deaf2a523c8dab6726f339849686e512ca'
$lockSHA='f8b700334046e92fd268ec1d457dfb9db6ffd86b074deba92212456558601ed9'
$dllSHA='7d344c460a1a240de73fa612c21ad38336862d4e32e8cbf9a8b3181339770c7e'
if((Get-FileHash -LiteralPath $engineArchive).Hash -ne $archiveSHA){throw 'Archive hash mismatch'}
if((Get-FileHash -LiteralPath $engineLock).Hash -ne $lockSHA){throw 'SDK lock hash mismatch'}
if($GuardSha256 -and $GuardSha256 -notmatch '^[0-9a-fA-F]{64}$'){throw 'Invalid guard SHA'}
$pin=Join-Path $app 'third_party/hdr210_patches/windows-sdk-archive.sha256'
$lock=Join-Path $app 'third_party/hdr210_patches/windows-engine.lock.json'
$safe=$app.Replace('\','/')
$base=& git -c "safe.directory=$safe" -C $app rev-parse HEAD
if($LASTEXITCODE -or !$base){throw 'Cannot identify worktree'}
$top=& git -c "safe.directory=$safe" -C $app rev-parse --show-toplevel
if($LASTEXITCODE -or $top.Replace('/','\') -ne $app){throw 'Unexpected worktree'}
# This script does not write either repository pin, even temporarily.
$pinBefore=(Get-FileHash -LiteralPath $pin).Hash
$lockBefore=(Get-FileHash -LiteralPath $lock).Hash
$ctxNames=@('FLYNARWHAL_LOCAL_LIBMPV_ARCHIVE','FLYNARWHAL_LOCAL_LIBMPV_SDK','FLYNARWHAL_V8_COMPILE_ONLY_LOCK')
$prior=@{};foreach($n in $ctxNames){$prior[$n]=[Environment]::GetEnvironmentVariable($n,'Process')}
$stamp=Get-Date -Format 'yyyyMMdd-HHmmss';$log=Join-Path $qa "v9-cb1hdr10-app-build-${stamp}.log";$receipt=Join-Path $qa "v9-cb1hdr10-app-build-${stamp}-receipt.json"
if((Test-Path -LiteralPath $log) -or (Test-Path -LiteralPath $receipt)){throw 'Output already exists'}
$flags=@('YU_WINDOWS_CB1_D3D11=true','YU_WINDOWS_CB1_HDR10=true',
 'YU_WINDOWS_DV_DUAL_LAYER_DECODE=true','YU_WINDOWS_DV_DUAL_LAYER_NATIVE_DECODE=true',
 'YU_WINDOWS_DV_DUAL_LAYER_NATIVE_CB1_SDR=true','YU_WINDOWS_DV_DUAL_LAYER_COPYBACK_CB1_SDR=true',
 'YU_WINDOWS_DV_DUAL_LAYER_NATIVE_CB1_HDR10=true','YU_WINDOWS_DV_DUAL_LAYER_COPYBACK_CB1_HDR10=true',
 'YU_WINDOWS_TVLED_V8_FILM_EXPERIMENT=false','YU_WINDOWS_TVLED_V8_UI_PREVIEW=true')
if($GuardSha256){$flags+="YU_WINDOWS_TVLED_V8_GUARD_SHA256=$($GuardSha256.ToLowerInvariant())"}
$corePin=(Get-FileHash -LiteralPath (Join-Path $qa 'yu-tvled-v9.exe')).Hash.ToLowerInvariant()
if ($corePin -ne '1440395356d3fddb3468c9bb37e7af78eab757f8266dfd710c8f15d5de0b13d8'){throw 'Native V9 status artifact mismatch'}
$flags+="YU_WINDOWS_TVLED_V9_STATUS_SHA256=$corePin"
$filmPin=''
$filmReportHash=''
$patternPin=''
if($FilmTest){
    if($SkipTests){throw 'Film-test application must execute regression tests'}
    $sourceRoot=(Resolve-Path -LiteralPath "$PSScriptRoot/../../../..").ProviderPath
    if($sourceRoot -ne 'D:\tvled-workspace\br_dev_dv'){throw 'Unsupported local film test root'}
    $appFilmLock=Get-Content -LiteralPath (Join-Path $PSScriptRoot 'app-film-build-lock.json') -Raw|ConvertFrom-Json
    if($appFilmLock.app_commit -ne $base){throw 'Film-test app commit mismatch'}
    foreach($item in $appFilmLock.app_inputs.PSObject.Properties){
        $f=Join-Path $app $item.Name
        if((Get-FileHash -LiteralPath $f).Hash.ToLowerInvariant() -ne $item.Value){throw "Film-test app source mismatch: $($item.Name)"}
    }
    $native=Join-Path $sourceRoot 'qa/v9-core15/yu-tvled-v9-hdr42212-p7-stream15-once.exe'
    $nativeReport=Join-Path $sourceRoot 'qa/v9-core15/stream15-preflight-verification.json'
    $filmPin='2bfd4545d109b3d253353f2bf5cf41d8106e11425ebf10b6e98147f800269537'
    $filmReportHash='76b75fa0a1f2f042bddcfed3a21a92e476253a4695cab97e10123f7c37338cee'
    if((Get-FileHash -LiteralPath $native).Hash -ne $filmPin -or (Get-FileHash -LiteralPath $nativeReport).Hash -ne $filmReportHash){throw 'Film-test native pin/evidence mismatch'}
    $nr=Get-Content -LiteralPath $nativeReport -Raw|ConvertFrom-Json
    if($nr.sha256 -ne $filmPin -or $nr.physical_attempts -ne 0){throw 'Unexpected native offline evidence'}
    $patternPin='5ecc72a70a14af909e038b7c853ac02942237aebd2c4a66df2ebb96ea9e6e266'
    $pattern=Join-Path $sourceRoot 'qa/v9-pattern/KodiTvled-WCG-HDR42212-Off.exe'
    if($appFilmLock.pattern_sha256 -ne $patternPin -or (Get-FileHash -LiteralPath $pattern).Hash -ne $patternPin){throw 'Original pattern hash mismatch'}
    $flags+=@('YU_WINDOWS_TVLED_V9_FILM_TEST=true',"YU_WINDOWS_TVLED_V9_FILM_SHA256=$filmPin","YU_WINDOWS_TVLED_V9_PATTERN_SHA256=$patternPin")
}else{
    $flags+='YU_WINDOWS_TVLED_V9_FILM_TEST=false'
}
$defs=@($flags|ForEach-Object{"--dart-define=$_"})
$sourceNames=@('lib/services/player/windows_tvled_v9.dart','lib/ui/features/local_media/dolby_vision_local_route.dart','lib/services/player/dolby_vision_info.dart','lib/ui/features/player/widgets/dolby_vision_policy_panel.dart','lib/ui/features/player/widgets/tvled_status.dart','test/services/player/windows_tvled_v9_test.dart','test/ui/local_media/local_sources_test.dart','test/ui/cinema_settings_test.dart','test/services/player/dolby_vision_info_test.dart','lib/services/player/windows_tvled_film_experiment.dart','lib/ui/features/local_media/local_media_screen.dart','lib/ui/features/startup/cinema_settings.dart','test/services/player/windows_tvled_film_experiment_test.dart','test/ui/display_output_capabilities_test.dart','windows/cmake/full_libmpv.cmake','scripts/release/manual_portable.py')
$sourceNames+=@('lib/services/player/windows_tvled_v9_stream.dart','lib/ui/navigation/app_router.dart','test/ui/local_media/tvled_v9_stream_test.dart')
$sourceHashes=@{};foreach($f in $sourceNames){$sourceHashes[$f]=(Get-FileHash -LiteralPath (Join-Path $app $f)).Hash.ToLowerInvariant()}
$flutter=(Get-Command flutter.bat -CommandType Application -ErrorAction Stop|Select-Object -First 1).Source
# Prevent two cooperating V8 build scripts from sharing the same Release cache.
$mutex=New-Object System.Threading.Mutex($false,'Local\YU_V8_COMPILE_WORKTREE')
$held=$false
Push-Location -LiteralPath $app
try {
    try{$held=$mutex.WaitOne(0)}catch [Threading.AbandonedMutexException]{$held=$true}
    if(!$held){throw 'Another V8 compile-only build already owns this worktree'}
    $env:FLYNARWHAL_LOCAL_LIBMPV_ARCHIVE=$engineArchive
    [Environment]::SetEnvironmentVariable('FLYNARWHAL_LOCAL_LIBMPV_SDK',$null,'Process')
    $env:FLYNARWHAL_V8_COMPILE_ONLY_LOCK=$engineLock
    if(!$SkipTests){
        $offlineApp=Join-Path (Resolve-Path -LiteralPath $qa).ProviderPath 'YUPlayer.exe'
        if($offlineApp.Contains('/')){throw 'QA executable path must use native Windows separators'}
        $qaDef="--dart-define=QA_OFFLINE_APP_PATH=$offlineApp"
        $tests=@('test/services/player/windows_tvled_v9_test.dart','test/ui/local_media/local_sources_test.dart','test/ui/cinema_settings_test.dart','test/services/player/dolby_vision_info_test.dart','test/services/player/windows_tvled_film_experiment_test.dart','test/ui/display_output_capabilities_test.dart','test/services/player/dolby_vision_decode_preference_test.dart','test/services/player/windows_cb1_route_test.dart','test/services/player/windows_cb1_active_area_test.dart','test/ui/local_media/tvled_v9_stream_test.dart')
        Invoke-V8NativeLogged -File $flutter -Arguments (@('test','--no-pub')+$defs+@($qaDef)+$tests) -LogPath $log
        # Exercise opt-in separately, retaining UI preview and identical build flags;
        # the film experiment remains false for the release build below.
        $optDefs=@($flags|ForEach-Object{if($_ -eq 'YU_WINDOWS_TVLED_V8_FILM_EXPERIMENT=false'){'YU_WINDOWS_TVLED_V8_FILM_EXPERIMENT=true'}else{$_}}|ForEach-Object{"--dart-define=$_"})
        Invoke-V8NativeLogged -File $flutter -Arguments (@('test','--no-pub')+$optDefs+@($qaDef)+$tests) -LogPath $log
    }
    Invoke-V8NativeLogged -File $flutter -Arguments (@('build','windows','--release','--no-pub')+$defs) -LogPath $log
    $release=Join-Path $app 'build/windows/x64/runner/Release'
    $install=Join-Path $app 'build/windows/x64/install_manifest.txt'
    $sdk=Join-Path $app 'build/windows/x64/full_libmpv/extracted'
    $sdkManifest=Join-Path $sdk 'manifest.json'
    if((Get-FileHash -LiteralPath (Join-Path $release 'libmpv-2.dll')).Hash -ne $dllSHA){throw 'Actual release DLL not exact V8 SDK'}
    # The normal media_kit plugin warning does not mean the pinned private
    # libmpv is missing. Check the installed runtime and plugin explicitly.
    if(!(Test-Path -LiteralPath (Join-Path $release 'media_kit_libs_windows_video_plugin.dll') -PathType Leaf)){throw 'media_kit runtime plugin absent'}
    if((Get-FileHash -LiteralPath $pin).Hash -ne $pinBefore -or (Get-FileHash -LiteralPath $lock).Hash -ne $lockBefore){throw 'Formal SDK pin changed during build: do not publish'}
    $result=[ordered]@{source_base=$base;source_hashes=$sourceHashes;flags=$flags;engine='a3537c1e72323d66cbefe14e8dd4721d2edd209e';sdk_archive_sha256=$archiveSHA;sdk_lock_sha256=$lockSHA;sdk_manifest_sha256=(Get-FileHash -LiteralPath $sdkManifest).Hash.ToLowerInvariant();install_manifest_sha256=(Get-FileHash -LiteralPath $install).Hash.ToLowerInvariant();release=$release;libmpv_sha256=$dllSHA;aot_sha256=(Get-FileHash -LiteralPath (Join-Path $release 'data/app.so')).Hash.ToLowerInvariant();launcher_sha256=(Get-FileHash -LiteralPath (Join-Path $release 'YUPlayer.exe')).Hash.ToLowerInvariant();physical_output_enabled=$false;film_test_candidate=[bool]$FilmTest;film_sha256=$filmPin;film_report_sha256=$filmReportHash;pattern_test_sha256=$patternPin;tvled_ui_preview_enabled=$true;test_targets=$tests;tests_skipped=[bool]$SkipTests;log=$log}
    [IO.File]::WriteAllText($receipt,($result|ConvertTo-Json -Depth 4),[Text.UTF8Encoding]::new($false))
    Write-Output $receipt
} finally {
    foreach($n in $ctxNames){[Environment]::SetEnvironmentVariable($n,$prior[$n],'Process')}
    Pop-Location
    if($held){$mutex.ReleaseMutex()};$mutex.Dispose()
}
