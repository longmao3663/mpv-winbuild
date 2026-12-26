# CPU by default. Optional independent SDK review and unattached GPU mock only.
[CmdletBinding()] param(
 [Parameter(Mandatory)][string]$QaDirectory,
 [string]$NvApiSdk,
 [switch]$Offscreen
)
$ErrorActionPreference='Stop'
$qa=(Resolve-Path -LiteralPath $QaDirectory).Path
$src=$PSScriptRoot
if(!(Test-Path -LiteralPath $qa -PathType Container)){throw 'Use an existing QA directory'}
if(!(Get-Command cl.exe -ErrorAction SilentlyContinue)){throw 'Run from a Visual Studio x64 Developer PowerShell'}
if($Offscreen -and !$NvApiSdk){throw 'Offscreen guard requires the official NVAPI SDK'}
$old=@($env:TMP,$env:TEMP,$env:CL,$env:_CL_,$env:LINK,$env:_LINK_)
Push-Location -LiteralPath $qa
try {
 $env:TMP=$qa;$env:TEMP=$qa;$env:CL=$null;$env:_CL_=$null;$env:LINK=$null;$env:_LINK_=$null
 foreach($n in 'mode','transaction','restore','stop','prepare','lab-baseline'){
  & cl.exe /nologo /std:c++17 /EHsc "/Fo$qa\test-tvled-v6-$n.obj" "/Fe$qa\test-tvled-v6-$n.exe" "$src\test-tvled-$n.cpp" /link /Brepro
  if($LASTEXITCODE){throw "$n build failed"}
  & "$qa\test-tvled-v6-$n.exe" > "$qa\tvled-v6-proof-$n.log"
  if($LASTEXITCODE){throw "$n failed"}
  Get-Content -LiteralPath "$qa\tvled-v6-proof-$n.log" -Tail 1
 }
 if($NvApiSdk){
  $nv=(Resolve-Path -LiteralPath $NvApiSdk).Path
  if(!(Test-Path -LiteralPath "$nv\nvapi.h") -or !(Test-Path -LiteralPath "$nv\amd64\nvapi64.lib")){throw 'Official SDK amd64 header/library missing'}
  $options=@()
  if($Offscreen){
   if(!(Test-Path -LiteralPath "$qa\tvled-local-offscreen-pins.inc")){throw 'Provide local offscreen-only pins; no private pins are distributed'}
   $options+=@('/DTVLED_LOCAL_OFFSCREEN_PINS=1',"/I$qa")
  }
  $guard="$qa\tvled-display-guard-v6-review.exe"
  & cl.exe /nologo /std:c++17 /EHsc /W4 /D_WIN32_WINNT=0x0A00 /DNTDDI_VERSION=0x0A00000F "/I$nv" "/Fo$qa\tvled-display-guard-v6-review.obj" /DTVLED_NATIVE_REVIEW @options "/Fe$guard" "$src\tvled-display-guard.cpp" /link /Brepro user32.lib bcrypt.lib "$nv\amd64\nvapi64.lib"
  if($LASTEXITCODE){throw 'Review build failed'}
  $cases=@('prepare-proof-selftest','sentinel-selftest')
  if($Offscreen){$cases+=@('artifact-preflight-json','preflight-json','mock-rejected-carrier','mock-stale-play','mock-supervise')}
  foreach($n in $cases){
   if($n -like 'mock-*' -and (Get-Process | Where-Object {$_.ProcessName -match 'mpv|yu.?player|vlc|kodi|potplay|tvled'})){throw 'Playback active; refusing GPU mock'}
   & $guard "--$n" > "$qa\tvled-v6-proof-$n.log"
   if($LASTEXITCODE){throw "$n failed"}
   Get-Content -LiteralPath "$qa\tvled-v6-proof-$n.log" -Tail 1
  }
  Get-FileHash -LiteralPath $guard
 }
} finally {
 $env:TMP,$env:TEMP,$env:CL,$env:_CL_,$env:LINK,$env:_LINK_=$old
 Pop-Location
}
