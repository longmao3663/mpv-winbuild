#requires -Version 7.2
# SPDX-License-Identifier: GPL-2.0-or-later
# No new directories, hardware calls, or archive overwrite. Local-only signed candidate.
[CmdletBinding()]param()
$ErrorActionPreference='Stop'
$r=(Resolve-Path "$PSScriptRoot/../../../..").Path;$q=(Resolve-Path "$r/qa/v9-core15").Path
$dist=(Resolve-Path "$r/dist").Path;$app=(Resolve-Path "$r/FlyNarwhal-dvinfo/build/windows/x64/runner/Release").Path
& "$q/yu-tvled-p1-trial.exe" --p1-release-verify
if($LASTEXITCODE){throw 'Signed installation failed independent verification.'}
$manifest=Get-Content -Raw -LiteralPath "$q/p1-release-cohort.manifest"
if($manifest -notmatch '(?m)^cohort=([0-9a-f]{64})$'){throw 'Release cohort missing.'};$cohort=$Matches[1]
$zip=Join-Path $dist "YUPlayer-P7-FEL-local-signed-$($cohort.Substring(0,16))-windows-x64.zip"
$files=[Collections.Generic.Dictionary[string,string]]::new([StringComparer]::OrdinalIgnoreCase)
foreach($file in Get-ChildItem -LiteralPath $app -Recurse -File){if($file.Attributes -band [IO.FileAttributes]::ReparsePoint){throw 'Unexpected link'}
 $files.Add('Release/'+[IO.Path]::GetRelativePath($app,$file.FullName).Replace('\','/'),$file.FullName)}
foreach($f in @('yu-tvled-p1-trial.exe','libmpv-p1-audio.dll','candidate-pins.inc','p1-release-cohort.manifest','p1-release-cohort.sig')){$files.Add("qa/v9-core15/$f","$q/$f")}
$files.Add('P1-OPTICAL-ENTRY.md',"$PSScriptRoot/P1-OPTICAL-ENTRY.md")
$sha=[Collections.Generic.Dictionary[string,string]]::new([StringComparer]::OrdinalIgnoreCase)
$dst=[IO.File]::Open($zip,[IO.FileMode]::CreateNew,[IO.FileAccess]::ReadWrite,[IO.FileShare]::None)
try{$z=[IO.Compression.ZipArchive]::new($dst,[IO.Compression.ZipArchiveMode]::Create,$true)
 try{foreach($key in $files.Keys){$f=[IO.File]::OpenRead($files[$key]);try{$sha[$key]=[Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($f));$f.Position=0
  $e=$z.CreateEntry($key,[IO.Compression.CompressionLevel]::Fastest);$o=$e.Open();try{$f.CopyTo($o)}finally{$o.Dispose()}}finally{$f.Dispose()}}}finally{$z.Dispose()}
 $dst.Flush($true);$dst.Position=0;$z=[IO.Compression.ZipArchive]::new($dst,[IO.Compression.ZipArchiveMode]::Read,$true)
 try{if($z.Entries.Count -ne $sha.Count){throw 'Archive inventory mismatch'};foreach($e in $z.Entries){$t=$e.Open();try{if([Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($t)) -ne $sha[$e.FullName]){throw "Archive entry mismatch: $($e.FullName)"}}finally{$t.Dispose()}}}finally{$z.Dispose()}
}finally{$dst.Dispose()}
& "$q/yu-tvled-p1-trial.exe" --p1-release-verify
if($LASTEXITCODE){throw 'Installed code changed during archiving.'}
[pscustomobject]@{zip=$zip;sha256=(Get-FileHash -LiteralPath $zip).Hash;bytes=(Get-Item -LiteralPath $zip).Length;verified_entries=$sha.Count;portable=$false;physical=$false}|ConvertTo-Json -Compress
