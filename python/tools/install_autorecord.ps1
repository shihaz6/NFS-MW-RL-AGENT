# Installs (or removes) a per-user logon task that keeps the lap recorder running, hidden.
#   powershell -ExecutionPolicy Bypass -File tools\install_autorecord.ps1            # install + start now
#   powershell -ExecutionPolicy Bypass -File tools\install_autorecord.ps1 -Remove    # uninstall
param([switch]$Remove)
$ErrorActionPreference = 'Stop'
$name = 'NFSRL-AutoRecord'
$py   = Join-Path $PSScriptRoot '..\.venv\Scripts\pythonw.exe' | Resolve-Path
$tool = Join-Path $PSScriptRoot 'auto_record.py' | Resolve-Path
$work = Split-Path $tool -Parent | Split-Path -Parent

if ($Remove) {
    Stop-ScheduledTask -TaskName $name -ErrorAction SilentlyContinue
    Unregister-ScheduledTask -TaskName $name -Confirm:$false -ErrorAction SilentlyContinue
    Write-Host "removed $name"; return
}

$action   = New-ScheduledTaskAction -Execute $py.Path -Argument "`"$($tool.Path)`"" -WorkingDirectory $work
$trigger  = New-ScheduledTaskTrigger -AtLogOn -User $env:USERNAME
$settings = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries `
    -MultipleInstances IgnoreNew -RestartCount 999 -RestartInterval (New-TimeSpan -Minutes 1) `
    -ExecutionTimeLimit ([TimeSpan]::Zero)
Register-ScheduledTask -TaskName $name -Action $action -Trigger $trigger -Settings $settings `
    -Description 'Records laps from NFSMW for RL training' -Force | Out-Null
Start-ScheduledTask -TaskName $name
Write-Host "installed and started $name (runs at every logon)"
