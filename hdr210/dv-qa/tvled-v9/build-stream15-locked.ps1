# SPDX-License-Identifier: GPL-2.0-or-later
param([switch]$CheckOnly)
$ErrorActionPreference='Stop'
$qa=(New-Item -ItemType Directory -Force "$PSScriptRoot/../../../../qa/v9-core15").FullName
$log=Join-Path $qa 'stream-build.log'
python -B "$PSScriptRoot/check-movie-lock.py" stream15-build-lock.json
if($LASTEXITCODE -ne 0){throw 'V9 movie input lock failed before compilation'}
if($CheckOnly){return}
# Run natively inside the same installed PowerShell edition. Python redirects
# the child's file descriptors directly, avoiding PS5.1 NativeCommandError on warnings.
$engine=(Get-Process -Id $PID).Path
python -B -c "import subprocess,sys; f=open(sys.argv[1],'wb'); r=subprocess.run(sys.argv[2:],stdout=f,stderr=subprocess.STDOUT); f.close(); sys.exit(r.returncode)" $log $engine -NoProfile -NonInteractive -File "$PSScriptRoot/build.ps1" -OutputName yu-tvled-v9-stream15-check
if($LASTEXITCODE -ne 0){throw "V9 movie build failed: $log"}
python -B "$PSScriptRoot/check-movie-lock.py" stream15-build-lock.json
if($LASTEXITCODE -ne 0){throw 'V9 inputs changed during compilation'}
python -B "$PSScriptRoot/verify-stream15-preflight.py"
if($LASTEXITCODE -ne 0){throw 'V9 movie offline acceptance failed'}
Write-Output "EXPERIMENT CANDIDATE (NOT RUN): $qa/yu-tvled-v9-hdr42212-p7-stream15-once.exe"
Write-Output "Evidence: $qa/stream15-preflight-verification.json"
