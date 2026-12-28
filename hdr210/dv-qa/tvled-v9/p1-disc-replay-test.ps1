# SPDX-License-Identifier: GPL-2.0-or-later
# Compile only. Run p1-disc-replay-test.exe <BDMV root> <auto|MPLS ID> <controls|stop|complete>.
# Reuse the same pinned native objects as p1-trial-build without linking its physical owner.
$ErrorActionPreference='Stop'
$r=(Resolve-Path "$PSScriptRoot/../../../..").Path
$q=(Resolve-Path "$r/qa/v9-core15").Path
$dir=(Resolve-Path "$q/master").Path
$pf=[Environment]::GetEnvironmentVariable('ProgramFiles(x86)')
$inst=& "$pf/Microsoft Visual Studio/Installer/vswhere.exe" -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if(!$inst){throw 'Missing MSVC'}
$pin=Get-Content -Raw "$PSScriptRoot/stream15-build-lock.json"|ConvertFrom-Json
$kit="$pf/Windows Kits/10";$vc="$inst/VC/Tools/MSVC/$($pin.toolchain.msvc)";$ver=$pin.toolchain.windowsSdk
$pre=Get-Content -Raw "$PSScriptRoot/p1-trial-prerequisites.json"|ConvertFrom-Json
foreach($item in $pre.inputs.PSObject.Properties){
    if((Get-FileHash -LiteralPath "$q/$($item.Name)").Hash -ne $item.Value){throw "Unexpected build input $($item.Name)"}
}
$save=$env:PATH,$env:LIB,$env:INCLUDE,$env:TEMP,$env:TMP
Push-Location $dir
try {
    $env:PATH="$vc/bin/Hostx64/x64;$env:PATH"
    $env:LIB="$q;$vc/lib/x64;$kit/Lib/$ver/um/x64;$kit/Lib/$ver/ucrt/x64"
    $env:INCLUDE="$vc/include;$kit/Include/$ver/um;$kit/Include/$ver/shared;$kit/Include/$ver/ucrt;$kit/Include/$ver/winrt"
    $env:TEMP=$dir;$env:TMP=$dir
    $cc=@('/nologo','/utf-8','/O2','/MD','/Gy','/std:c++20','/EHsc','/DNOMINMAX',
        '/D_WIN32_WINNT=0x0A00','/DYU_P1_CB1_MASTER=1',"/I$PSScriptRoot","/I$q",
        "/I$r/mpv-layered-guard/test","/I$r/qa/win-dv-sony-hdr-sdk/include","/I$r/deps/ucrt64/include/libbluray")
    & cl.exe @cc /c /Fop1-disc-replay-test.obj "$PSScriptRoot/p1-disc-replay-test.cpp"
    if($LASTEXITCODE){throw 'Disc replay compile failed'}
    & link.exe /nologo /OPT:REF /Brepro /DELAYLOAD:libbluray-4.dll /DELAYLOAD:avcodec-63.dll /DELAYLOAD:avformat-63.dll /DELAYLOAD:avutil-61.dll /DELAYLOAD:libmpv-p1-audio.dll /out:p1-disc-replay-test.exe p1-disc-replay-test.obj "$q/p1-video-session.obj" "$q/p1-mpls-timeline.obj" p1-mpls-bluray.lib avformat-63.lib avcodec-63.lib avutil-61.lib p1-trial-audio.lib d3d11.lib dxgi.lib delayimp.lib bcrypt.lib
    if($LASTEXITCODE){throw 'Disc replay link failed'}
} finally {
    $env:PATH,$env:LIB,$env:INCLUDE,$env:TEMP,$env:TMP=$save
    Pop-Location
}
