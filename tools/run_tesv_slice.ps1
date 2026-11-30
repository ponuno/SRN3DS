#requires -Version 5.1
<#
.SYNOPSIS
  Run an already built host TESV slice and stop on the first interesting marker.
.DESCRIPTION
  The full boot takes 10-20 minutes and the interesting events (first draw,
  first texture publication, guest fault, decode boundary, watchdog dump) all
  happen much later.  Waiting for a fixed timeout therefore wastes most of the
  wall clock.

  This runner
    * redirects stdout/stderr natively (Start-Process), so PowerShell never
      parses the ~10^6 log lines through a pipeline;
    * polls the log for -StopAfter and kills the guest as soon as it appears
      (plus -GraceMs so the lines around the marker are flushed);
    * keeps every run in its own <Name>_<stamp>.{out,err}.log, so several
      configurations can run in parallel from the same directory;
    * enables N3DS_D3D9_QUIET (repeated refusals printed a few times each)
      unless the caller overrides it.

  It never builds anything: pass -RunDir pointing at a directory that already
  contains tesv_slice.exe and the run-time INIs (the run_tesv_slice_<pid>
  directory produced by tools/run_host_tests.ps1 -Only tesv_slice).
.EXAMPLE
  powershell -File tools\run_tesv_slice.ps1 `
      -RunDir C:\SkyrimN3DS_build\host_vblock\run_tesv_slice_6560 -Name draw
.EXAMPLE
  # Two configurations in parallel, each with its own log
  powershell -File tools\run_tesv_slice.ps1 -RunDir $r -Name a -SetEnv TESV_D3D9_SM3_GATE_PROBE=0
  powershell -File tools\run_tesv_slice.ps1 -RunDir $r -Name b -SetEnv TESV_D3D9_SM3_GATE_PROBE=1
#>
param(
    [Parameter(Mandatory = $true)][string]$RunDir,
    [string]$TesvExe = 'C:\skyr\TESV.exe',
    [string]$TesvRoot = 'C:\SkyrimN3DS_build\harness_skyrim',
    [uint64]$Budget = 167772160,
    [uint64]$Steps = 2000000000,
    [string]$StopAfter = '^\[d3d9\] DrawPrimitive:|DrawIndexedPrimitive|Guest fault|decode boundary|\[hang\]',
    [int]$MaxSec = 2400,
    [int]$GraceMs = 1500,
    [int]$QuietLog = 4,
    # Extra environment entries as "NAME=VALUE[,...]"; a string array survives
    # `powershell -File` (a hashtable argument does not).
    [string[]]$SetEnv = @(),
    [string]$Name = 'run'
)
$ErrorActionPreference = 'Continue'
$exe = Join-Path $RunDir 'tesv_slice.exe'
if (-not (Test-Path -LiteralPath $exe)) { throw "no tesv_slice.exe in $RunDir" }

$stamp = Get-Date -Format 'HHmmss'
$out = Join-Path $RunDir ("{0}_{1}.out.log" -f $Name, $stamp)
$err = Join-Path $RunDir ("{0}_{1}.err.log" -f $Name, $stamp)

# Same probe set as the documented deep run (docs/HANDOFF_NEXT.md).
$env:N3DS_VCLOCK = '1'
$env:TESV_MEMPROBE = '1'
$env:TESV_D3D9_CAPS_PROBE = '1'
$env:TESV_D3D9_SM3_GATE_PROBE = '1'
$env:TESV_D3D9_HDR_LDR_FALLBACK = '1'
$env:TESV_D3D9_DEPTH_PAIR_PROBE = '1'
$env:TESV_D3D9_BUDGET_MB = '92'
$env:TESV_FORCE_MENU = '1'
$env:TESV_NATIVE_REG_GUARD = '1'
$env:N3DS_IRC_PATH = 'C:\SkyrimN3DS_build\ir_container\tesv.irc'
if (-not $env:TESV_FAULT_REGS) { $env:TESV_FAULT_REGS = '1' }
# Repeated refusals are printed a few times each; -QuietLog 0 keeps the full log.
$env:N3DS_D3D9_QUIET = "$QuietLog"
foreach ($kv in $SetEnv) {
    $i = $kv.IndexOf('=')
    if ($i -lt 1) { throw "-Set expects NAME=VALUE, got '$kv'" }
    Set-Item -Path ("Env:\" + $kv.Substring(0, $i)) -Value $kv.Substring($i + 1)
}

$sw = [System.Diagnostics.Stopwatch]::StartNew()
$p = Start-Process -FilePath $exe -WorkingDirectory $RunDir `
    -ArgumentList @($TesvExe, $TesvRoot, "$Steps", "$Budget") `
    -RedirectStandardOutput $out -RedirectStandardError $err -PassThru -NoNewWindow
Write-Host "[run] pid=$($p.Id) name=$Name out=$out err=$err"

$hit = $null
while (-not $p.HasExited) {
    if ($sw.Elapsed.TotalSeconds -ge $MaxSec) {
        Write-Host "[run] TIMEOUT after ${MaxSec}s, killing"
        try { $p.Kill() } catch { }
        break
    }
    Start-Sleep -Milliseconds 300
    if (-not $hit) {
        foreach ($f in @($out, $err)) {
            if ((Test-Path -LiteralPath $f) -and
                (Select-String -Path $f -Pattern $StopAfter -Quiet -CaseSensitive -ErrorAction SilentlyContinue)) {
                $hit = Get-Date
                break
            }
        }
    }
    if ($hit -and ((Get-Date) - $hit).TotalMilliseconds -ge $GraceMs) {
        Write-Host "[run] marker seen, stopping after grace"
        try { $p.Kill() } catch { }
        break
    }
}
try { $p.WaitForExit(5000) | Out-Null } catch { }
$sw.Stop()

function Count-Lines([string]$path, [string]$pattern) {
    if (-not (Test-Path -LiteralPath $path)) { return 0 }
    return (Select-String -Path $path -Pattern $pattern -AllMatches | Measure-Object).Count
}
$counters = [ordered]@{
    frames           = 0
    draws            = 0
    draw_refusals    = 0
    published        = Count-Lines $err 'published texture'
    faults           = Count-Lines $err 'Guest fault'
    clear_refusals   = Count-Lines $err 'Clear:'
    viewport_refusal = Count-Lines $err 'SetViewport:'
    quiet_suppressed = 0
}
# The bridge prints "[d3d9] Present: frame=N draws=D refused=R" for the first
# frames and every 100th; that line is the only honest frame/draw count, because
# successful BeginScene/Present/draw calls log nothing.
$frame = Select-String -Path $err -Pattern 'Present: frame=(\d+) draws=(\d+) refused=(\d+)' -AllMatches -ErrorAction SilentlyContinue
if ($frame) {
    $m = $frame[-1].Matches[0]
    $counters.frames = [uint64]$m.Groups[1].Value
    $counters.draws = [uint64]$m.Groups[2].Value
    $counters.draw_refusals = [uint64]$m.Groups[3].Value
}
$quiet = Select-String -Path $err -Pattern 'quiet: (\d+) repeated diagnostics suppressed' -AllMatches -ErrorAction SilentlyContinue
if ($quiet) { $counters.quiet_suppressed = [uint64]$quiet[-1].Matches[0].Groups[1].Value }
Write-Host ("[run] elapsed {0:N1}s {1}" -f $sw.Elapsed.TotalSeconds,
    (($counters.GetEnumerator() | ForEach-Object { "$($_.Key)=$($_.Value)" }) -join ' '))
$size = 0
if (Test-Path -LiteralPath $err) { $size = (Get-Item -LiteralPath $err).Length }
Write-Host ("[run] log {0} ({1:N1} MB)" -f $err, ($size / 1MB))

$m = Select-String -Path $err -Pattern 'published texture|\[tex-bind\]|DrawPrimitive|DrawIndexedPrimitive|Guest fault|decode boundary|\[hang\]' `
    -ErrorAction SilentlyContinue | Select-Object -First 12
if ($m) { Write-Host "--- $err"; $m | ForEach-Object { Write-Host ("  " + $_.Line) } }


