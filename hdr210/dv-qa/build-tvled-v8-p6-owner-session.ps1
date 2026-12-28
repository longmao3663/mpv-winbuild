# Build-only Windows QA. No live HDMI source or driver SDK is linked.
param([Parameter(Mandatory)][string]$Output)
$ErrorActionPreference='Stop'
$base=(Resolve-Path (Join-Path $PSScriptRoot '../../..')).Path
$qa=(Resolve-Path -LiteralPath (Join-Path $base 'qa')).Path
$out=[IO.Path]::GetFullPath($Output)
if ([IO.Path]::GetDirectoryName($out) -ne $qa -or
    [IO.Path]::GetFileName($out) -notmatch '^v8-p6-owner-session-[a-zA-Z0-9._-]+\.exe$') {
    throw 'Output must be a new named existing-qa v8-independent-recovery executable'
}
$obj=[IO.Path]::ChangeExtension($out,'.obj')
if((Test-Path -LiteralPath $out) -or (Test-Path -LiteralPath $obj)){throw 'Refusing existing artifact'}
foreach($name in @('CL','_CL_','LINK','_LINK_')){
    if([Environment]::GetEnvironmentVariable($name,'Process')){throw "Unset tool override: $name"}
}
$pf=[Environment]::GetEnvironmentVariable('ProgramFiles(x86)')
$vswhere=Join-Path $pf 'Microsoft Visual Studio/Installer/vswhere.exe'
$inst=& $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if(!$inst){throw 'Missing VS C++ x64'}
$vc=(Get-ChildItem -Directory "$inst/VC/Tools/MSVC" | Where-Object {$_.Name -as [version]} |
    Sort-Object {[version]$_.Name} -Descending | Select-Object -First 1).FullName
$kit=Join-Path $pf 'Windows Kits/10'
$ver=(Get-ChildItem -Directory "$kit/Include" | Where-Object {$_.Name -as [version]} |
    Sort-Object {[version]$_.Name} -Descending | Select-Object -First 1).Name
$savePath=$env:PATH;$saveInclude=$env:INCLUDE;$saveLib=$env:LIB
try {
    $env:PATH="$vc/bin/Hostx64/x64;"+$savePath
    $env:INCLUDE="$vc/include;$kit/Include/$ver/ucrt;$kit/Include/$ver/um;$kit/Include/$ver/shared"
    $env:LIB="$vc/lib/x64;$kit/Lib/$ver/um/x64;$kit/Lib/$ver/ucrt/x64"
    $flags=@('/nologo','/std:c++17','/EHsc','/W4','/WX','/O2','/MT','/utf-8','/D_WIN32_WINNT=0x0A00')
    $testObj=[IO.Path]::ChangeExtension($out,'.test.obj');if(Test-Path $testObj){throw 'existing test object'}
    $cl="$vc/bin/Hostx64/x64/cl.exe";$ld="$vc/bin/Hostx64/x64/link.exe"
    & $cl @flags /c "/Fo$obj" "$PSScriptRoot/tvled-v8-p6-owner-session.cpp"
    if($LASTEXITCODE){throw 'module compile failed'}
    & $cl @flags /c "/Fo$testObj" "$PSScriptRoot/test-tvled-v8-p6-owner-session.cpp"
    if($LASTEXITCODE){throw 'test compile failed'}
    & $ld /nologo /Brepro /MACHINE:X64 /SUBSYSTEM:CONSOLE "/OUT:$out" $obj $testObj bcrypt.lib
    if($LASTEXITCODE){throw "cl/link failed: $LASTEXITCODE"}
    Get-FileHash -LiteralPath $out -Algorithm SHA256
}finally {
    $env:PATH=$savePath;$env:INCLUDE=$saveInclude;$env:LIB=$saveLib
}
