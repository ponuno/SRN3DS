#requires -Version 5.1
<#
.SYNOPSIS
  Host cell-load replay with an explicit guest memory budget.
.DESCRIPTION
  This is the device-like cell runner used for the fast cell harness.  It keeps
  the devlike probe set (shader-skip OFF, 32 MiB D3D pool, memprobe, fault regs,
  PC ring/hist) and exposes the fourth tesv_slice argument, the guest budget in
  bytes, so a memory-driven fault can be separated from a pure null bug.

  The engine reads Documents\My Games\Skyrim\Skyrim.INI under -TesvRoot.  For a
  Riverwood cell replay that INI needs:

    [General]
    sIntroSequence=
    bPreloadIntroSequence=0
    sStartingCell=RiverwoodSleepingGiantInn
    [Archive]
    sResourceArchiveList=Skyrim - Misc.bsa, ... (7 archives)
    sResourceArchiveList2=Skyrim - Voices.bsa, Skyrim - VoicesExtra.bsa

  No cell or visual result is claimed from host lines; a real cell still needs
  the device.  The host heap is not the device's 96 MiB OS heap area.
.EXAMPLE
  powershell -File tools\run_cell_probe_budget.ps1 `
    -RunDir E:\Skyrim_N3DS_build\host_cell\run -TesvExe E:\harness_skyrim\TESV.exe `
    -TesvRoot E:\harness_skyrim -Budget 536870912 -MaxSec 1200 `
    -Log C:\Users\me\cell_512m
#>
param(
    [Parameter(Mandatory = $true)][string]$RunDir,
    [Parameter(Mandatory = $true)][string]$TesvExe,
    [Parameter(Mandatory = $true)][string]$TesvRoot,
    [uint64]$Budget = 167772160,
    [uint64]$Steps = 3000000000,
    [int]$MaxSec = 1200,
    [int]$GraceSec = 5,
    # Empty means "run until exit or MaxSec"; otherwise stop after this regex.
    [string]$StopAfter = '',
    [string]$Log = '',
    [string]$IrcPath = 'E:\census_ir2\ir_container\tesv.irc',
    [int]$D3d9BudgetMB = 32,
    [string[]]$SetEnv = @()
)
$ErrorActionPreference = 'Continue'

$exe = Join-Path $RunDir 'tesv_slice.exe'
if (-not (Test-Path -LiteralPath $exe)) { throw "no tesv_slice.exe in $RunDir" }
if (-not $Log) { $Log = Join-Path ([IO.Path]::GetTempPath()) ('cell_budget_' + (Get-Date -Format 'yyyyMMdd_HHmmss')) }
$out = "$Log.out.log"
$err = "$Log.err.log"
Remove-Item $out, $err -ErrorAction SilentlyContinue

# Same probe set as run_cell_probe_devlike.ps1 (device values, shader-skip off).
$env:N3DS_IRC_PATH = $IrcPath
$env:TESV_MEMPROBE = '1'
$env:TESV_D3D9_CAPS_PROBE = '1'
$env:TESV_D3D9_SM3_GATE_PROBE = '1'
$env:TESV_D3D9_HDR_LDR_FALLBACK = '1'
$env:TESV_D3D9_DEPTH_PAIR_PROBE = '1'
$env:TESV_D3D9_SHADER_SKIP_PROBE = '0'
$env:TESV_D3D9_BUDGET_MB = "$D3d9BudgetMB"
$env:TESV_CECDC0_SOURCE_FILL = '1'
$env:N3DS_D3D9_QUIET = '4'
$env:TESV_MENU_TRACE = '1'
$env:TESV_INI_TRACE = '1'
$env:N3DS_PC_RING = '1'
$env:N3DS_PC_HIST = '1'
$env:TESV_FAULT_REGS = '1'
Remove-Item Env:TESV_FORCE_MENU -ErrorAction SilentlyContinue
Remove-Item Env:TESV_NATIVE_REG_GUARD -ErrorAction SilentlyContinue
foreach ($kv in $SetEnv) {
    $i = $kv.IndexOf('=')
    if ($i -lt 1) { throw "-SetEnv expects NAME=VALUE, got '$kv'" }
    Set-Item -Path ("Env:\" + $kv.Substring(0, $i)) -Value $kv.Substring($i + 1)
}

$sw = [System.Diagnostics.Stopwatch]::StartNew()
$p = Start-Process -FilePath $exe -WorkingDirectory $RunDir `
    -ArgumentList @($TesvExe, $TesvRoot, "$Steps", "$Budget") `
    -RedirectStandardOutput $out -RedirectStandardError $err -PassThru -NoNewWindow
Write-Host "[run] pid=$($p.Id) budget=$Budget out=$out err=$err"

$hit = $null
while (-not $p.HasExited) {
    if ($sw.Elapsed.TotalSeconds -ge $MaxSec) {
        Write-Host "[run] TIMEOUT after ${MaxSec}s, killing"
        try { $p.Kill() } catch { }
        break
    }
    Start-Sleep -Milliseconds 400
    if ($StopAfter -and -not $hit -and (Test-Path -LiteralPath $err) -and
        (Select-String -Path $err -Pattern $StopAfter -Quiet -CaseSensitive -ErrorAction SilentlyContinue)) {
        $hit = Get-Date
        Write-Host "[run] marker '$StopAfter' seen at $([int]$sw.Elapsed.TotalSeconds)s"
    }
    if ($hit -and ((Get-Date) - $hit).TotalSeconds -ge $GraceSec) {
        Write-Host "[run] stopping after grace"
        try { $p.Kill() } catch { }
        break
    }
}
try { $p.WaitForExit(5000) | Out-Null } catch { }
Write-Host "[run] elapsed $([math]::Round($sw.Elapsed.TotalSeconds,1))s"
if (Test-Path -LiteralPath $err) {
    Select-String -Path $err -Pattern '\[menu\] gate|Guest fault|last_present|Present: frame=|cellprobe|004352d0' |
        Select-Object -Last 20 | ForEach-Object { $_.Line }
}
