# SPDX-License-Identifier: GPL-2.0-or-later
$ErrorActionPreference='Stop'
$r=(Resolve-Path "$PSScriptRoot/../../../..").Path;$t="$r/mpv-layered-guard/test"
$q=(Resolve-Path "$r/qa/v9-core15").Path
$k=(Resolve-Path "$r/../kodi-tvled/Kodi-TVled-YU-reference-source/kodi-tvled-0.1").Path
$sdk=(Resolve-Path "$r/qa/win-dv-sony-hdr-sdk").Path
$pf=${env:ProgramFiles(x86)};$i=& "$pf/Microsoft Visual Studio/Installer/vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
$pin=Get-Content -Raw "$PSScriptRoot/stream15-build-lock.json"|ConvertFrom-Json
$kit="$pf/Windows Kits/10";$vc="$i/VC/Tools/MSVC/$($pin.toolchain.msvc)";$v=$pin.toolchain.windowsSdk
# C ABI and immutable shader/metadata objects from offline video target.
$save=$env:Path,$env:LIB,$env:INCLUDE,$env:TEMP,$env:TMP
try{
$env:Path="$vc/bin/Hostx64/x64;$sdk/bin;$r/deps/ucrt64/bin;$env:Path"
$env:LIB="$vc/lib/x64;$kit/Lib/$v/um/x64;$kit/Lib/$v/ucrt/x64"
$env:INCLUDE="$vc/include;$kit/Include/$v/um;$kit/Include/$v/shared;$kit/Include/$v/ucrt;$kit/Include/$v/winrt"
$env:TEMP=$q;$env:TMP=$q;Push-Location $q
try{
& cl /nologo /utf-8 /O2 /MD /Gy /std:c++20 /EHsc /DNOMINMAX /D_WIN32_WINNT=0x0A00 "/I$PSScriptRoot" "/I$t" "/I$q" "/I$sdk/include" "/I$k/carrier/include" "/I$k/upstream/xbmc/cores/VideoPlayer/VideoRenderers/windows/dolby" "/I$k/upstream/xbmc/rendering/dx" /c /Fop1-shadow-native-optical.obj "$PSScriptRoot/p1-shadow-native-optical.cpp"
if($LASTEXITCODE){throw 'joint C++ compile'}
 $cc=@('/nologo','/utf-8','/std:c++20','/EHsc','/Gy','/MD','/O2','/DNOMINMAX','/DWIN32_LEAN_AND_MEAN','/D_WIN32_WINNT=0x0A00','/DHAVE_NVAPI=1','/DKODI_EXACT_SAMPLE_LIVE=0','/DKODI_TEST_RATE_2997=0','/DKODI_TEST_HDR_WCG_EXPECT=0','/DYU_V9_STREAM15=1',"/I$q","/I$PSScriptRoot","/I$r/mpv-layered-guard/test","/I$r/qa/win-dv-sony-hdr-sdk/include","/I$r/qa/nvapi-official","/I$k/carrier/include","/I$k/carrier/tests","/I$k/upstream/xbmc/rendering/dx","/I$k/upstream/xbmc/cores/VideoPlayer/VideoRenderers/windows/dolby")
 & cl @cc /c /Fop1-native-observer-bridge.obj "$PSScriptRoot/p1-native-observer-bridge.cpp"
 if($LASTEXITCODE){throw 'strict observer+actual owner integration failed compilation'}
 & lib.exe /nologo /machine:x64 "/def:$PSScriptRoot/p1-shadow-audio.def" /out:p1-shadow-audio.lib
if($LASTEXITCODE){throw 'unique name import library'}
& link.exe /nologo /OPT:REF /Brepro /DELAYLOAD:libbluray-4.dll /DELAYLOAD:avcodec-63.dll /DELAYLOAD:avformat-63.dll /DELAYLOAD:avutil-61.dll /DELAYLOAD:libmpv-p1-audio.dll /out:p1-shadow-native-optical.exe p1-native-observer-bridge.obj p1-video-session.obj p1-shadow-native-optical.obj p1-mpls-timeline.obj p1-mpls-bluray.lib DvGpuCarrier.obj DvRpuTransport.obj DvMappingTables.obj prepared.obj renderer.obj carrier.obj packet.obj avformat-63.lib avcodec-63.lib avutil-61.lib p1-shadow-audio.lib d3d11.lib dxgi.lib user32.lib delayimp.lib bcrypt.lib tvled-v8-p6-owner-session.obj advapi32.lib shell32.lib "$r/qa/nvapi-official/amd64/nvapi64.lib" windows-tvled-v9-decode.obj
if($LASTEXITCODE){throw 'joint link'}

}finally{Pop-Location}
}finally{$env:Path,$env:LIB,$env:INCLUDE,$env:TEMP,$env:TMP=$save}




