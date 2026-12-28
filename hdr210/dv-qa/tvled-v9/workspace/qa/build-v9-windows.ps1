#requires -Version 7.2
# Run with pwsh in the provisioned V9 checkout. Requires Flutter SDK cache write access.
[CmdletBinding()]
param([switch]$PackageOnly,[switch]$KodiReference,[switch]$PublishPackage)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
Push-Location $root
$mutex = [Threading.Mutex]::new($false, 'Local\YU_V8_COMPILE_WORKTREE')
$owned = $false
try {
    try { $owned = $mutex.WaitOne(0) }
    catch [Threading.AbandonedMutexException] { $owned = $true }
    if (!$owned) { throw 'Another Windows build is active.' }
    $q = (Resolve-Path qa/v9-core15).Path
    $publisher = (Resolve-Path mpv-winbuild/hdr210/dv-qa/tvled-v9/p1-publish-offline.ps1).Path
    $manifest = "$q/p1-release-cohort.manifest"
    $candidate = "$q/yu-tvled-p1-trial.exe"
    $python = (Get-Command python.exe -CommandType Application | Select-Object -First 1).Source

    function Save-Release([string]$folder) {
        & $candidate --p1-release-verify
        if ($LASTEXITCODE) { throw 'Release verification failed.' }
        if ((Get-Content $manifest)[1] -notmatch '^cohort=([a-f0-9]{64})$') { throw 'Invalid cohort' }
        $id = $Matches[1].Substring(0,16)
        $dest = "$folder/YUPlayer-P7-FEL-local-signed-$id-windows-x64.zip"
        @'
from pathlib import Path
import hashlib, sys, zipfile
dest = Path(sys.argv[1])
release = Path('FlyNarwhal-dvinfo/build/windows/x64/runner/Release')
q = Path('qa/v9-core15')
files = {p: 'Release/' + p.relative_to(release).as_posix()
         for p in release.rglob('*') if p.is_file()}
for name in ['yu-tvled-p1-trial.exe', 'libmpv-p1-audio.dll', 'candidate-pins.inc',
             'p1-release-cohort.manifest', 'p1-release-cohort.sig']:
    files[q/name] = (q/name).as_posix()
for line in (q/'p1-release-cohort.manifest').read_text().splitlines():
    if line.startswith(('cb1_master=', 'cb1_placebo=')):
        key, digest = line.split('=', 1)
        path = q/'master'/f'p1-master-{digest}.dll' if key == 'cb1_master' else q.parent/'libplacebo-tvled-candidate.dll'
        if hashlib.sha256(path.read_bytes()).hexdigest() != digest:
            raise ValueError(path)
        files[path] = path.as_posix()
doc = Path('mpv-winbuild/hdr210/dv-qa/tvled-v9/P1-OPTICAL-ENTRY.md')
files[doc] = doc.name
tmp = dest.with_suffix('.partial')
path = dest if dest.exists() else tmp
if path == tmp:
    with zipfile.ZipFile(tmp, 'x', zipfile.ZIP_DEFLATED, compresslevel=2) as z:
        for source, name in files.items():
            z.write(source, name)
with zipfile.ZipFile(path) as z:
    if sorted(z.namelist()) != sorted(files.values()):
        raise ValueError('Archive file list mismatch')
    for source, name in files.items():
        if hashlib.sha256(z.read(name)).digest() != hashlib.sha256(source.read_bytes()).digest():
            raise ValueError(name)
if path == tmp:
    tmp.rename(dest)
print(dest, len(files), dest.stat().st_size, hashlib.sha256(dest.read_bytes()).hexdigest())
'@ | & $python - $dest
        if ($LASTEXITCODE) { throw 'ZIP creation or verification failed.' }
    }

    if (!$PackageOnly) {
        $sdk = Split-Path (Split-Path (Get-Command flutter.bat -CommandType Application | Select-Object -First 1).Source)
        $lock = [IO.File]::Open("$sdk/bin/cache/flutter.bat.lock",'OpenOrCreate','Write','None')
        $lock.Dispose()
        if (Test-Path $manifest) {
            & $candidate --p1-release-verify
            if ($LASTEXITCODE) { throw 'Previous release verification failed; do not overwrite.' }
            $id = (Get-Content $manifest)[1].Substring(7,16)
            $names = 'p1-release-cohort.manifest','p1-release-cohort.sig','p1-release-staging.manifest',
                     'p1-release-staging.sig','p1-signing-fixture.bin','p1-signing-fixture.sig',
                     'p1-trial-p256-public.inc','yu-tvled-p1-trial.exe'
            foreach ($name in $names) {
                if (!(Test-Path "$q/$name") -or (Test-Path "$q/$name.cohort-$id")) { throw $name }
            }
            $moved = @()
            try {
                foreach ($name in $names) {
                    Rename-Item -LiteralPath "$q/$name" -NewName "$name.cohort-$id"
                    $moved += $name
                }
            } catch {
                foreach ($name in $moved) { Rename-Item -LiteralPath "$q/$name.cohort-$id" -NewName $name }
                throw
            }
        }
        $env:GIT_CONFIG_COUNT = '1'
        $env:GIT_CONFIG_KEY_0 = 'safe.directory'
        $env:GIT_CONFIG_VALUE_0 = $sdk.Replace('\','/')
        $env:FLUTTER_SUPPRESS_ANALYTICS = 'true'
        $env:DART_SUPPRESS_ANALYTICS = 'true'
        $env:PUB_CACHE = "$env:LOCALAPPDATA\Pub\Cache"
        $stamp = Get-Date -Format yyyyMMdd-HHmmss
        & $publisher -Cb1Master:(!$KodiReference) *>&1 | Tee-Object -FilePath "$q/p1-publish-$stamp.log"
    }
    if ($PackageOnly -or $PublishPackage) {
        [void][IO.Directory]::CreateDirectory("$root/dist")
        Save-Release 'dist'
    } else {
        & $candidate --p1-release-verify
        if ($LASTEXITCODE) { throw 'Local runtime verification failed.' }
        $app = (Resolve-Path 'FlyNarwhal-dvinfo/build/windows/x64/runner/Release/YUPlayer.exe').Path
        Write-Output "Development runtime: $app (not packaged)"
    }
} finally {
    if ($owned) { $mutex.ReleaseMutex() }
    $mutex.Dispose()
    Pop-Location
}
