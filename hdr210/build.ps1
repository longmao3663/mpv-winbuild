#requires -Version 7.0
[CmdletBinding()]
param(
    [ValidateSet('d3d11','vulkan')][string]$Backend = 'd3d11',
    [ValidateSet('staged','modernz-zh')][string]$Config = 'staged',
    [string]$SourceRoot,
    [string]$BuildRoot,
    [string]$Cache,
    [string]$HdrClip,
    [string]$SdrClip,
    [switch]$FetchSources,
    [switch]$RestoreDeps,
    [switch]$RestoreOnly,
    [string]$DependencyArchive,
    [string]$RepackageFrom,
    [string]$R2StandaloneArchive,
    [string]$R2StandaloneLock,
    [switch]$WithSdk,
    [string]$FlyLabelPatch
)
$ErrorActionPreference = 'Stop'
$arguments = @('-B', '-X', 'utf8', "$PSScriptRoot/build.py", '--backend', $Backend, '--config', $Config)
foreach ($entry in $PSBoundParameters.GetEnumerator()) {
    if ($entry.Key -in 'SourceRoot','BuildRoot','Cache','HdrClip','SdrClip','DependencyArchive','RepackageFrom','R2StandaloneArchive','R2StandaloneLock','FlyLabelPatch') {
        $arguments += @("--$($entry.Key.ToLowerInvariant())", $entry.Value)
    }
}
if ($WithSdk) { $arguments += '--withsdk' }
if ($FetchSources) { $arguments += '--fetch' }
if ($RestoreDeps) { $arguments += '--restoredeps' }
if ($RestoreOnly) { $arguments += '--restoreonly' }
python.exe @arguments
if ($LASTEXITCODE -ne 0) { throw "HDR210 build failed ($LASTEXITCODE)" }
