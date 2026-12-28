# SPDX-License-Identifier: GPL-2.0-or-later
param([string]$Movie,[ValidateSet("seek","paused-seek","eof","reject-live")][string]$Scenario="seek")
$ErrorActionPreference='Stop'
$r=(Resolve-Path "$PSScriptRoot/../../../..").Path;$t="$r/mpv-layered-guard/test"
$q=(Resolve-Path "$r/qa/v9-core15").Path
$k=(Resolve-Path "$r/../kodi-tvled/Kodi-TVled-YU-reference-source/kodi-tvled-0.1").Path
$sdk=(Resolve-Path "$r/qa/win-dv-sony-hdr-sdk").Path
$pf=${env:ProgramFiles(x86)};$i=& "$pf/Microsoft Visual Studio/Installer/vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
$pin=Get-Content -Raw "$PSScriptRoot/stream15-build-lock.json"|ConvertFrom-Json
$kit="$pf/Windows Kits/10";$vc="$i/VC/Tools/MSVC/$($pin.toolchain.msvc)";$v=$pin.toolchain.windowsSdk
# C ABI and immutable shader/metadata objects from offline video target.
& "$t/windows-tvled-p1-video-build.ps1"
& "$PSScriptRoot/p1-mpls-test.ps1"
$save=$env:Path,$env:LIB,$env:INCLUDE,$env:TEMP,$env:TMP
try{
$env:Path="$vc/bin/Hostx64/x64;$sdk/bin;$r/deps/ucrt64/bin;$env:Path"
$env:LIB="$vc/lib/x64;$kit/Lib/$v/um/x64;$kit/Lib/$v/ucrt/x64"
$env:INCLUDE="$vc/include;$kit/Include/$v/um;$kit/Include/$v/shared;$kit/Include/$v/ucrt;$kit/Include/$v/winrt"
$env:TEMP=$q;$env:TMP=$q;Push-Location $q
try{
& cl /nologo /utf-8 /O2 /MD /Gy /std:c++20 /EHsc /DNOMINMAX /D_WIN32_WINNT=0x0A00 "/I$PSScriptRoot" "/I$t" "/I$q" "/I$sdk/include" "/I$k/carrier/include" "/I$k/upstream/xbmc/cores/VideoPlayer/VideoRenderers/windows/dolby" "/I$k/upstream/xbmc/rendering/dx" /c /Fop1-joint-offscreen.obj "$PSScriptRoot/p1-joint-offscreen.cpp"
if($LASTEXITCODE){throw 'joint C++ compile'}
& link.exe /nologo /OPT:REF /out:p1-joint-offscreen.exe p1-video-session.obj p1-joint-offscreen.obj p1-mpls-timeline.obj p1-mpls-bluray.lib DvGpuCarrier.obj DvRpuTransport.obj DvMappingTables.obj prepared.obj renderer.obj carrier.obj packet.obj avformat-63.lib avcodec-63.lib avutil-61.lib "$sdk/lib/libmpv.lib" d3d11.lib dxgi.lib user32.lib
if($LASTEXITCODE){throw 'joint link'}
if($Movie){& "$q/p1-joint-offscreen.exe" --joint-offscreen $Movie $Scenario;if($LASTEXITCODE){throw "joint runtime $LASTEXITCODE"}}
}finally{Pop-Location}
}finally{$env:Path,$env:LIB,$env:INCLUDE,$env:TEMP,$env:TMP=$save}
