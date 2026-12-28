# SPDX-License-Identifier: GPL-2.0-or-later
param([switch]$WithPinnedReleaseKey,[switch]$MediaAudit,[switch]$Cb1Master=(!$MediaAudit))
$ErrorActionPreference='Stop'
if ($WithPinnedReleaseKey -and $MediaAudit) { throw 'Audit cannot publish' }; $outName=if($MediaAudit){'yu-tvled-p1-media-audit.exe'}else{'yu-tvled-p1-trial.exe'}
$r=(Resolve-Path "$PSScriptRoot/../../../..").Path;$t="$r/mpv-layered-guard/test"
$q=(Resolve-Path "$r/qa/v9-core15").Path
$k=(Resolve-Path "$r/mpv-layered-guard/third_party/kodi-tvled").Path
python -B "$PSScriptRoot/../v9-freeze-reference.py" $k
if($LASTEXITCODE){throw "Vendored Kodi source pin"}
$sdk=(Resolve-Path "$r/qa/win-dv-sony-hdr-sdk").Path
$pf=${env:ProgramFiles(x86)};$i=& "$pf/Microsoft Visual Studio/Installer/vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
$pin=Get-Content -Raw "$PSScriptRoot/stream15-build-lock.json"|ConvertFrom-Json
$kit="$pf/Windows Kits/10";$vc="$i/VC/Tools/MSVC/$($pin.toolchain.msvc)";$v=$pin.toolchain.windowsSdk
# Fail rather than silently link work-in-progress or mismatched pinned objects.
$pre=Get-Content -Raw "$PSScriptRoot/p1-trial-prerequisites.json" | ConvertFrom-Json
if($pre.schema -ne 1 -or $pre.target -ne 'win64-p1-tvled-00800'){throw 'wrong P1 prerequisites schema'}
foreach($inputFile in $pre.inputs.PSObject.Properties){
 if([IO.Path]::GetFileName($inputFile.Name) -ne $inputFile.Name){throw 'non-canonical input path'}
 if((Get-FileHash -LiteralPath (Join-Path $q $inputFile.Name) -Algorithm SHA256).Hash -ne $inputFile.Value){throw "P1 prerequisite mismatch: $($inputFile.Name)"}
}
$masterFlags=@()
if($Cb1Master){
 if($MediaAudit){throw 'Master requires the joint owner'}
 if(!$WithPinnedReleaseKey){$outName='master/yu-tvled-p1-master-audit.exe'}
 & "$t/build-windows-tvled-v8-renderer.ps1" -WorkspaceRoot $r -Gcc C:/msys64/ucrt64/bin/gcc.exe -P1Master -RunContracts
 $masterFlags=@('/DYU_P1_CB1_MASTER=1')
}
$save=$env:Path,$env:LIB,$env:INCLUDE,$env:TEMP,$env:TMP
try{
$env:Path="$vc/bin/Hostx64/x64;$sdk/bin;$r/deps/ucrt64/bin;$env:Path"
$env:LIB="$vc/lib/x64;$kit/Lib/$v/um/x64;$kit/Lib/$v/ucrt/x64"
$env:INCLUDE="$vc/include;$kit/Include/$v/um;$kit/Include/$v/shared;$kit/Include/$v/ucrt;$kit/Include/$v/winrt"
$env:TEMP=$q;$env:TMP=$q;Push-Location $q
try{
& cl /nologo /utf-8 /std:c++20 /EHsc /W4 /WX /O2 /MD "$PSScriptRoot/p1-trial-reply-pump-test.cpp" /Fop1-trial-reply-pump-test.obj /Fep1-trial-reply-pump-test.exe
if($LASTEXITCODE){throw 'UI reply relay contract compile'}
& "$q/p1-trial-reply-pump-test.exe"
if($LASTEXITCODE){throw 'private reply relay tests'}
& cl /nologo /std:c++20 /utf-8 /EHsc /W4 /WX /O2 /MD "$PSScriptRoot/p1-entry-gate-test.cpp" /Fop1-trial-entry-gate-test.obj /Fep1-trial-entry-gate-test.exe
if($LASTEXITCODE){throw 'entry gate compile'}
& "$q/p1-trial-entry-gate-test.exe"
if($LASTEXITCODE){throw 'entry gate checks'}
$releaseCflags=@();if($WithPinnedReleaseKey){if(!(Test-Path -LiteralPath "$q/p1-trial-p256-public.inc")){throw "missing P1 public build anchor"};$releaseCflags=@("/DYU_P1_PINNED_RELEASE=1")}
& cl @masterFlags @releaseCflags /nologo /utf-8 /O2 /MD /Gy /std:c++20 /EHsc /DNOMINMAX /D_WIN32_WINNT=0x0A00 "/I$PSScriptRoot" "/I$t" "/I$q" "/I$sdk/include" "/I$r/deps/ucrt64/include/libbluray" "/I$k/carrier/include" "/I$k/upstream/xbmc/cores/VideoPlayer/VideoRenderers/windows/dolby" "/I$k/upstream/xbmc/rendering/dx" /c /Fop1-trial-cli.obj "$PSScriptRoot/p1-trial-cli.cpp"
if($LASTEXITCODE){throw 'joint C++ compile'}
 $cc=@('/nologo','/utf-8','/std:c++20','/EHsc','/Gy','/MD','/O2','/DNOMINMAX','/DWIN32_LEAN_AND_MEAN','/D_WIN32_WINNT=0x0A00','/DHAVE_NVAPI=1','/DKODI_EXACT_SAMPLE_LIVE=0','/DKODI_TEST_RATE_2997=0','/DKODI_TEST_HDR_WCG_EXPECT=-1','/DYU_V9_STREAM15=1','/DYU_P1_EXPLICIT_TRIAL_CANDIDATE=1',"/I$q","/I$PSScriptRoot","/I$r/mpv-layered-guard/test","/I$r/qa/win-dv-sony-hdr-sdk/include","/I$r/deps/ucrt64/include/libbluray","/I$r/qa/nvapi-official","/I$k/carrier/include","/I$k/carrier/tests","/I$k/upstream/xbmc/rendering/dx","/I$k/upstream/xbmc/cores/VideoPlayer/VideoRenderers/windows/dolby")
 & cl @masterFlags @cc /c /Fop1-trial-real-owner.obj "$PSScriptRoot/p1-native-observer-bridge.cpp"
 if($LASTEXITCODE){throw 'strict observer+actual owner integration failed compilation'}
 & lib.exe /nologo /machine:x64 "/def:$PSScriptRoot/p1-shadow-audio.def" /out:p1-trial-audio.lib
if($LASTEXITCODE){throw 'unique name import library'}
& link.exe /nologo /OPT:REF /Brepro /DELAYLOAD:libbluray-4.dll /DELAYLOAD:avcodec-63.dll /DELAYLOAD:avformat-63.dll /DELAYLOAD:avutil-61.dll /DELAYLOAD:libmpv-p1-audio.dll "/out:$outName" p1-trial-real-owner.obj p1-video-session.obj p1-trial-cli.obj p1-mpls-timeline.obj p1-mpls-bluray.lib DvGpuCarrier.obj DvRpuTransport.obj DvMappingTables.obj prepared.obj renderer.obj carrier.obj packet.obj avformat-63.lib avcodec-63.lib avutil-61.lib p1-trial-audio.lib d3d11.lib dxgi.lib user32.lib delayimp.lib bcrypt.lib tvled-v8-p6-owner-session.obj advapi32.lib shell32.lib "$r/qa/nvapi-official/amd64/nvapi64.lib" windows-tvled-v9-decode.obj
if($LASTEXITCODE){throw 'joint link'}

}finally{Pop-Location}
}finally{$env:Path,$env:LIB,$env:INCLUDE,$env:TEMP,$env:TMP=$save}
