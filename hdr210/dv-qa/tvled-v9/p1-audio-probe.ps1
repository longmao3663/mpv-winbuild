[CmdletBinding()]
param([Parameter(Mandatory)][string]$Sdk,[Parameter(Mandatory)][string]$Out,[Parameter(Mandatory)][string]$Movie,[ValidateRange(0,300)][int]$SustainSeconds=0,[string]$EngineBin="",[switch]$ExpectExactExtension)
$ErrorActionPreference="Stop"
# No displays, physical audio devices, global PATH changes or new directories.
foreach($p in @($Sdk,$Out,$Movie)){ if(-not(Test-Path -LiteralPath $p)){throw "Not found: $p"} }
$exe=Join-Path $Out "p1-audio-probe.exe"
$wav=Join-Path $Out "p1-audio-eof.wav"
$g=(Get-Command g++ -ErrorAction Stop).Source
& $g -std=c++17 -O2 -Wall -Wextra -Werror -I "$Sdk\include" (Join-Path $PSScriptRoot 'p1-audio-probe.cpp') -L "$Sdk\lib" -lmpv -static-libgcc -static-libstdc++ -o $exe
if($LASTEXITCODE){throw "g++ failed: $LASTEXITCODE"}
# A 500 ms unsigned 8-bit PCM fixture tests natural EOF, without a speaker.
$w=[IO.BinaryWriter]::new([IO.File]::Create($wav))
try {
  foreach($b in [Text.Encoding]::ASCII.GetBytes('RIFF')){$w.Write([byte]$b)}
  $w.Write([int]4036);$w.Write([Text.Encoding]::ASCII.GetBytes('WAVEfmt '))
  $w.Write([int]16);$w.Write([int16]1);$w.Write([int16]1);$w.Write([int]8000)
  $w.Write([int]8000);$w.Write([int16]1);$w.Write([int16]8)
  $w.Write([Text.Encoding]::ASCII.GetBytes('data'));$w.Write([int]4000)
  for($i=0;$i -lt 4000;$i++){$w.Write([byte]128)}
} finally {$w.Dispose()}
$old=$env:PATH
try {
  if($EngineBin -and -not(Test-Path -LiteralPath (Join-Path $EngineBin 'libmpv-2.dll'))){throw "Missing engine override"}
 # Executable directory is searched first, refuse incidental DLL shadow.
 if(Test-Path -LiteralPath (Join-Path $Out 'libmpv-2.dll')){throw "Unexpected adjacent libmpv DLL shadows selected engine"}
 $env:PATH=($(if($EngineBin){"$EngineBin;"}else{""}))+"$Sdk\bin;"+(Split-Path $g)+";"+$old
 & $exe $Movie $wav $SustainSeconds ([int][bool]$ExpectExactExtension)
 if($LASTEXITCODE){throw "isolated probe failed: $LASTEXITCODE"}
} finally {$env:PATH=$old}
