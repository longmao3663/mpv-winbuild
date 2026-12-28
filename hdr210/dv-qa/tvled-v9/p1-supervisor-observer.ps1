# SPDX-License-Identifier: GPL-2.0-or-later
# Build a separate disarmed integration audit using the existing, pinned stream15 build.
# Leaves the accepted EXEs, includes, graphics settings and journals untouched.
param()
$ErrorActionPreference='Stop'
$r=(Resolve-Path "$PSScriptRoot/../../../..").Path
$q=(Resolve-Path "$r/qa/v9-core15").Path
$k=(Resolve-Path 'D:/tvled-workspace/kodi-tvled/Kodi-TVled-YU-reference-source/kodi-tvled-0.1').Path
$src="$k/upstream"; $dolby="$src/xbmc/cores/VideoPlayer/VideoRenderers/windows/dolby"
$pf=[Environment]::GetEnvironmentVariable('ProgramFiles(x86)')
$vswhere=Join-Path $pf 'Microsoft Visual Studio/Installer/vswhere.exe'
$inst=& $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if(!$inst){throw 'VS C++ missing'}
$vc=(Resolve-Path "$inst/VC/Tools/MSVC/14.44.35207").Path
$kit=Join-Path $pf 'Windows Kits/10'; $ver='10.0.26100.0'
$old=$env:PATH,$env:INCLUDE,$env:LIB,$env:TEMP,$env:TMP
Push-Location -LiteralPath $q
try {
    $env:PATH="$vc/bin/Hostx64/x64;$kit/bin/$ver/x64;"+$env:PATH
    $env:INCLUDE="$vc/include;$kit/Include/$ver/ucrt;$kit/Include/$ver/um;$kit/Include/$ver/shared;$kit/Include/$ver/winrt"
    $env:LIB="$vc/lib/x64;$kit/Lib/$ver/um/x64;$kit/Lib/$ver/ucrt/x64"
    $env:TEMP=$q;$env:TMP=$q
    python -I -B "$PSScriptRoot/adapt-v9-fixed-drs.py" "$q/realowner-stream-exact.inc" "$q/realowner-stream-fixed-drs.inc"
    if($LASTEXITCODE){throw 'Pinned source verification failed'}
    $cc=@('/nologo','/utf-8','/O2','/Gy','/MD','/std:c++20','/EHsc','/D_WIN32_WINNT=0x0A00','/DNOMINMAX','/DWIN32_LEAN_AND_MEAN','/DHAVE_NVAPI=1','/DKODI_EXACT_SAMPLE_LIVE=0','/DKODI_TEST_RATE_2997=0','/DKODI_TEST_HDR_WCG_EXPECT=0','/DYU_V9_STREAM15=1',"/I$q","/I$PSScriptRoot","/I$r/CB1/src","/I$r/mpv-layered-guard/test","/I$r/qa/nvapi-official","/I$src/xbmc/rendering/dx","/I$dolby","/I$k/carrier/include","/I$k/carrier/tests")
    cl.exe @cc /c "/Fo:$q/p1-supervisor-observer.obj" "$PSScriptRoot/p1-supervisor-observer.cpp"
    if($LASTEXITCODE){throw 'DRS full owner compile failed'}
    link.exe /nologo /MACHINE:X64 /SUBSYSTEM:CONSOLE /OPT:REF /OUT:p1-supervisor-observer.exe /DELAYLOAD:avutil-61.dll /DELAYLOAD:avcodec-63.dll /DELAYLOAD:avformat-63.dll p1-supervisor-observer.obj tvled-v8-p6-owner-session.obj DvGpuCarrier.obj DvRpuTransport.obj DvMappingTables.obj prepared.obj renderer.obj carrier.obj packet.obj windows-tvled-v9-decode.obj "$r/qa/nvapi-official/amd64/nvapi64.lib" delayimp.lib d3d11.lib dxgi.lib user32.lib shell32.lib bcrypt.lib advapi32.lib avformat-63.lib avcodec-63.lib avutil-61.lib
    if($LASTEXITCODE){throw 'DRS test link failed'}
    & "$q/p1-supervisor-observer.exe" --self-test
    if($LASTEXITCODE){throw 'DRS offline tests failed'}
    & "$q/p1-supervisor-observer.exe" --one-shot-profile
    if($LASTEXITCODE -ne 64){throw 'Audit dispatcher is not disarmed'}
    Write-Output 'PASS: physical dispatch rejected before driver access.'
} finally { $env:PATH,$env:INCLUDE,$env:LIB,$env:TEMP,$env:TMP=$old; Pop-Location }
