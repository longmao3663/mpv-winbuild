# Build only. P6 source is hard-disabled even in complete linker audit.
param([Parameter(Mandatory)][string]$Output,[Parameter(Mandatory)][string]$NvApiSdk,[switch]$AuditLinkNativeBackend)
$ErrorActionPreference='Stop'
$root=(Resolve-Path (Join-Path $PSScriptRoot '../../..')).Path
$qa=(Resolve-Path -LiteralPath (Join-Path $root 'qa')).Path
$out=[IO.Path]::GetFullPath($Output);$sdk=(Resolve-Path -LiteralPath $NvApiSdk).Path
if([IO.Path]::GetDirectoryName($out) -ne $qa -or [IO.Path]::GetFileName($out) -notmatch '^v8-p6-native-timing-[a-zA-Z0-9._-]+\.exe$'){throw 'Output must be a named existing QA candidate'}
if($AuditLinkNativeBackend -and [IO.Path]::GetFileName($out) -notmatch 'audit-not-run'){throw 'Audit output name must contain audit-not-run'}
if(!$AuditLinkNativeBackend -and [IO.Path]::GetFileName($out) -match 'audit-not-run'){throw 'Audit name reserved'}
$lib=Join-Path $sdk 'amd64/nvapi64.lib'
if(!(Test-Path $lib -PathType Leaf)-or !(Test-Path (Join-Path $sdk 'nvapi.h') -PathType Leaf)){throw 'Missing official NVAPI SDK'}
$obj=[IO.Path]::ChangeExtension($out,'.obj');$map=[IO.Path]::ChangeExtension($out,'.map')
foreach($p in @($out,$obj,$map)){if(Test-Path -LiteralPath $p){throw 'Refusing existing artifact'}}
foreach($n in @('CL','_CL_','LINK','_LINK_')){if([Environment]::GetEnvironmentVariable($n,'Process')){throw "Unset tool override $n"}}
$pf=[Environment]::GetEnvironmentVariable('ProgramFiles(x86)')
$vswhere=Join-Path $pf 'Microsoft Visual Studio/Installer/vswhere.exe'
$inst=& $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if(!$inst){throw 'Missing VS C++ x64'}
$vc=(Get-ChildItem -Directory "$inst/VC/Tools/MSVC"|Where-Object {$_.Name -as [version]} | Sort-Object {[version]$_.Name} -Descending|Select-Object -First 1).FullName
$kit=Join-Path $pf 'Windows Kits/10'
$ver=(Get-ChildItem -Directory "$kit/Include" |Where-Object {($_.Name -as [version])-and ([version]$_.Name -ge [version]'10.0.26100.0')}|Sort-Object {[version]$_.Name} -Descending|Select-Object -First 1).Name
if(!$ver){throw 'Windows SDK 26100+ required'}
$sp=$env:PATH;$si=$env:INCLUDE;$sl=$env:LIB
try{
    $env:PATH="$vc/bin/Hostx64/x64;"+$sp
    $env:INCLUDE="$vc/include;$kit/Include/$ver/ucrt;$kit/Include/$ver/um;$kit/Include/$ver/shared;$kit/Include/$ver/winrt"
    $env:LIB="$vc/lib/x64;$kit/Lib/$ver/um/x64;$kit/Lib/$ver/ucrt/x64"
    $flags=@('/nologo','/std:c++17','/EHsc','/W4','/WX','/O2','/MT','/utf-8','/D_WIN32_WINNT=0x0A00','/DNTDDI_VERSION=0x0A00000F','/DTVLED_P6_PHYSICAL_AUTHORITY=0')
    $link=@('/Brepro')
    if($AuditLinkNativeBackend){$link+=@('/OPT:NOREF','/OPT:NOICF',"/MAP:$map")}
    & "$vc/bin/Hostx64/x64/cl.exe" @flags "/I$sdk" "/Fo$obj" "/Fe$out" "$PSScriptRoot/tvled-v8-p6-native-timing.cpp" /link @link user32.lib $lib
    if($LASTEXITCODE){throw "cl/link failed $LASTEXITCODE"}
    Get-FileHash -LiteralPath $out -Algorithm SHA256
}finally{
    $env:PATH=$sp;$env:INCLUDE=$si;$env:LIB=$sl
}
