# SPDX-License-Identifier: GPL-2.0-or-later
# Build only mock supervisor, in previously approved QA directory.
$ErrorActionPreference='Stop'
$r=(Resolve-Path "$PSScriptRoot/../../../..").Path
$q=(Resolve-Path "$r/qa/v9-core15").Path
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
    cl.exe /nologo /std:c++20 /EHsc /utf-8 /W4 /WX /O2 /MD /D_WIN32_WINNT=0x0A00 "/I$q" "$PSScriptRoot/p1-app-preflight-native.cpp" tvled-v8-p6-owner-session.obj /Fo:p1-app-preflight-native.obj /Fe:p1-app-preflight-native.exe bcrypt.lib ole32.lib uuid.lib propsys.lib
    if($LASTEXITCODE){throw 'P1 supervisor compile failed'}
    & "$q/p1-app-preflight-native.exe" --self-test
    if($LASTEXITCODE){throw 'P1 supervisor mock tests failed'}
    & "$q/p1-app-preflight-native.exe" --one-shot-profile
    if($LASTEXITCODE -ne 64){throw 'P1 supervisor must not dispatch physical commands'}
    Write-Output 'PASS: physical dispatch rejected.'
} finally { $env:PATH,$env:INCLUDE,$env:LIB,$env:TEMP,$env:TMP=$old; Pop-Location }
