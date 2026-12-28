# SPDX-License-Identifier: GPL-2.0-or-later
param([switch]$CheckOnly)
$ErrorActionPreference='Stop'
$qa=(Resolve-Path -LiteralPath "$PSScriptRoot/../../../../qa/v9-core").Path
$log=Join-Path $qa 'retained-build.log'
python -B "$PSScriptRoot/check-movie-lock.py" retained-build-lock.json
if($LASTEXITCODE -ne 0){throw 'V9 movie input lock failed before compilation'}
if($CheckOnly){return}
# Run natively inside the same installed PowerShell edition. Python redirects
# the child's file descriptors directly, avoiding PS5.1 NativeCommandError on warnings.
$engine=(Get-Process -Id $PID).Path
python -B -c "import subprocess,sys; f=open(sys.argv[1],'wb'); r=subprocess.run(sys.argv[2:],stdout=f,stderr=subprocess.STDOUT); f.close(); sys.exit(r.returncode)" $log $engine -NoProfile -NonInteractive -File "$PSScriptRoot/build.ps1" -OutputName yu-tvled-v9-retained-qa
if($LASTEXITCODE -ne 0){throw "V9 movie build failed: $log"}
python -B "$PSScriptRoot/check-movie-lock.py" retained-build-lock.json
if($LASTEXITCODE -ne 0){throw 'V9 inputs changed during compilation'}
python -B "$PSScriptRoot/verify-retained-clip.py"
if($LASTEXITCODE -ne 0){throw 'V9 movie offline acceptance failed'}
Write-Output "OFFLINE ONLY: $qa/yu-tvled-v9-retained-qa.exe"
Write-Output "Evidence: $qa/retained-clip-verification.json"
