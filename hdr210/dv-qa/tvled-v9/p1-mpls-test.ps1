# SPDX-License-Identifier: GPL-2.0-or-later
# Offscreen MPLS metadata tests, no player/HDMI setters/decoder/audio output.
param([string]$Disc,[string[]]$Playlist=@('00800','01675','01627'))
$ErrorActionPreference='Stop'
$r=(Resolve-Path "$PSScriptRoot/../../../..").Path
$q=(Resolve-Path "$r/qa/v9-core15").Path
$pf=${env:ProgramFiles(x86)};$vs=& "$pf/Microsoft Visual Studio/Installer/vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
$pin=Get-Content "$PSScriptRoot/stream15-build-lock.json" -Raw|ConvertFrom-Json
$vc="$vs/VC/Tools/MSVC/$($pin.toolchain.msvc)";$sdk="$r/qa/win-dv-sony-hdr-sdk";$kit="$pf/Windows Kits/10";$ver=$pin.toolchain.windowsSdk
$save=$env:Path,$env:LIB,$env:INCLUDE,$env:TEMP,$env:TMP
try {
 $env:Path="$vc/bin/Hostx64/x64;$sdk/bin;$r/deps/ucrt64/bin;$env:Path"
 $env:LIB="$vc/lib/x64;$kit/Lib/$ver/um/x64;$kit/Lib/$ver/ucrt/x64"
 $env:INCLUDE="$vc/include;$kit/Include/$ver/um;$kit/Include/$ver/shared;$kit/Include/$ver/ucrt;$kit/Include/$ver/winrt"
 $env:TEMP=$q;$env:TMP=$q;Push-Location $q
 try{
  $argsCC=@('/nologo','/utf-8','/std:c++20','/MD','/O2','/EHsc',"/I$q","/I$r/deps/ucrt64/include/libbluray")
  & cl @argsCC /c /Fop1-mpls-timeline.obj "$PSScriptRoot/p1-mpls-timeline.cpp";if($LASTEXITCODE){throw 'MPLS resolver compile'}
  & cl @argsCC /c /Fop1-mpls-test.obj "$PSScriptRoot/p1-mpls-test.cpp";if($LASTEXITCODE){throw 'MPLS test compile'}
  @('LIBRARY libbluray-4.dll','EXPORTS','bd_close','bd_open','bd_get_disc_info','bd_get_playlist_info','bd_free_title_info')|Set-Content p1-mpls-bluray.def -Encoding ASCII
  & lib.exe /nologo /machine:x64 /def:p1-mpls-bluray.def /out:p1-mpls-bluray.lib;if($LASTEXITCODE){throw 'MPLS import lib'}
  & link.exe /nologo /out:p1-mpls-test.exe p1-mpls-test.obj p1-mpls-timeline.obj p1-mpls-bluray.lib avformat-63.lib avutil-61.lib
  if($LASTEXITCODE){throw 'MPLS link'}
  & .\p1-mpls-test.exe;if($LASTEXITCODE){throw 'MPLS synthetic tests'}
  if($Disc){foreach($id in $Playlist){& .\p1-mpls-test.exe $Disc $id;if($LASTEXITCODE){throw "MPLS real $id"}}}
 }finally{Pop-Location}
}finally{$env:Path,$env:LIB,$env:INCLUDE,$env:TEMP,$env:TMP=$save}
