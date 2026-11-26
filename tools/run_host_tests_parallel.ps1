#requires -Version 5.1
<#
.SYNOPSIS
  Run the host suite in parallel shards, then the Python tests once.

.DESCRIPTION
  Discovers the test list with tools/run_host_tests.ps1 -ListTests, runs the
  fixed-path serial targets first, then balances the remaining C targets over
  N child runners (each with -SkipPython) and runs the Python block once
  alongside that parallel phase.  PASS/FAIL/DIAG semantics are exactly the
  runner's: a child exit 1 means a failed target, exit 2 means only the known
  diagnostic fault.  Any failed target makes this script exit 1.

  Tests that share fixed global state are kept out of the parallel shards and
  run serially first:
    * tesv_slice, tesv_slice_cube_probe - both drive the retail E:\skyr\TESV.exe
      and seed %APPDATA%\Azahar\sdmc\Skyrim INIs; keep their heavy guest runs
      from overlapping.
    * tests/ir_container_test.py and tests/ir_container_growth_test.py share
      the fixed build_ir_container directory.  They are Python tests and run
      exactly once via -PythonOnly, alongside the C shards (no C target writes
      that directory); the Python tests stay sequential with each other.
  The d3d9_capture/back_buffer_lockable capture smokes use relative basenames
  ("."), which run_host_tests.ps1 maps to a per-test run_<name>_<pid> directory,
  so they do not collide and stay parallel.

.PARAMETER Jobs
  Number of parallel shards (alias -Shards).  Default 4.  -Jobs 1 runs one
  sequential shard containing every C target.
.PARAMETER Only
  Restrict to the named tests (comma separated or repeated).  Ignored names are
  an error, as in run_host_tests.ps1.
.PARAMETER TimingsPath
  Per-test wall-time cache used to balance the shards.  Defaults to
  E:\host_objcache\host_test_times.json (or build_host_test_times.json).
.PARAMETER SkipPython
  Do not run the Python block at all.
.EXAMPLE
  powershell -ExecutionPolicy Bypass -File tools\run_host_tests_parallel.ps1 `
    -Jobs 4 -TesvSliceGen E:\Skyrim_N3DS_build\live_arm_check2\gen `
    -TesvIrc F:\Skyrim\ir\tesv.irc -OutDir E:\host_parallel
#>
param(
    [Alias('Shards')][int]$Jobs = 4,
    [string[]]$Only = @(),
    [string]$Python = "",
    [string]$TesvSliceGen = "",
    [string]$TesvIrc = "",
    [string]$TesvExe = "E:\skyr\TESV.exe",
    [string]$OutDir = "",
    [switch]$Sanitize,
    [switch]$AllowDiagnosticFault,
    [switch]$SkipPython,
    [int]$TestTimeoutSec = 300,
    [string]$TimingsPath = "",
    [string[]]$SerialTests = @("tesv_slice", "tesv_slice_cube_probe")
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$runner = Join-Path $PSScriptRoot "run_host_tests.ps1"
$psExe = (Get-Process -Id $PID).Path
$stamp = Get-Date -Format "yyyyMMdd-HHmmss"
$jobs = [Math]::Max(1, $Jobs)

if (-not $OutDir) {
    $OutDir = if (Test-Path "E:\") { "E:\host_parallel" } else { Join-Path $root "build_host_parallel" }
}
if (-not [System.IO.Path]::IsPathRooted($OutDir)) { $OutDir = Join-Path (Get-Location).Path $OutDir }
$outRoot = [System.IO.Path]::GetFullPath($OutDir)
$runRoot = Join-Path $outRoot "run_$stamp"
New-Item -ItemType Directory -Force -Path $runRoot | Out-Null

if (-not $TimingsPath) {
    $TimingsPath = if (Test-Path "E:\") { "E:\host_objcache\host_test_times.json" }
                   else { Join-Path $root "build_host_test_times.json" }
}
$TimingsPath = [System.IO.Path]::GetFullPath($TimingsPath)

function Quote-Arg([string]$s) {
    if ($s -match '[\s"]') { return '"' + ($s -replace '"', '\"') + '"' }
    return $s
}

function Write-AgentLog([string]$text) {
    Write-Host ("[{0}] {1}" -f (Get-Date -Format "HH:mm:ss"), $text)
}

function Get-TestWeight([string]$name) {
    if ($script:timings.ContainsKey($name)) { return [double]$script:timings[$name] }
    switch -Wildcard ($name) {
        'pilot_*'            { return 20.0 }
        'menu_pipeline_e2e'  { return 12.0 }
        'menu_swf_*'         { return 6.0 }
        'com*'               { return 7.0 }
        'device_*'           { return 5.0 }
        'texture_*'          { return 5.0 }
        'cube_*'             { return 5.0 }
        'd3dx_*'             { return 5.0 }
        'render_*'           { return 5.0 }
        'tesv_*'             { return 8.0 }
        default              { return 3.0 }
    }
}

function Invoke-Child([string]$label, [string[]]$tests, [string]$childOut, [switch]$PythonOnly) {
    New-Item -ItemType Directory -Force -Path $childOut | Out-Null
    $stdout = Join-Path $childOut "stdout.log"
    $stderr = Join-Path $childOut "stderr.log"
    $parts = @("-NoProfile", "-ExecutionPolicy", "Bypass", "-File", $runner)
    if ($PythonOnly) {
        $parts += "-PythonOnly"
        if ($Python) { $parts += @("-Python", $Python) }
    } else {
        $parts += @("-Only", ($tests -join ','), "-SkipPython")
        if ($TesvSliceGen) { $parts += @("-TesvSliceGen", $TesvSliceGen) }
        if ($TesvIrc) { $parts += @("-TesvIrc", $TesvIrc) }
        if ($TesvExe) { $parts += @("-TesvExe", $TesvExe) }
    }
    $parts += @("-OutDir", $childOut, "-TestTimeoutSec", "$TestTimeoutSec")
    if ($Sanitize) { $parts += "-Sanitize" }
    # The child must agree with the parent about the known tesv_slice diagnostic,
    # otherwise it prints "Failing because..." and exits 2 on a run we accept.
    if ($AllowDiagnosticFault) { $parts += "-AllowDiagnosticFault" }
    $argText = ($parts | ForEach-Object { Quote-Arg $_ }) -join ' '
    $proc = Start-Process -FilePath $psExe -ArgumentList $argText -PassThru `
        -RedirectStandardOutput $stdout -RedirectStandardError $stderr -WindowStyle Hidden
    return [pscustomobject]@{
        Label = $label; Tests = $tests; OutDir = $childOut
        StdOut = $stdout; StdErr = $stderr; Proc = $proc
        Seconds = 0.0; ExitCode = $null; Text = ""
    }
}

function Read-SharedText([string]$path) {
    # Start-Process -RedirectStandardOutput keeps the file handle open until its
    # asynchronous copy finishes; HasExited can be true just before that.  Open
    # with ReadWrite sharing and retry instead of failing the whole run.
    for ($i = 0; $i -lt 50; ++$i) {
        try {
            $fs = [System.IO.File]::Open($path, [System.IO.FileMode]::Open,
                [System.IO.FileAccess]::Read, [System.IO.FileShare]::ReadWrite)
            try {
                $sr = New-Object System.IO.StreamReader($fs)
                return $sr.ReadToEnd()
            } finally { $fs.Dispose() }
        } catch [System.IO.IOException] {
            Start-Sleep -Milliseconds 100
        }
    }
    return [System.IO.File]::ReadAllText($path)
}

function Complete-Child($child) {
    $child.Seconds = [Math]::Round($child.Seconds, 1)
    $child.ExitCode = $child.Proc.ExitCode
    $child.Text = ""
    if (Test-Path $child.StdOut) {
        $child.Text = Read-SharedText $child.StdOut
    }
    return $child
}

function Get-ChildSummary($child) {
    $m = [regex]::Match($child.Text, 'Summary: (\d+) passed, (\d+) diagnostic, (\d+) failed')
    $failedNames = @()
    $diagNames = @()
    $fm = [regex]::Match($child.Text, '(?m)^\[[0-9:]{8}\] Failed: (.+)$')
    if ($fm.Success) { $failedNames = @($fm.Groups[1].Value -split ',\s*' | Where-Object { $_ }) }
    $dm = [regex]::Match($child.Text, '(?m)^\[[0-9:]{8}\] Diagnostic \(not PASS\): (.+)$')
    if ($dm.Success) { $diagNames = @($dm.Groups[1].Value -split ',\s*' | Where-Object { $_ }) }
    if (-not $m.Success) {
        # A child that died before Summary still has to name what it was doing.
        foreach ($line in ($child.Text -split "`r?`n")) {
            if ($line -match 'COMPILE FAIL: (\S+)') { $failedNames += $Matches[1] }
            elseif ($line -match 'HOST FAIL: (\S+)') { $failedNames += $Matches[1] }
        }
        if ($failedNames.Count -eq 0) { $failedNames = @("<shard $($child.Label) crashed: exit $($child.ExitCode)>") }
        return [pscustomobject]@{ Passed = 0; Diagnostic = 0; Failed = $failedNames.Count; FailedNames = $failedNames; DiagNames = @(); HasSummary = $false }
    }
    return [pscustomobject]@{
        Passed = [int]$m.Groups[1].Value
        Diagnostic = [int]$m.Groups[2].Value
        Failed = [int]$m.Groups[3].Value
        FailedNames = $failedNames
        DiagNames = $diagNames
        HasSummary = $true
    }
}

function Invoke-Phase {
    param([object[]]$PhaseShards, [switch]$WithPython)
    $started = @()
    foreach ($s in @($PhaseShards)) {
        if (-not $s) { continue }
        $childOut = Join-Path $runRoot ("{0}_{1}" -f $s.Label, $stamp)
        $child = Invoke-Child $s.Label $s.Tests $childOut
        $child | Add-Member -NotePropertyName Watch -NotePropertyValue ([System.Diagnostics.Stopwatch]::StartNew())
        Write-AgentLog ("{0}: {1} tests -> {2}" -f $s.Label, $s.Tests.Count, $childOut)
        $started += $child
    }
    if ($WithPython) {
        # Python shares only the fixed build_ir_container directory with other
        # Python tests (never with a C target), so one instance may overlap the
        # C shards.  It still runs exactly once.
        $pyOut = Join-Path $runRoot "python_$stamp"
        $pyChild = Invoke-Child "python" @() $pyOut -PythonOnly
        $pyChild | Add-Member -NotePropertyName Watch -NotePropertyValue ([System.Diagnostics.Stopwatch]::StartNew())
        $started += $pyChild
    }
    if ($started.Count -eq 0) { return }

    $pending = @($started)
    while ($pending.Count -gt 0) {
        Start-Sleep -Milliseconds 300
        foreach ($child in @($pending)) {
            if (-not $child.Proc.HasExited) { continue }
            $child.Watch.Stop()
            $child.Seconds = $child.Watch.Elapsed.TotalSeconds
            $null = Complete-Child $child
            if ($child.Label -eq "python" -and (Test-Path $child.StdOut)) {
                Get-Content -LiteralPath $child.StdOut | ForEach-Object { Write-Host "  $_" }
            }
            $summary = Get-ChildSummary $child
            $script:passedTotal += $summary.Passed
            $script:failedAll += @($summary.FailedNames)
            $script:diagAll += @($summary.DiagNames)
            $script:shardReports += [pscustomobject]@{ Label = $child.Label; Seconds = $child.Seconds; Summary = $summary; Child = $child }
            $warn = if ($summary.Failed -gt 0) { "FAIL: $($summary.FailedNames -join ', ')" }
                    elseif ($child.ExitCode -eq 2) { "DIAG: $($summary.DiagNames -join ', ')" }
                    else { "ok" }
            Write-AgentLog ("{0} done in {1:N1}s: {2} passed, {3} diagnostic, {4} failed [{5}]" -f `
                $child.Label, $child.Seconds, $summary.Passed, $summary.Diagnostic, $summary.Failed, $warn)
            $pending = @($pending | Where-Object { $_ -ne $child })
        }
    }
}

# ---------------------------------------------------------------- timings
$script:timings = @{}
if (Test-Path $TimingsPath) {
    try {
        $json = Get-Content -Raw -LiteralPath $TimingsPath | ConvertFrom-Json
        foreach ($p in $json.PSObject.Properties) {
            $script:timings[$p.Name] = [double]$p.Value
        }
    } catch { Write-AgentLog "timings: ignoring unreadable $TimingsPath ($($_.Exception.Message))" }
}

# ---------------------------------------------------------------- discovery
$discover = @("-NoProfile", "-ExecutionPolicy", "Bypass", "-File", $runner,
              "-ListTests", "-OutDir", (Join-Path $runRoot "list"))
if ($TesvSliceGen) { $discover += @("-TesvSliceGen", $TesvSliceGen) }
if ($TesvIrc) { $discover += @("-TesvIrc", $TesvIrc) }
if ($TesvExe) { $discover += @("-TesvExe", $TesvExe) }
$discoverText = & $psExe @discover 2>&1
if ($LASTEXITCODE -ne 0) {
    $discoverText | Select-Object -Last 30 | ForEach-Object { Write-Host $_ }
    throw "test discovery failed (exit $LASTEXITCODE)"
}
$allTests = @()
foreach ($line in $discoverText) {
    if ("$line" -match '^TEST (.+)$') { $allTests += $Matches[1].Trim() }
}
if ($allTests.Count -eq 0) { throw "test discovery returned no tests" }

if ($Only.Count -gt 0) {
    $wanted = @($Only | ForEach-Object { $_ -split ',' } | Where-Object { $_ })
    $missing = @($wanted | Where-Object { $allTests -notcontains $_ })
    if ($missing.Count -gt 0) { throw "Unknown test(s): $($missing -join ', ')" }
    $allTests = @($allTests | Where-Object { $wanted -contains $_ })
}

$serialSet = @($SerialTests | Where-Object { $_ })
$serial = @($allTests | Where-Object { $serialSet -contains $_ })
$parallelTests = @($allTests | Where-Object { $serialSet -notcontains $_ })

Write-AgentLog ("discovered {0} C tests; {1} serial ({2}); jobs={3}" -f `
    $allTests.Count, $serial.Count, (($serial -join ', ') -replace '^$','none'), $jobs)

# Cold compiles should not oversubscribe the machine: each shard gets a slice
# of the core count unless the caller set HOST_CLANG_JOBS explicitly.
if (-not $env:HOST_CLANG_JOBS) {
    $env:HOST_CLANG_JOBS = "$([Math]::Max(1, [Math]::Floor([Environment]::ProcessorCount / [Math]::Max(1, $jobs))))"
}
Write-AgentLog "HOST_CLANG_JOBS=$env:HOST_CLANG_JOBS per shard"

$totalWatch = [System.Diagnostics.Stopwatch]::StartNew()
$script:passedTotal = 0
$script:failedAll = @()
$script:diagAll = @()
$script:shardReports = @()

# ---------------------------------------------------------------- C targets
$shards = @()
if ($jobs -le 1) {
    $shards += [pscustomobject]@{ Label = "shard-1"; Tests = $allTests }
} else {
    if ($serial.Count -gt 0) { $shards += [pscustomobject]@{ Label = "serial"; Tests = $serial } }
    $bins = @()
    for ($i = 1; $i -le $jobs; ++$i) {
        $bins += [pscustomobject]@{ Label = "shard-$i"; Tests = @(); Load = 0.0 }
    }
    foreach ($name in ($parallelTests | Sort-Object -Property @{ Expression = { Get-TestWeight $_ } } -Descending)) {
        $bin = $bins | Sort-Object -Property Load | Select-Object -First 1
        $bin.Tests = @($bin.Tests + $name)
        $bin.Load += (Get-TestWeight $name)
    }
    foreach ($bin in $bins) {
        if ($bin.Tests.Count -gt 0) { $shards += [pscustomobject]@{ Label = $bin.Label; Tests = $bin.Tests } }
    }
}

$serialShards = @()
$workShards = @()
if ($jobs -le 1) {
    $workShards = @($shards)
} else {
    # Fixed-path tests must not overlap the parallel shards at all.
    $serialShards = @($shards | Where-Object { $_.Label -eq "serial" })
    $workShards = @($shards | Where-Object { $_.Label -ne "serial" })
}
if ($serialShards.Count -gt 0) { Invoke-Phase $serialShards }
Invoke-Phase $workShards -WithPython:(-not $SkipPython)

# ---------------------------------------------------------------- report
$totalWatch.Stop()
$timingsSeen = @{}
foreach ($rep in $shardReports) {
    # A failed/timed-out target's elapsed time is the failure, not its cost.
    if ($rep.Summary.Failed -gt 0) { continue }
    foreach ($m in [regex]::Matches($rep.Child.Text, '(?m)^\[[0-9:]{8}\] TIME (\S+) ([\d.]+)\s*$')) {
        $timingsSeen[$m.Groups[1].Value] = [double]$m.Groups[2].Value
    }
}
foreach ($k in $timingsSeen.Keys) { $script:timings[$k] = $timingsSeen[$k] }
if ($timingsSeen.Count -gt 0) {
    try {
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $TimingsPath) | Out-Null
        $tmp = "$TimingsPath.tmp.$PID"
        $script:timings | ConvertTo-Json | Set-Content -LiteralPath $tmp -Encoding utf8
        Move-Item -LiteralPath $tmp -Destination $TimingsPath -Force
    } catch { Write-AgentLog "timings: could not write $TimingsPath ($($_.Exception.Message))" }
}

Write-AgentLog ("Summary: {0} passed, {1} diagnostic, {2} failed in {3:N1}s ({4} shards)" -f `
    $passedTotal, $diagAll.Count, $failedAll.Count, $totalWatch.Elapsed.TotalSeconds, $jobs)
foreach ($rep in $shardReports) {
    Write-AgentLog ("  {0,-9} {1,7:N1}s  {2} passed, {3} diagnostic, {4} failed" -f `
        $rep.Label, $rep.Seconds, $rep.Summary.Passed, $rep.Summary.Diagnostic, $rep.Summary.Failed)
}
if ($diagAll.Count -gt 0) { Write-AgentLog ("Diagnostic (not PASS): " + ($diagAll -join ", ")) }

if ($failedAll.Count -gt 0) {
    Write-AgentLog ("Failed: " + ($failedAll -join ", "))
    # Show the failing test's own output, not just its name.
    $names = @($failedAll | Where-Object { $_ -notmatch '^<shard ' })
    foreach ($rep in $shardReports) {
        if ($names.Count -eq 0 -or @($rep.Summary.FailedNames | Where-Object { $_ -in $names }).Count -gt 0) {
            $tail = @($rep.Child.Text -split "`r?`n" | Where-Object { $_ -match 'COMPILE FAIL|HOST FAIL|FAILED|assert|TIMEOUT' } | Select-Object -Last 15)
            if ($tail.Count -gt 0) {
                Write-AgentLog ("  [{0}]" -f $rep.Label)
                foreach ($line in $tail) { Write-Host "    $line" }
            }
            Write-AgentLog ("  full log: {0}" -f $rep.Child.OutDir)
        }
    }
    exit 1
}
if ($diagAll.Count -gt 0 -and -not $AllowDiagnosticFault) {
    Write-AgentLog "Failing because a diagnostic fault was produced without -AllowDiagnosticFault"
    exit 2
}
exit 0
