# SPDX-License-Identifier: GPL-2.0-or-later
# Retained original Kodi synthetic-pattern source: compile the vendored host
# against the same pinned carrier objects used by the player. Default is
# disarmed/offscreen. Building with -Live does NOT run or install the artifact.
# The currently signed/approved pattern executable is never overwritten.
param([switch]$Live,[switch]$Rate2997,[switch]$MockLeaseCheck)
$ErrorActionPreference='Stop'
$r=(Resolve-Path "$PSScriptRoot/../../../..").Path
$q=(Resolve-Path "$r/qa/v9-core15").Path
$k=(Resolve-Path "$r/mpv-layered-guard/third_party/kodi-tvled").Path
python -B "$PSScriptRoot/../v9-freeze-reference.py" $k
if($LASTEXITCODE){throw 'Vendored Kodi source pin'}
$hostDir="$k/sample-kodi-hdr42212"
$src="$k/upstream"
$nv=(Resolve-Path "$r/qa/nvapi-official").Path
$prereqs=Get-Content -Raw "$PSScriptRoot/p1-trial-prerequisites.json"|ConvertFrom-Json
$objects=@('DvGpuCarrier.obj','DvRpuTransport.obj','DvMappingTables.obj','prepared.obj','renderer.obj','carrier.obj','packet.obj')
foreach($name in $objects){
  $expected=$prereqs.inputs.PSObject.Properties[$name].Value
  if(!$expected -or (Get-FileHash -LiteralPath "$q/$name").Hash -ne $expected){throw "Original carrier object pin: $name"}
}
$pf=[Environment]::GetEnvironmentVariable('ProgramFiles(x86)')
$i=& "$pf/Microsoft Visual Studio/Installer/vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
$pin=Get-Content -Raw "$PSScriptRoot/stream15-build-lock.json"|ConvertFrom-Json
$vc="$i/VC/Tools/MSVC/$($pin.toolchain.msvc)"
$kit="$pf/Windows Kits/10";$ver=$pin.toolchain.windowsSdk
$save=$env:Path,$env:LIB,$env:INCLUDE,$env:TEMP,$env:TMP
$tag=$(if($Live){'live-not-installed'}else{'disarmed'})+'-'+$(if($Rate2997){'2997'}else{'23976'})
$dest="kodi-tvled-vendored-pattern-$tag"
try{
  $env:PATH="$vc/bin/Hostx64/x64;$env:PATH";$env:LIB="$vc/lib/x64;$kit/Lib/$ver/um/x64;$kit/Lib/$ver/ucrt/x64"
  $env:INCLUDE="$vc/include;$kit/Include/$ver/um;$kit/Include/$ver/shared;$kit/Include/$ver/ucrt;$kit/Include/$ver/winrt"
  $env:TEMP=$q;$env:TMP=$q;Push-Location $q
  try{
    & python -I "$hostDir/generate-hdr-host.py" $src "$hostDir/host-rate.hpp" "$hostDir/hdr-wcg-enhanced-main.cpp" "$dest.cpp"
    if($LASTEXITCODE){throw 'Kodi independent pattern generator'}
    $cc=@('/nologo','/utf-8','/std:c++20','/EHsc','/O2','/Gy','/MD','/DNOMINMAX','/DWIN32_LEAN_AND_MEAN','/D_WIN32_WINNT=0x0A00','/DHAVE_NVAPI=1',
      "/DKODI_EXACT_SAMPLE_LIVE=$([int]$Live.IsPresent)","/DKODI_TEST_RATE_2997=$([int]$Rate2997.IsPresent)",
      "/DKODI_TEST_HDR_WCG_EXPECT=$(if($Rate2997){-1}else{0})","/I$nv","/I$q",
      "/I$src/xbmc/rendering/dx","/I$src/xbmc/cores/VideoPlayer/VideoRenderers/windows/dolby","/I$k/carrier/include","/I$k/carrier/tests")
    & cl @cc /c "/Fo$dest.obj" "$dest.cpp"
    if($LASTEXITCODE){throw 'Vendored independent pattern compile'}
    & link.exe /nologo /OPT:REF /Brepro "/out:$dest.exe" "$dest.obj" @objects "$nv/amd64/nvapi64.lib" d3d11.lib dxgi.lib user32.lib shell32.lib bcrypt.lib
    if($LASTEXITCODE){throw 'Vendored independent pattern link'}
    Write-Output "Compiled only: $q/$dest.exe"
    Write-Output "SHA256=$((Get-FileHash "$q/$dest.exe").Hash)"
    if(!$Live){
      & "$q/$dest.exe" --self-check
      if($LASTEXITCODE){throw 'Disarmed pattern self-check'}
      # Opt-in only: this reference mock creates a unique QA subdirectory.
      if($MockLeaseCheck){& "$q/$dest.exe" --mock-lease-check;if($LASTEXITCODE){throw 'Disarmed pattern mock lease'}}
    }
  }finally{Pop-Location}
}finally{$env:Path,$env:LIB,$env:INCLUDE,$env:TEMP,$env:TMP=$save}
