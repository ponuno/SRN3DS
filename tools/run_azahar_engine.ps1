#requires -Version 5.1
<#
.SYNOPSIS
  Run one installed NCCH in Azahar for a fixed budget, archive engine logs, stop it.
.DESCRIPTION
  This is the screenshot-free companion to tools/run_azahar.ps1.  The desktop
  window capture is unreliable on this host and PrintWindow can hang on a busy
  emulator, so this runner:
    - clears sdmc:/Skyrim_N3DS_*.log,
    - starts Azahar on the given .app path,
    - waits until the app exits or the budget expires,
    - copies stderr/mem/tesv logs to build_azahar/<stamp>-<name>/,
    - force-stops only the instance it started,
    - writes summary.txt with the probe/gate/StartMenu/Present/fault lines.
.PARAMETER App
  Installed NCCH (.app) path to boot.
.PARAMETER SdRoot
  Azahar virtual SD root. Default: %APPDATA%\Azahar\sdmc
.PARAMETER Name
  Evidence folder suffix.
.PARAMETER TimeoutSec
  Measurement budget in seconds. Default: 1200.
#>
param(
    [Parameter(Mandatory = $true)][string]$App,
    [string]$SdRoot = "",
    [string]$Name = "",
    [int]$TimeoutSec = 1200,
    [string]$Azahar = "C:\Program Files\Azahar\azahar.exe"
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
if (-not $SdRoot) { $SdRoot = Join-Path $env:APPDATA "Azahar\sdmc" }
if (-not $Name) { $Name = [IO.Path]::GetFileNameWithoutExtension($App) }
if (-not (Test-Path -LiteralPath $App)) { throw "App not found: $App" }
if (-not (Test-Path -LiteralPath $Azahar)) { throw "Azahar not found: $Azahar" }

$mutex = New-Object System.Threading.Mutex($false, "Global\SkyrimN3DS_AzaharRun")
$have = $false
try { $have = $mutex.WaitOne(0) } catch [System.Threading.AbandonedMutexException] { $have = $true }
if (-not $have) { throw "Another Azahar run holds Global\SkyrimN3DS_AzaharRun" }

$stamp = Get-Date -Format "yyyyMMdd-HHmmss"
$ev = Join-Path $root "build_azahar\$stamp-$Name"
New-Item -ItemType Directory -Force -Path $ev | Out-Null
$logNames = @("Skyrim_N3DS.log", "Skyrim_N3DS_stderr.log", "Skyrim_N3DS_mem.log",
              "Skyrim_N3DS_pilot.log", "Skyrim_N3DS_tesv.log", "Skyrim_N3DS_wd.log")
foreach ($f in $logNames) {
    $p = Join-Path $SdRoot $f
    if (Test-Path -LiteralPath $p) { Remove-Item -LiteralPath $p -Force }
}

$appHash = (Get-FileHash -LiteralPath $App -Algorithm SHA256).Hash.ToLower()
$proc = Start-Process -FilePath $Azahar -ArgumentList "`"$App`"" -PassThru
$start = Get-Date
Write-Host ("[{0}] started PID={1} app={2} sha256={3} budget={4}s" -f $start.ToString("HH:mm:ss"), $proc.Id, $App, $appHash, $TimeoutSec)

$deadline = $start.AddSeconds($TimeoutSec)
while ((Get-Date) -lt $deadline) {
    Start-Sleep -Seconds 5
    $proc.Refresh()
    if ($proc.HasExited) { break }
    # The engine writes Skyrim_N3DS_tesv.log at guest exit.  The Qt process
    # stays alive with the empty game window, so stop the budget early on this
    # unambiguous engine-exit marker instead of waiting for the GUI.
    if (Test-Path -LiteralPath (Join-Path $SdRoot "Skyrim_N3DS_tesv.log")) { break }
}
$stopped = Get-Date
if (-not $proc.HasExited) {
    $proc.Kill()
    Start-Sleep -Seconds 3
}
$proc.Refresh()

foreach ($f in $logNames) {
    $src = Join-Path $SdRoot $f
    if (Test-Path -LiteralPath $src) { Copy-Item -LiteralPath $src -Destination (Join-Path $ev $f) -Force }
}
$emuLog = Join-Path $env:APPDATA "Azahar\log\azahar_log.txt"
if (Test-Path -LiteralPath $emuLog) {
    Copy-Item -LiteralPath $emuLog -Destination (Join-Path $ev "azahar_log.txt") -Force
}
$stderr = Join-Path $ev "Skyrim_N3DS_stderr.log"
$tesv = Join-Path $ev "Skyrim_N3DS_tesv.log"
$mem = Join-Path $ev "Skyrim_N3DS_mem.log"

function Lines($path, $pattern, $last = 0) {
    if (-not (Test-Path -LiteralPath $path)) { return @() }
    $m = Select-String -Path $path -Pattern $pattern
    if ($last -gt 0) { $m = $m | Select-Object -Last $last }
    return @($m | ForEach-Object { $_.Line })
}
$probe = Lines $stderr '\[probe\]'
$gate = Lines $stderr 'MEASUREMENT ONLY|GetDeviceCaps|CreateDevice|Failed to initialize renderer|Hardware T&L'
$startMenu = @(Lines $stderr '\[menu\] enter 00876f60').Count
$present = Lines $stderr '\[d3d9\] Present' 3
$presentCount = @(Lines $stderr '\[d3d9\] Present').Count
$refusals = Lines $stderr 'D3D9 shader rejected|DrawIndexedPrimitive.*refus|draw refused' 10
$menustate = Lines $stderr '\[menustate\]' 1
$fault = Lines $stderr 'Guest fault|ExitProcess|\[messagebox\]' 5

$summary = @()
$summary += "app=$App"
$summary += "app_sha256=$appHash"
$summary += "start=$($start.ToString('o'))"
$summary += "stopped=$($stopped.ToString('o'))"
$summary += "budget_s=$TimeoutSec"
$summary += "exited_early=$($proc.HasExited)"
$summary += "stderr_bytes=$((Get-Item $stderr -ErrorAction SilentlyContinue).Length)"
$summary += "startmenu_00876f60_count=$startMenu"
$summary += "present_lines=$presentCount"
$summary += "probe_lines="
$summary += $probe
$summary += "gate_lines="
$summary += $gate
$summary += "last_present="
$summary += $present
$summary += "refusal_lines="
$summary += $refusals
$summary += "last_menustate="
$summary += $menustate
$summary += "fault_exit_lines="
$summary += $fault
$summary | Set-Content -LiteralPath (Join-Path $ev "summary.txt") -Encoding utf8

Write-Host "Evidence: $ev"
Write-Host "StartMenu=$startMenu present_lines=$presentCount"
$present | ForEach-Object { Write-Host "  $_" }
$menustate | ForEach-Object { Write-Host "  $_" }
$fault | ForEach-Object { Write-Host "  $_" }
exit 0
