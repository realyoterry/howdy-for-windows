<#
.SYNOPSIS  Downloads the ONNX models listed in models.json (YuNet, SFace, MiniFASNet).
.DESCRIPTION
  Verifies SHA-256 for existing and downloaded files when the manifest pins one. Unpinned downloads
  are allowed but loudly flagged; use -RequirePinned in CI and release installs.
#>
[CmdletBinding()]
param(
    [string]$Dest = (Join-Path $PSScriptRoot '..\models'),
    [string]$Manifest = (Join-Path $PSScriptRoot '..\models\models.json'),
    [switch]$RequirePinned,
    [switch]$SkipOptional
)
$ErrorActionPreference = 'Stop'
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
New-Item -ItemType Directory -Force -Path $Dest | Out-Null
$m = Get-Content -Raw $Manifest | ConvertFrom-Json
$failed = $false

foreach ($e in $m.models) {
    if ($SkipOptional -and -not $e.required) { continue }
    $out = Join-Path $Dest $e.file
    if ($RequirePinned -and -not $e.sha256) { throw "$($e.file) has no pinned sha256 in the manifest." }
    if (Test-Path $out) {
        if ($e.sha256) {
            $existingHash = (Get-FileHash $out -Algorithm SHA256).Hash.ToLowerInvariant()
            if ($existingHash -ne $e.sha256.ToLowerInvariant()) {
                throw "Existing $($e.file) does not match its pinned SHA-256: got $existingHash"
            }
        }
        Write-Host "[have] $($e.file)"
        continue
    }
    try {
        Write-Host "[get ] $($e.file)  <- $($e.url)"
        $tmp = "$out.download"
        Invoke-WebRequest $e.url -OutFile $tmp -UseBasicParsing
        $hash = (Get-FileHash $tmp -Algorithm SHA256).Hash.ToLowerInvariant()
        if ($e.sha256) {
            if ($hash -ne $e.sha256.ToLowerInvariant()) { Remove-Item $tmp -Force; throw "SHA-256 mismatch for $($e.file): got $hash" }
        } else {
            Write-Warning "$($e.file) is NOT hash-pinned. sha256 = $hash  (add it to models.json)"
        }
        Move-Item $tmp $out -Force
    } catch {
        if ($e.required) { Write-Error "Required model $($e.file) failed: $_"; $failed = $true }
        else { Write-Warning "Optional model $($e.file) unavailable ($_). Anti-spoof 'model' mode will not work; use 'motion' or 'off'." }
    }
}
if ($failed) { exit 1 }
