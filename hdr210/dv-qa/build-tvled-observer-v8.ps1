# Build only. Run --observe separately for a single read-only snapshot.
param([Parameter(Mandatory)][string]$NvApiSdk,[Parameter(Mandatory)][string]$OutputDir)
$ErrorActionPreference='Stop'
$sdk=(Resolve-Path -LiteralPath $NvApiSdk).ProviderPath
$out=(Get-Item -LiteralPath $OutputDir).FullName
if (!(Test-Path -LiteralPath $out -PathType Container)) {throw 'OutputDir must already exist.'}
$nvlib=Join-Path $sdk 'amd64/nvapi64.lib'
if (!(Test-Path -LiteralPath $nvlib -PathType Leaf)) {throw 'Missing NVIDIA SDK amd64/nvapi64.lib'}
$vswhere=Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$inst=& $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if(!$inst){throw 'Missing VS x64 native toolchain.'}
$vc=(Get-ChildItem -Directory "$inst/VC/Tools/MSVC"|Where-Object {$_.Name -as [version]} | Sort-Object { [version]$_.Name } -Descending|Select-Object -First 1).FullName
$kit=Join-Path ${env:ProgramFiles(x86)} 'Windows Kits/10'
$ver=(Get-ChildItem -Directory "$kit/Include"|Where-Object {($_.Name -as [version]) -and ([version]$_.Name -ge [version]'10.0.26100.0')}|Sort-Object { [version]$_.Name } -Descending |Select-Object -First 1).Name
if(!$ver){throw 'Requires Windows SDK >= 10.0.26100.0'}
$oldLib=$env:LIB;$oldInclude=$env:INCLUDE;$oldPath=$env:PATH
try{
    $env:PATH="$vc/bin/Hostx64/x64;"+$oldPath
    $env:INCLUDE="$vc/include;$kit/Include/$ver/ucrt;$kit/Include/$ver/um;$kit/Include/$ver/shared;$kit/Include/$ver/winrt"
    $env:LIB="$vc/lib/x64;$kit/Lib/$ver/um/x64;$kit/Lib/$ver/ucrt/x64"
    & "$vc/bin/Hostx64/x64/cl.exe" /nologo /std:c++17 /EHsc /O2 /W4 /D_WIN32_WINNT=0x0A00 /DNTDDI_VERSION=0x0A00000F "/I$sdk" "/Fo$out/tvled-link-observer-v8.obj" "/Fe$out/tvled-link-observer-v8.exe" "$PSScriptRoot/tvled-link-observer-v8.cpp" /link user32.lib $nvlib
    if($LASTEXITCODE){throw "cl.exe failed: $LASTEXITCODE"}
}finally{$env:LIB=$oldLib;$env:INCLUDE=$oldInclude;$env:PATH=$oldPath}