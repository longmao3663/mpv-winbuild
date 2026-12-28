# Build only. Never run the produced executable from this script.
param(
    [string]$NvApiSdk = '',
    [string]$Output = '',
    [string]$Renderer = '',
    [string]$ExpectedRendererSha256 = '',
    [switch]$AuditLinkNativeBackend
)
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '../../..')).Path
if (!$NvApiSdk) { $NvApiSdk = Join-Path $repo 'qa/nvapi-official' }
$sdk = (Resolve-Path -LiteralPath $NvApiSdk).Path
if (!$Output) { $Output = Join-Path $repo 'qa/tvled-v8-native-offline-candidate.exe' }
$out = [System.IO.Path]::GetFullPath($Output)
$nvlib = Join-Path $sdk 'amd64/nvapi64.lib'
if (!(Test-Path -LiteralPath $nvlib -PathType Leaf)) { throw 'Missing official NVIDIA SDK amd64/nvapi64.lib' }
if (!(Test-Path -LiteralPath (Join-Path $sdk 'nvapi.h') -PathType Leaf)) { throw 'Missing official NVIDIA SDK nvapi.h' }
$pin = $null
if ($Renderer -or $ExpectedRendererSha256) {
    if (!$Renderer -or $ExpectedRendererSha256 -notmatch '^[0-9a-fA-F]{64}$') {
        throw 'Supply both -Renderer and an independently recorded 64-digit -ExpectedRendererSha256'
    }
    $pin = (Get-FileHash -LiteralPath $Renderer -Algorithm SHA256).Hash
    if ($pin -ne $ExpectedRendererSha256) { throw 'Renderer SHA-256 mismatch' }
}
# Auditing the full native backend is intentionally NOT an arm switch. The
# identical disabled entry point is linked with dead-code elimination off.
# Keep the result outside portable packages and retain a linker map.
if ($AuditLinkNativeBackend) {
    $qa = (Resolve-Path -LiteralPath (Join-Path $repo 'qa')).Path
    if (!$pin -or [IO.Path]::GetDirectoryName($out) -ne $qa -or
        [IO.Path]::GetFileName($out) -notmatch '^[a-zA-Z0-9._-]*audit-not-run[a-zA-Z0-9._-]*\.exe$') {
        throw 'Audit requires a verified renderer pin and *audit-not-run*.exe directly under existing qa'
    }
}
# Do not inherit flags which could silently alter the default offline build.
foreach ($name in @('CL','_CL_','LINK','_LINK_')) {
    if ([Environment]::GetEnvironmentVariable($name,'Process')) { throw "Unset inherited tool overrides: $name" }
}
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$inst = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$inst) { throw 'Missing Visual Studio x64 native toolchain.' }
$vc = (Get-ChildItem -Directory (Join-Path $inst 'VC/Tools/MSVC') |
    Where-Object { $_.Name -as [version] } |
    Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1).FullName
$kit = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits/10'
$ver = (Get-ChildItem -Directory (Join-Path $kit 'Include') |
    Where-Object { ($_.Name -as [version]) -and ([version]$_.Name -ge [version]'10.0.26100.0') } |
    Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1).Name
if (!$ver) { throw 'Requires Windows SDK >= 10.0.26100.0' }
if (!(Test-Path -LiteralPath ([IO.Path]::GetDirectoryName($out)) -PathType Container)) { throw 'Output directory must already exist' }
$guardObj = [IO.Path]::ChangeExtension($out,'.guard.obj')
$mockObj = [IO.Path]::ChangeExtension($out,'.mock.obj')
$refusePaths = @($out,$guardObj,$mockObj)
if ($AuditLinkNativeBackend) {
    $map = [IO.Path]::ChangeExtension($out,'.map')
    $refusePaths += $map
}
foreach ($p in $refusePaths) {
    if (Test-Path -LiteralPath $p) { throw "Refusing to replace existing artifact: $p" }
}
$oldLib = $env:LIB
$oldInclude = $env:INCLUDE
$oldPath = $env:PATH
try {
    $env:PATH = (Join-Path $vc 'bin/Hostx64/x64') + ';' + $oldPath
    $env:INCLUDE = (Join-Path $vc 'include') + ';' + (Join-Path $kit "Include/$ver/ucrt") +
        ';' + (Join-Path $kit "Include/$ver/um") + ';' + (Join-Path $kit "Include/$ver/shared") +
        ';' + (Join-Path $kit "Include/$ver/winrt")
    $env:LIB = (Join-Path $vc 'lib/x64') + ';' + (Join-Path $kit "Lib/$ver/um/x64") +
        ';' + (Join-Path $kit "Lib/$ver/ucrt/x64")
    $cl = Join-Path $vc 'bin/Hostx64/x64/cl.exe'
    $ld = Join-Path $vc 'bin/Hostx64/x64/link.exe'
    $flags = @('/nologo','/c','/std:c++17','/EHsc','/O2','/W4','/WX','/MT','/utf-8',
        '/D_WIN32_WINNT=0x0A00','/DNTDDI_VERSION=0x0A00000F',
        '/DTVLED_V8_ENABLE_MANUAL_GUARD=0',"/I$sdk","/I$PSScriptRoot")
    if ($pin) { $flags += "/DTVLED_V8_RENDERER_HASH_TOKEN=$pin" }
    & $cl @flags "/Fo$guardObj" (Join-Path $PSScriptRoot 'tvled-v8-native-guard.cpp')
    if ($LASTEXITCODE) { throw "cl.exe (guard) failed: $LASTEXITCODE" }
    & $cl @flags '/DTVLED_V8_EMBED_CONTRACT=1' "/Fo$mockObj" (Join-Path $PSScriptRoot 'test-tvled-v8-native.cpp')
    if ($LASTEXITCODE) { throw "cl.exe (mock) failed: $LASTEXITCODE" }
    $linkFlags = @('/nologo','/SUBSYSTEM:CONSOLE','/MACHINE:X64','/INCREMENTAL:NO','/Brepro')
    if ($AuditLinkNativeBackend) {
        $linkFlags += @('/OPT:NOREF','/OPT:NOICF',"/MAP:$map")
    }
    & $ld @linkFlags "/OUT:$out" $guardObj $mockObj user32.lib bcrypt.lib $nvlib
    if ($LASTEXITCODE) { throw "link.exe failed: $LASTEXITCODE" }
    Get-FileHash -LiteralPath $out -Algorithm SHA256
}
finally {
    $env:LIB = $oldLib
    $env:INCLUDE = $oldInclude
    $env:PATH = $oldPath
}
