param([Parameter(Mandatory)][string]$Output,[Parameter(Mandatory)][string]$NvApiSdk,[switch]$AuditManualNotRun,[switch]$Simulation)
if($Simulation -and $AuditManualNotRun){throw "Mutually exclusive targets"}
$ErrorActionPreference='Stop'
$root=(Resolve-Path (Join-Path $PSScriptRoot '../../..')).Path
$qa=(Resolve-Path -LiteralPath (Join-Path $root 'qa')).Path
$out=[IO.Path]::GetFullPath($Output);$sdk=(Resolve-Path -LiteralPath $NvApiSdk).Path
if([IO.Path]::GetDirectoryName($out) -ne $qa -or [IO.Path]::GetFileName($out) -notmatch '^v8-p6-integrated-[a-zA-Z0-9._-]+\.exe$'){throw 'Output must be under existing QA root'}
if($AuditManualNotRun -and [IO.Path]::GetFileName($out) -notmatch 'audit-not-run'){throw 'Audit output must be labelled audit-not-run'}
if(!$AuditManualNotRun -and [IO.Path]::GetFileName($out) -match 'audit-not-run'){throw 'Audit-only name'}
$lib=Join-Path $sdk 'amd64/nvapi64.lib'
if(!(Test-Path $lib -PathType Leaf)-or !(Test-Path (Join-Path $sdk 'nvapi.h') -PathType Leaf)){throw 'Missing official NVAPI SDK'}
$f=[IO.Path]::GetFileNameWithoutExtension($out)
$srcs=@('tvled-v8-p6-session-integrated','tvled-v8-p6-owner-session','tvled-v8-p6-session-observer')
$objs=@($srcs|ForEach-Object {Join-Path $qa ($f+'-'+$_+'.obj')})
$map=[IO.Path]::ChangeExtension($out,'.map')
$roles=$out+'.roles.exe'
$roleMap=$roles+'.map'
$roleObjs=@((Join-Path $qa ($f+'-roles.obj')),(Join-Path $qa ($f+'-monitor.obj')),$objs[2])
foreach($p in @($out,$map,$roles,$roleMap)+$roleObjs+$objs){if(Test-Path -LiteralPath $p){throw "Refusing existing artifact: $p"}}
foreach($n in @('CL','_CL_','LINK','_LINK_')){if([Environment]::GetEnvironmentVariable($n,'Process')){throw "Unset override $n"}}
$pf=[Environment]::GetEnvironmentVariable('ProgramFiles(x86)')
$vswhere=Join-Path $pf 'Microsoft Visual Studio/Installer/vswhere.exe'
$inst=& $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if(!$inst){throw 'Missing VS C++ x64'}
$vc=(Get-ChildItem -Directory "$inst/VC/Tools/MSVC"|Where-Object {$_.Name -as [version]} | Sort-Object {[version]$_.Name} -Descending|Select-Object -First 1).FullName
$kit=Join-Path $pf 'Windows Kits/10'
$ver=(Get-ChildItem -Directory "$kit/Include" | Where-Object {($_.Name -as [version])-and ([version]$_.Name -ge [version]'10.0.26100.0')}|Sort-Object {[version]$_.Name} -Descending|Select-Object -First 1).Name
if(!$ver){throw 'Windows SDK 26100+ required'}
$sp=$env:PATH;$si=$env:INCLUDE;$sl=$env:LIB
try{
    $env:PATH="$vc/bin/Hostx64/x64;"+$sp
    $env:INCLUDE="$vc/include;$kit/Include/$ver/ucrt;$kit/Include/$ver/um;$kit/Include/$ver/shared;$kit/Include/$ver/winrt"
    $env:LIB="$vc/lib/x64;$kit/Lib/$ver/um/x64;$kit/Lib/$ver/ucrt/x64"
    $allow=if($AuditManualNotRun){1}else{0}
    $flags=@('/nologo','/std:c++17','/EHsc','/W4','/WX','/O2','/MT','/utf-8','/D_WIN32_WINNT=0x0A00','/DNTDDI_VERSION=0x0A00000F',"/DTVLED_P6_MANUAL_QUALIFIED=$allow",'/DTVLED_P6_OBSERVER_LIB','/DTVLED_P6_SESSION_OBSERVER_LIBRARY_ONLY')
    $libs=@('user32.lib','bcrypt.lib','advapi32.lib')
    if($Simulation){$flags+='/DTVLED_P63_FAKE'}else{$libs+=$lib}
    $roleSources=@('tvled-v8-p6-roles','tvled-v8-p6-owner-session','tvled-v8-p6-session-observer')
    for($i=0;$i -lt 3;$i++){
        & "$vc/bin/Hostx64/x64/cl.exe" @flags /DTVLED_P63_ROLES "/I$sdk" "/Fo$($roleObjs[$i])" /c "$PSScriptRoot/$($roleSources[$i]).cpp"
        if($LASTEXITCODE){throw "role cl failed $LASTEXITCODE"}
    }
    & "$vc/bin/Hostx64/x64/link.exe" /nologo /Brepro "/OUT:$roles" "/MAP:$roleMap" @roleObjs @libs
    if($LASTEXITCODE){throw "role link failed $LASTEXITCODE"}
    $pin=Get-FileHash -LiteralPath $roles -Algorithm SHA256
    $pin
    $flags+=('/DTVLED_P63_PIN="'+$pin.Hash+'"')
    for($i=0;$i -lt 2;$i++){
        & "$vc/bin/Hostx64/x64/cl.exe" @flags "/I$sdk" "/Fo$($objs[$i])" /c "$PSScriptRoot/$($srcs[$i]).cpp"
        if($LASTEXITCODE){throw "cl failed $LASTEXITCODE"}
    }
    & "$vc/bin/Hostx64/x64/link.exe" /nologo /Brepro "/OUT:$out" "/MAP:$map" @objs @libs
    if($LASTEXITCODE){throw "link failed $LASTEXITCODE"}
    Get-FileHash -LiteralPath $out -Algorithm SHA256
}finally{
    $env:PATH=$sp;$env:INCLUDE=$si;$env:LIB=$sl
}