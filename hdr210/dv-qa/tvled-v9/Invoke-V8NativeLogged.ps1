# Windows PowerShell 5.1 native stderr is surfaced as ErrorRecord when redirected.
# Localize that adapter behavior; never treat nonzero native exit as success.
function Invoke-V8NativeLogged {
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$File,
        [string[]]$Arguments=@(),
        [string]$LogPath=''
    )
    $cmd=Get-Command -Name $File -CommandType Application -ErrorAction Stop|Select-Object -First 1
    $recordedPath=$cmd.Source
    $oldPreference=$ErrorActionPreference
    $oldExit=Get-Variable -Name LASTEXITCODE -Scope Global -ErrorAction SilentlyContinue
    $previousExit=if($oldExit){$oldExit.Value}else{$null}
    $global:LASTEXITCODE=$null
    $oldNative=Get-Variable -Name PSNativeCommandUseErrorActionPreference -ErrorAction SilentlyContinue
    # Only the invocation/pipeline is allowed to emit stderr as diagnostics.
    # Do not suppress a real nonzero process exit code, or change caller prefs.
    try {
        $ErrorActionPreference='Continue'
        if($null -ne $oldNative){$local:PSNativeCommandUseErrorActionPreference=$false}
        & $recordedPath @Arguments 2>&1 | ForEach-Object {
            if($_ -is [System.Management.Automation.ErrorRecord]){$_.Exception.Message}
            else{[string]$_}
        } | ForEach-Object {
            $line=[string]$_
            if($LogPath){Add-Content -LiteralPath $LogPath -Value $line -Encoding UTF8 -ErrorAction Stop}
            Write-Host $line
        }
        $code=$global:LASTEXITCODE
    } finally {
        $ErrorActionPreference=$oldPreference
        if($oldExit){$global:LASTEXITCODE=$previousExit}
        else{Remove-Variable -Name LASTEXITCODE -Scope Global -ErrorAction SilentlyContinue}
    }
    if($null -eq $code){throw "Native process did not return an exit code: $File"}
    if([int]$code -ne 0){throw "Native process failed (rc=$code): $File"}
}
