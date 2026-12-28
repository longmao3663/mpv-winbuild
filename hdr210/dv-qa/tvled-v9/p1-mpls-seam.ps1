# SPDX-License-Identifier: GPL-2.0-or-later
param([Parameter(Mandatory)][string]$Disc,[Parameter(Mandatory)][ValidatePattern('^[0-9]{5}$')][string]$Playlist,[switch]$RepeatFixture)
$ErrorActionPreference='Stop'
$r=(Resolve-Path "$PSScriptRoot/../../../..").Path;$q=(Resolve-Path "$r/qa/v9-core15").Path
$t="$r/mpv-layered-guard/test";$k=(Resolve-Path "$r/../kodi-tvled/Kodi-TVled-YU-reference-source/kodi-tvled-0.1").Path
& "$PSScriptRoot/p1-mpls-test.ps1"
& "$t/windows-tvled-p1-video-build.ps1"
$pf=${env:ProgramFiles(x86)};$vs=& "$pf/Microsoft Visual Studio/Installer/vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
$pin=Get-Content "$PSScriptRoot/stream15-build-lock.json" -Raw|ConvertFrom-Json
$vc="$vs/VC/Tools/MSVC/$($pin.toolchain.msvc)";$sdk="$r/qa/win-dv-sony-hdr-sdk";$kit="$pf/Windows Kits/10";$ver=$pin.toolchain.windowsSdk
$save=$env:Path,$env:LIB,$env:INCLUDE,$env:TEMP,$env:TMP
try{
 $env:Path="$vc/bin/Hostx64/x64;$sdk/bin;$r/deps/ucrt64/bin;$env:Path"
 $env:LIB="$vc/lib/x64;$kit/Lib/$ver/um/x64;$kit/Lib/$ver/ucrt/x64"
 $env:INCLUDE="$vc/include;$kit/Include/$ver/um;$kit/Include/$ver/shared;$kit/Include/$ver/ucrt;$kit/Include/$ver/winrt"
 $env:TEMP=$q;$env:TMP=$q;Push-Location $q
 try{
  & cl /nologo /utf-8 /std:c++20 /EHsc /O2 /MD /Gy /DNOMINMAX /D_WIN32_WINNT=0x0A00 "/I$t" "/I$q" "/I$sdk/include" "/I$k/carrier/include" "/I$k/upstream/xbmc/cores/VideoPlayer/VideoRenderers/windows/dolby" "/I$k/upstream/xbmc/rendering/dx" /c /Fop1-mpls-seam.obj "$PSScriptRoot/p1-mpls-seam.cpp"
  if($LASTEXITCODE){throw 'MPLS seam compile'}
  & link.exe /nologo /OPT:REF /out:p1-mpls-seam.exe p1-mpls-seam.obj p1-mpls-timeline.obj p1-mpls-bluray.lib p1-video-session.obj DvGpuCarrier.obj DvRpuTransport.obj DvMappingTables.obj prepared.obj renderer.obj carrier.obj packet.obj avformat-63.lib avcodec-63.lib avutil-61.lib "$sdk/lib/libmpv.lib" d3d11.lib dxgi.lib
  if($LASTEXITCODE){throw 'MPLS seam link'}
  $mode=if($RepeatFixture){"--offscreen-repeated-main"}else{"--offscreen-mpls-seam"}
  & .\p1-mpls-seam.exe $mode $Disc $Playlist
  if($LASTEXITCODE){throw "MPLS seam rejected $Playlist"}
 }finally{Pop-Location}
}finally{$env:Path,$env:LIB,$env:INCLUDE,$env:TEMP,$env:TMP=$save}
