# SPDX-License-Identifier: GPL-2.0-or-later
param([ValidateSet('yu-tvled-v9','yu-tvled-v9-movie-qa','yu-tvled-v9-retained-qa','yu-tvled-v9-candidate-check','yu-tvled-v9-stream-check','yu-tvled-v9-stream15-check')][string]$OutputName='yu-tvled-v9')
$ErrorActionPreference='Stop'
$r=(Resolve-Path "$PSScriptRoot/../../../..").Path
$k='D:/tvled-workspace/kodi-tvled/Kodi-TVled-YU-reference-source'
python -B "$PSScriptRoot/../v9-freeze-reference.py" $k
if($LASTEXITCODE){throw "Kodi pin"}
$long=$OutputName -eq 'yu-tvled-v9-stream15-check'
$q=(New-Item -ItemType Directory -Force $(if($long){"$r/qa/v9-core15"}else{"$r/qa/v9-core"})).FullName
$pf=[Environment]::GetEnvironmentVariable('ProgramFiles(x86)')
$vswhere=Join-Path $pf 'Microsoft Visual Studio/Installer/vswhere.exe'
$inst=& $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if(!$inst){throw 'Missing VS C++ x64'}
$vc=(Get-ChildItem -Directory "$inst/VC/Tools/MSVC" | Where-Object {$_.Name -as [version]} |
    Sort-Object {[version]$_.Name} -Descending | Select-Object -First 1).FullName
$kit=Join-Path $pf 'Windows Kits/10'
$ver=(Get-ChildItem -Directory "$kit/Include" | Where-Object {$_.Name -as [version]} |
    Sort-Object {[version]$_.Name} -Descending | Select-Object -First 1).Name
if($OutputName -in @('yu-tvled-v9-movie-qa','yu-tvled-v9-retained-qa','yu-tvled-v9-candidate-check','yu-tvled-v9-stream-check','yu-tvled-v9-stream15-check')){
    $lock=if($long){'stream15-build-lock.json'}elseif($OutputName -eq 'yu-tvled-v9-stream-check'){'stream-build-lock.json'}elseif($OutputName -eq 'yu-tvled-v9-candidate-check'){'candidate-build-lock.json'}elseif($OutputName -eq 'yu-tvled-v9-retained-qa'){'retained-build-lock.json'}else{'movie-build-lock.json'}
    $pin=Get-Content -Raw -LiteralPath "$PSScriptRoot/$lock" | ConvertFrom-Json
    if((Split-Path -Leaf $vc) -ne $pin.toolchain.msvc -or $ver -ne $pin.toolchain.windowsSdk){
      throw "Movie QA toolchain differs: VC $vc / Windows SDK $ver"
    }
}
$savePath=$env:PATH;$saveInclude=$env:INCLUDE;$saveLib=$env:LIB
try {
    $env:PATH="$vc/bin/Hostx64/x64;"+$savePath
    $env:INCLUDE="$vc/include;$kit/Include/$ver/ucrt;$kit/Include/$ver/um;$kit/Include/$ver/shared;$kit/Include/$ver/winrt"
    $env:LIB="$vc/lib/x64;$kit/Lib/$ver/um/x64;$kit/Lib/$ver/ucrt/x64"
Push-Location $q
try {
$save=$env:TEMP,$env:TMP; $env:TEMP=$q;$env:TMP=$q
  $env:PATH="$kit/bin/$ver/x64;$env:PATH"
  $hostDir="$k/sample-kodi-hdr42212"
  $src="$k/kodi-tvled-0.1/upstream"
  $carrier="$k/kodi-tvled-0.1/carrier"
  $dolby="$src/xbmc/cores/VideoPlayer/VideoRenderers/windows/dolby"
  $ff="$r/deps/ucrt64"
  $nv="$r/qa/nvapi-official"
  $test="$r/mpv-layered-guard/test"
  python -I "$PSScriptRoot/adapt.py" $hostDir
  if($LASTEXITCODE){throw "adapter"}
  python -I "$hostDir/generate-hdr-host.py" $src offline.hpp offline-entry.inc exact.inc
  if($LASTEXITCODE){throw 'generator'}
  python -I "$PSScriptRoot/adapt-realowner.py" $hostDir
  if($LASTEXITCODE){throw 'actual owner adapter'}
  python -I "$hostDir/generate-hdr-host.py" $src "$hostDir/host-rate.hpp" realowner-entry.inc realowner-exact.inc
  if($LASTEXITCODE){throw 'actual owner generator'}
  foreach($name in 'compose_chroma','compose_luma','copy_ps','el_vertical','fullscreen_vs','gui_ps','pack','reshape','scale','unpack_p010'){
    $profile=if($name -match '_(ps|vs)$'){$Matches[1]}else{'cs'}
    $flags=@()
    if($name -eq 'compose_chroma'){$flags+= '/Gis'}
    fxc.exe /nologo /Fh "dovi_$name.h" /E main /T "${profile}_5_0" /O3 @flags /Vn "dovi_$name" /Qstrip_reflect "$src/system/shaders/dovi_$name.hlsl"
    if($LASTEXITCODE){throw $name}
  }
  foreach($inc in "libavutil","libavcodec","libavformat"){Copy-Item -Recurse -Force "$ff/include/$inc" $q}
  # Rebuild MSVC import libraries. GNU long-format imports bypass /DELAYLOAD.
  foreach($dll in "avcodec-63","avformat-63","avutil-61"){
    $exports=dumpbin.exe /nologo /exports "$ff/bin/$dll.dll" | ForEach-Object {
        if($_ -match '^\s*\d+\s+[0-9A-F]+\s+[0-9A-F]+\s+(av\w+)$'){$Matches[1]}
    }
    if(!$exports){throw "No exports $dll"}
    @("LIBRARY $dll.dll","EXPORTS")+$exports | Set-Content -Encoding Ascii "$dll.def"
    lib.exe /nologo /machine:x64 "/def:$dll.def" "/out:$dll.lib"
    if($LASTEXITCODE){throw "Import $dll"}
  }
  $opts=@('/nologo','/utf-8','/O2','/Gy','/MD','/D_WIN32_WINNT=0x0A00', "/I$r/CB1/src","/I$test","/I$q","/I$nv","/I$src/xbmc/rendering/dx","/I$dolby","/I$carrier/include","/I$carrier/tests")
  if($long){$opts+='/DYU_V9_STREAM15=1'}
  cl.exe @opts /std:c++20 /EHsc /c /DNOMINMAX /DWIN32_LEAN_AND_MEAN /DHAVE_NVAPI=1 /DKODI_EXACT_SAMPLE_LIVE=0 /DKODI_TEST_RATE_2997=0 /DKODI_TEST_HDR_WCG_EXPECT=-1 "$PSScriptRoot/controller.cpp" "$PSScriptRoot/../tvled-v8-p6-owner-session.cpp" "$dolby/DvGpuCarrier.cpp" "$dolby/DvRpuTransport.cpp" "$dolby/DvMappingTables.cpp" "$carrier/src/prepared.cpp" "$carrier/src/renderer.cpp" "$carrier/src/carrier.cpp" "$carrier/src/packet.cpp"
  if($LASTEXITCODE){throw 'controller'}
  # Actual realOwner has the original real DeviceResources/HDR/helper methods.
  # Compile the precise integration anchors; only link a disarmed audit executable below.
  cl.exe @opts /std:c++20 /EHsc /c /DNOMINMAX /DWIN32_LEAN_AND_MEAN /DHAVE_NVAPI=1 /DKODI_EXACT_SAMPLE_LIVE=0 /DKODI_TEST_RATE_2997=0 /DKODI_TEST_HDR_WCG_EXPECT=-1 "$PSScriptRoot/realowner-compile.cpp"
  if($LASTEXITCODE){throw 'original realOwner compile-contract'}
  cl.exe @opts /std:c11 /c "$test/windows-tvled-v9-decode.c"
  if($LASTEXITCODE){throw 'decoder'}
  cl.exe @opts /std:c++20 /EHsc "$PSScriptRoot/main.cpp" "/Fe:$OutputName.exe" /link /OPT:REF delayimp.lib /DELAYLOAD:avutil-61.dll /DELAYLOAD:avcodec-63.dll /DELAYLOAD:avformat-63.dll controller.obj tvled-v8-p6-owner-session.obj DvGpuCarrier.obj DvRpuTransport.obj DvMappingTables.obj prepared.obj renderer.obj carrier.obj packet.obj windows-tvled-v9-decode.obj "$nv/amd64/nvapi64.lib" d3d11.lib dxgi.lib user32.lib shell32.lib bcrypt.lib avformat-63.lib avcodec-63.lib avutil-61.lib
  if($LASTEXITCODE){throw 'link'}
  if($OutputName -eq 'yu-tvled-v9-retained-qa'){
    # Independent full link; /OPT:NOREF verifies dependencies even though no
    # physical, supervisor or helper entry point is dispatched in this image.
    link.exe /nologo /MACHINE:X64 /SUBSYSTEM:CONSOLE /OPT:NOREF /OUT:yu-tvled-v9-original-owner-audit.exe /DELAYLOAD:avutil-61.dll /DELAYLOAD:avcodec-63.dll /DELAYLOAD:avformat-63.dll realowner-compile.obj tvled-v8-p6-owner-session.obj DvGpuCarrier.obj DvRpuTransport.obj DvMappingTables.obj prepared.obj renderer.obj carrier.obj packet.obj windows-tvled-v9-decode.obj "$nv/amd64/nvapi64.lib" delayimp.lib d3d11.lib dxgi.lib user32.lib shell32.lib bcrypt.lib avformat-63.lib avcodec-63.lib avutil-61.lib
    if($LASTEXITCODE){throw 'original realOwner full audit link'}
  }

  if($OutputName -eq 'yu-tvled-v9-candidate-check'){
    python -I "$PSScriptRoot/generate-candidate-pins.py"
    if($LASTEXITCODE){throw 'candidate runtime pin generator'}
    python -I "$PSScriptRoot/adapt-realowner.py" $hostDir --candidate
    if($LASTEXITCODE){throw 'candidate owner dispatcher generator'}
    python -I "$hostDir/generate-hdr-host.py" $src "$hostDir/host-rate.hpp" realowner-candidate-entry.inc realowner-candidate-exact.inc
    if($LASTEXITCODE){throw 'candidate owner Kodi generator'}
    # Link only into the independent experimental output, never into app or SDK.
    cl.exe @opts /std:c++20 /EHsc /c /DNOMINMAX /DWIN32_LEAN_AND_MEAN /DHAVE_NVAPI=1 /DKODI_EXACT_SAMPLE_LIVE=1 /DKODI_TEST_RATE_2997=0 /DKODI_TEST_HDR_WCG_EXPECT=0 /DYU_EXPLICIT_ONESHOT_CANDIDATE=1 "$PSScriptRoot/realowner-candidate.cpp"
    if($LASTEXITCODE){throw 'candidate dispatcher'}
    link.exe /nologo /MACHINE:X64 /SUBSYSTEM:CONSOLE /OPT:REF /OUT:yu-tvled-v9-hdr42212-p7-once.exe /DELAYLOAD:avutil-61.dll /DELAYLOAD:avcodec-63.dll /DELAYLOAD:avformat-63.dll realowner-candidate.obj tvled-v8-p6-owner-session.obj DvGpuCarrier.obj DvRpuTransport.obj DvMappingTables.obj prepared.obj renderer.obj carrier.obj packet.obj windows-tvled-v9-decode.obj "$nv/amd64/nvapi64.lib" delayimp.lib d3d11.lib dxgi.lib user32.lib shell32.lib bcrypt.lib avformat-63.lib avcodec-63.lib avutil-61.lib
    if($LASTEXITCODE){throw 'candidate full link'}
  }

  if($OutputName -eq 'yu-tvled-v9-stream-check' -or $long){
    python -I "$PSScriptRoot/generate-candidate-pins.py"
    if($LASTEXITCODE){throw 'stream runtime pin generator'}
    python -I "$PSScriptRoot/adapt-realowner.py" $hostDir $(if($long){'--stream15'}else{'--stream'})
    if($LASTEXITCODE){throw 'stream owner dispatcher generator'}
    python -I "$hostDir/generate-hdr-host.py" $src "$hostDir/host-rate.hpp" realowner-stream-entry.inc realowner-stream-exact.inc
    if($LASTEXITCODE){throw 'stream Kodi generator'}
    cl.exe @opts /std:c++20 /EHsc /c /DNOMINMAX /DWIN32_LEAN_AND_MEAN /DHAVE_NVAPI=1 /DKODI_EXACT_SAMPLE_LIVE=1 /DKODI_TEST_RATE_2997=0 /DKODI_TEST_HDR_WCG_EXPECT=0 /DYU_EXPLICIT_STREAM_CANDIDATE=1 "$PSScriptRoot/realowner-stream.cpp"
    if($LASTEXITCODE){throw 'stream dispatcher'}
    $physicalName=if($long){'yu-tvled-v9-hdr42212-p7-stream15-once.exe'}else{'yu-tvled-v9-hdr42212-p7-stream-once.exe'}
    link.exe /nologo /MACHINE:X64 /SUBSYSTEM:CONSOLE /OPT:REF "/OUT:$physicalName" /DELAYLOAD:avutil-61.dll /DELAYLOAD:avcodec-63.dll /DELAYLOAD:avformat-63.dll realowner-stream.obj tvled-v8-p6-owner-session.obj DvGpuCarrier.obj DvRpuTransport.obj DvMappingTables.obj prepared.obj renderer.obj carrier.obj packet.obj windows-tvled-v9-decode.obj "$nv/amd64/nvapi64.lib" delayimp.lib d3d11.lib dxgi.lib user32.lib shell32.lib bcrypt.lib avformat-63.lib avcodec-63.lib avutil-61.lib
    if($LASTEXITCODE){throw 'stream full link'}
  }
} finally { $env:TEMP,$env:TMP=$save; Pop-Location }
} finally { $env:PATH=$savePath;$env:INCLUDE=$saveInclude;$env:LIB=$saveLib }
