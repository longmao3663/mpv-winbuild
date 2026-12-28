# SPDX-License-Identifier: GPL-2.0-or-later
# User-operated one-shot only. Default action is GET-only preflight.
# Never invoke -RunOneShot before explicit agreement on the current physical test.
param([switch]$RunOneShot)
$ErrorActionPreference='Stop'
$qa=(Resolve-Path -LiteralPath "$PSScriptRoot/../../../../qa/v9-core").Path
$exe=Join-Path $qa 'yu-tvled-v9-hdr42212-p7-once.exe'
$r=Get-Content -Raw -LiteralPath (Join-Path $qa 'candidate-preflight-verification.json') | ConvertFrom-Json
if($r.physical_attempts -ne 0 -or $r.sha256 -notmatch '^[a-f0-9]{64}$' -or
   (Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash.ToLowerInvariant() -ne $r.sha256){
    throw 'Candidate hash/evidence mismatch; rebuild and review first.'
}
# Preserve recovery evidence and require an unambiguous fresh baseline.
$old=$env:KODI_EXACT_SAMPLE_TOKEN
try{
    Remove-Item Env:KODI_EXACT_SAMPLE_TOKEN -ErrorAction SilentlyContinue
    & $exe --preflight
    if($LASTEXITCODE -ne 0){
        throw 'GET-only preflight refused. Do not start or repeat TV-led; restore HDR or seek assistance.'
    }
    if(!$RunOneShot){Write-Output 'GET-only preflight passed; no HDMI mutation.'; return}
    # Original native supervisor always asks the user once with default No.
    # No typed code, no forced foreground/helper, no retry, no journal deletion.
    & $exe --one-shot-profile
    Write-Output "EXPERIMENT EXIT=$LASTEXITCODE; consult original exact-* logs. Confirm physical desktop separately."
    if($LASTEXITCODE -ne 0){throw 'One-shot refused/interrupted or restoration unresolved; no retry.'}
}finally{
    if($null -eq $old){Remove-Item Env:KODI_EXACT_SAMPLE_TOKEN -ErrorAction SilentlyContinue}
    else{$env:KODI_EXACT_SAMPLE_TOKEN=$old}
}
