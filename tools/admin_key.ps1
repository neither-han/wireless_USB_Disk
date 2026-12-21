# Run interactively on the machine that built the installed firmware.
param([string]$DeviceId)
$ErrorActionPreference = 'Stop'
if ([Console]::IsOutputRedirected -or [Console]::IsInputRedirected) {
    throw 'Use a local interactive terminal without output redirection.'
}
if (!$DeviceId) {
    $devices = @(Get-PnpDevice -PresentOnly -Class USB | Where-Object {
        $_.InstanceId -match '^USB\\VID_303A&PID_4002\\[0-9A-F]{12}$'
    })
    if ($devices.Count -ne 1) { throw 'Specify the 12-digit USB serial as -DeviceId.' }
    $DeviceId = $devices[0].InstanceId.Split('\')[-1]
}
if ($DeviceId -notmatch '^[0-9a-fA-F]{12}$') { throw 'Invalid USB serial.' }
$base = if ($PSScriptRoot) { Split-Path -Parent $PSScriptRoot } else { (Get-Location).Path }
$seed = [IO.File]::ReadAllText((Join-Path $base '.local\seed')).Trim()
if ($seed -cnotmatch '^[0-9a-f]{64}$') { throw 'Invalid provisioning seed.' }
$sha = [Security.Cryptography.SHA256]::Create()
try {
    $bytes = [Text.Encoding]::ASCII.GetBytes("$seed/ADMIN/$($DeviceId.ToUpperInvariant())")
    $hex = [BitConverter]::ToString($sha.ComputeHash($bytes)).Replace('-', '').ToLowerInvariant()
    [Console]::WriteLine('Admin key: ' + $hex.Substring(0,24))
} finally {
    $sha.Dispose()
}
