# SPDX-License-Identifier: GPL-2.0-or-later
$ErrorActionPreference='Stop'
$r=(Resolve-Path "$PSScriptRoot/../../../..").Path
$q=(Resolve-Path "$r/qa/v9-core15").Path
$k=(Resolve-Path "$r/../kodi-tvled/Kodi-TVled-YU-reference-source/kodi-tvled-0.1").Path
$pf=${env:ProgramFiles(x86)};$i=& "$pf/Microsoft Visual Studio/Installer/vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
$pin=Get-Content -Raw "$PSScriptRoot/stream15-build-lock.json"|ConvertFrom-Json
$kit="$pf/Windows Kits/10";$vc="$i/VC/Tools/MSVC/$($pin.toolchain.msvc)";$v=$pin.toolchain.windowsSdk
$python=(Get-Command python -ErrorAction Stop).Source
$save=$env:Path,$env:LIB,$env:INCLUDE,$env:TEMP,$env:TMP
try{
$env:Path="$vc/bin/Hostx64/x64;$r/qa/win-dv-sony-hdr-sdk/bin;$r/deps/ucrt64/bin;$env:Path"
$env:LIB="$vc/lib/x64;$kit/Lib/$v/um/x64;$kit/Lib/$v/ucrt/x64"
$env:INCLUDE="$vc/include;$kit/Include/$v/um;$kit/Include/$v/shared;$kit/Include/$v/ucrt;$kit/Include/$v/winrt"
$env:TEMP=$q;$env:TMP=$q;Push-Location $q
try{
 & $python -I -B "$PSScriptRoot/adapt-v9-fixed-drs.py" "$q/realowner-stream-exact.inc" "$q/realowner-stream-fixed-drs.inc"
 if($LASTEXITCODE){throw 'fixed DRS adapter contract'}
 $cc=@('/nologo','/utf-8','/std:c++20','/EHsc','/Gy','/MD','/O2','/DNOMINMAX','/DWIN32_LEAN_AND_MEAN','/D_WIN32_WINNT=0x0A00','/DHAVE_NVAPI=1','/DKODI_EXACT_SAMPLE_LIVE=0','/DKODI_TEST_RATE_2997=0','/DKODI_TEST_HDR_WCG_EXPECT=0','/DYU_V9_STREAM15=1',"/I$q","/I$PSScriptRoot","/I$r/mpv-layered-guard/test","/I$r/qa/win-dv-sony-hdr-sdk/include","/I$r/qa/nvapi-official","/I$k/carrier/include","/I$k/carrier/tests","/I$k/upstream/xbmc/rendering/dx","/I$k/upstream/xbmc/cores/VideoPlayer/VideoRenderers/windows/dolby")
 & cl @cc /c /Fop1-joint-realhost-audit.obj "$PSScriptRoot/p1-joint-realhost-audit.cpp"
 if($LASTEXITCODE){throw 'P1 + original Kodi realOwner compile'}
 & link.exe /nologo /MACHINE:X64 /SUBSYSTEM:CONSOLE /OPT:NOREF /Brepro /DELAYLOAD:avutil-61.dll /DELAYLOAD:avformat-63.dll /DELAYLOAD:avcodec-63.dll /DELAYLOAD:libmpv-2.dll /out:yu-tvled-p1-candidate.exe delayimp.lib p1-joint-realhost-audit.obj tvled-v8-p6-owner-session.obj DvGpuCarrier.obj DvRpuTransport.obj DvMappingTables.obj prepared.obj renderer.obj carrier.obj packet.obj windows-tvled-v9-decode.obj p1-video-session.obj avformat-63.lib avcodec-63.lib avutil-61.lib "$r/qa/win-dv-sony-hdr-sdk/lib/libmpv.lib" "$r/qa/nvapi-official/amd64/nvapi64.lib" d3d11.lib dxgi.lib user32.lib shell32.lib bcrypt.lib advapi32.lib
 if($LASTEXITCODE){throw 'original Kodi P1 audit link'}
 & "$q/yu-tvled-p1-candidate.exe" --p1-owner-contract-status
 if($LASTEXITCODE){throw 'audit status'}
 & "$q/yu-tvled-p1-candidate.exe" --p1-describe-json
 if($LASTEXITCODE){throw 'descriptor'}
 & "$q/yu-tvled-p1-candidate.exe" --p1-play-optical
 if($LASTEXITCODE -ne 64){throw 'physical admission should be impossible'}
}finally{Pop-Location}
}finally{$env:Path,$env:LIB,$env:INCLUDE,$env:TEMP,$env:TMP=$save}
