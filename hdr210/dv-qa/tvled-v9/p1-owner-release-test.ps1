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
 $cc=@('/nologo','/utf-8','/std:c++20','/EHsc','/Gy','/MD','/O2','/DNOMINMAX','/DWIN32_LEAN_AND_MEAN','/D_WIN32_WINNT=0x0A00','/DHAVE_NVAPI=1','/DKODI_EXACT_SAMPLE_LIVE=0','/DKODI_TEST_RATE_2997=0','/DKODI_TEST_HDR_WCG_EXPECT=0','/DYU_V9_STREAM15=1',"/I$q","/I$PSScriptRoot","/I$r/mpv-layered-guard/test","/I$r/qa/win-dv-sony-hdr-sdk/include","/I$r/qa/nvapi-official","/I$k/carrier/include","/I$k/carrier/tests","/I$k/upstream/xbmc/rendering/dx","/I$k/upstream/xbmc/cores/VideoPlayer/VideoRenderers/windows/dolby")
 $generated=Get-FileHash "$q/realowner-stream-fixed-drs.inc"
 if($generated.Hash -ne "120AF8FFA1EF6AF9DDA2A2E1AE4524AD04DD3657058744E41C7F4B207D7D4A19"){throw "reviewed fixed Kodi generated TU changed"}
 & cl @cc /c /Fop1-owner-release-binding.obj "$PSScriptRoot/p1-owner-release-binding.cpp"
 if($LASTEXITCODE){throw 'original Kodi bound owner release compile'}
 & cl /nologo /std:c++20 /EHsc /O2 /W4 /WX /MD "$PSScriptRoot/p1-owner-release-test.cpp" /Fop1-owner-release-test.obj /Fep1-owner-release-test.exe
 if($LASTEXITCODE){throw 'isolated fault injection build'}
 & "$q/p1-owner-release-test.exe"
  if($LASTEXITCODE){throw 'isolated fault injection failed'}
 & cl /nologo /std:c++20 /EHsc /W4 /WX /O2 /MD "$PSScriptRoot/p1-owner-lifetime-test.cpp" /Fop1-owner-lifetime-test.obj /Fep1-owner-lifetime-test.exe
 if($LASTEXITCODE){throw 'native child lifecycle build failed'}
 & "$q/p1-owner-lifetime-test.exe" --offscreen-lifecycle
 if($LASTEXITCODE){throw 'native child lifecycle tests failed'}
 & cl /nologo /std:c++20 /EHsc /W4 /WX /O2 /MD "$PSScriptRoot/p1-entry-gate-test.cpp" /Fop1-entry-gate-test.obj /Fep1-entry-gate-test.exe
 if($LASTEXITCODE){throw 'initial entry gate compile'}
 & "$q/p1-entry-gate-test.exe"
 if($LASTEXITCODE){throw 'initial entry gate mock failed'}
}finally{Pop-Location}
}finally{$env:Path,$env:LIB,$env:INCLUDE,$env:TEMP,$env:TMP=$save}



