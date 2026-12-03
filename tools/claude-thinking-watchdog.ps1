# Watchdog: flip stuck Claude thinking status files to done.
# Run every minute via Windows Task Scheduler:
#   Register-ScheduledTask ... -Trigger (New-ScheduledTaskTrigger -Once -At (Get-Date) `
#       -RepetitionInterval (New-TimeSpan -Minutes 1) -RepetitionDuration (New-TimeSpan -Days 3650))
#
# Why this exists: when routing through a third-party model gateway, the upstream
# may swallow stop_reason or close the stream early so Claude Code never fires
# Stop. The status file stays "thinking" forever; this script flips files older
# than -ThinkingTimeoutMinutes to "done". Idempotent.
#
# Note: hook 脚本 (claude-hook-status.ps1) 自带 piggyback 清理——每次事件触发
# 时顺手扫一遍。这个脚本是给「终端完全空闲、无新事件时也主动清理」的极端
# 场景准备的备用选项。一般用不上。
[CmdletBinding()]
param(
    [int]$ThinkingTimeoutMinutes = 5,
    [string]$StatusDir
)

$ErrorActionPreference = 'SilentlyContinue'

if (-not $StatusDir) {
    $configDir = $env:CLAUDE_CONFIG_DIR
    if (-not $configDir) { $configDir = Join-Path $env:USERPROFILE '.claude' }
    $StatusDir = Join-Path $configDir 'status'
}

if (-not (Test-Path $StatusDir)) { exit 0 }

$thresholdSeconds = $ThinkingTimeoutMinutes * 60
$now = [DateTimeOffset]::UtcNow.ToUnixTimeSeconds()

function Test-ProcessAlive([int]$ProcessId) {
    if ($ProcessId -le 0) { return $true }
    try {
        $proc = [System.Diagnostics.Process]::GetProcessById($ProcessId)
        return -not $proc.HasExited
    } catch {
        return $false
    }
}

$flipped = 0
$deleted = 0
Get-ChildItem -Path $StatusDir -Filter '*.json' -File | ForEach-Object {
    $path = $_.FullName
    $raw = Get-Content -Path $path -Raw -ErrorAction SilentlyContinue
    if (-not $raw) { return }
    $obj = $null
    try { $obj = $raw | ConvertFrom-Json -ErrorAction Stop } catch { return }
    if (($now - [int]$obj.updated_at) -le $thresholdSeconds) { return }

    $ownerPid = 0
    if ($obj.pid) { $ownerPid = [int]$obj.pid }

    if ($ownerPid -gt 0 -and -not (Test-ProcessAlive $ownerPid)) {
        Remove-Item -Path $path -Force -ErrorAction SilentlyContinue
        $deleted++
        return
    }

    if ($obj.status -ne 'thinking') { return }

    $newRecord = [ordered]@{
        session_id    = $obj.session_id
        status        = 'done'
        updated_at    = $now
        cwd           = $obj.cwd
        error_type    = $obj.error_type
        pid           = $ownerPid
        watchdog_flip = $true
    }
    ($newRecord | ConvertTo-Json -Compress) | Set-Content -Path $path -Encoding utf8 -NoNewline
    $flipped++
}

Write-Verbose "watchdog: flipped=$flipped deleted=$deleted"
exit 0