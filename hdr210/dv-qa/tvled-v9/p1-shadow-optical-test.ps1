# SPDX-License-Identifier: GPL-2.0-or-later
# Real E-disc, five commands via actual redirected anonymous pipe; no HWND, no HDMI/AO.
param([switch]$MalformedCommand)
$ErrorActionPreference='Stop';$r=(Resolve-Path "$PSScriptRoot/../../../..").Path
$q=(Resolve-Path "$r/qa/v9-core15").Path;$exe="$q/p1-shadow-optical.exe"
$start=New-Object Diagnostics.ProcessStartInfo
$start.FileName=$exe;$start.UseShellExecute=$false;$start.CreateNoWindow=$true
$start.Arguments='--p1-shadow-optical E:\ 00800';$start.RedirectStandardInput=$true;$start.RedirectStandardOutput=$true;$start.RedirectStandardError=$true
$start.EnvironmentVariables['Path']="$env:SystemRoot/System32;$env:SystemRoot"
$proc=[Diagnostics.Process]::Start($start);$proc.StandardInput.NewLine=if($MalformedCommand){"`r`n"}else{[string][char]10};$err=$proc.StandardError.ReadToEndAsync()
$lines=New-Object Collections.Generic.List[string]
$state=0;$seq=0;$timer=[Diagnostics.Stopwatch]::StartNew()
try{
 while($timer.Elapsed.TotalSeconds -lt 145){
   $w=$proc.StandardOutput.ReadLineAsync();if(-not $w.Wait(60000)){throw 'no owner progress'};$s=$w.Result
   if($null -eq $s){break};$lines.Add($s);Write-Output $s
   if($state -eq 0 -and $s -match '^P1_SHADOW_FRAME 24 1 '){
      $proc.StandardInput.WriteLine('C 1 1 PAUSE 0');$state=1;continue
   }
   if($state -eq 1 -and $s -match '^A 1 1 PAUSED'){
      $proc.StandardInput.WriteLine('C 2 1 SEEK 255672066');$state=2;continue
   }
   if($state -eq 2 -and $s -match '^P1 SEEK_PENDING 2 2'){
      $proc.StandardInput.WriteLine('C 3 2 RESUME 0');$state=3;continue
   }
   if($state -eq 3 -and $s -match '^P1_SHADOW_FRAME 120 2 '){
      $proc.StandardInput.WriteLine('C 4 2 STOP 0');$state=4;continue
   }
 }
 if($MalformedCommand){
     $text=$lines -join "`n"
     if(!$proc.WaitForExit(3000) -or $proc.ExitCode -ne 71 -or $state -ne 1 -or $text -notmatch "P1_SHADOW_RESULT ok=0" -or $text -notmatch "stops=1") {throw "malformed frame was not a terminal failure"}
     Write-Output "PASS malformed CRLF; rejected as protocol failure, one stop request, no stale presentation";return
 }
 if(!$proc.WaitForExit(3000) -or $proc.ExitCode -ne 0 -or $state -ne 4){throw "shadow rc=$($proc.ExitCode) state=$state"}
 $text=$lines -join "`n";if($text -notmatch 'A 2 2 PAUSED' -or $text -notmatch 'A 3 2 PLAYING' -or $text -notmatch 'P1_SHADOW_RESULT ok=1 frames=\d+ epochs=2 av_peak_us=\d+ ao=null stops=1 real_present=0 physical_hdmi=0'){throw 'missing receipt'}
}finally{
 try{$proc.StandardInput.Close()}catch{}
 if(!$proc.WaitForExit(5000)){$proc.Kill();$proc.WaitForExit()}
 $errors=$err.Result;if($errors){$lines.Add($errors);Write-Output $errors}
 $log=if($MalformedCommand){"p1-shadow-optical-malformed.log"}else{"p1-shadow-optical-evidence.log"};$lines|Set-Content -LiteralPath "$q/$log" -Encoding utf8
 $proc.Dispose()
}


