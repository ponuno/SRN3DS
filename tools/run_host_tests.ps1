#requires -Version 5.1
<#
.SYNOPSIS
  Build and run every host-side smoke test with clang + Windows runtime.
.DESCRIPTION
  Uses Visual Studio's Windows headers/libraries when installed, otherwise a
  MinGW clang toolchain. Each test is compiled into its own directory under build_host
  and executed from a clean run directory so fixtures do not leak into the
  repository. Returns a non-zero exit code if any test fails.
.PARAMETER Only
  Restrict to one or more test names (comma separated).
.PARAMETER TesvRoot
  Game-data root passed to tesv_slice (defaults to an available harness_skyrim).
.PARAMETER BuildOnly
  Compile selected tests without executing them.
.PARAMETER Sanitize
  Add -fsanitize=address,undefined where supported.
#>
param(
    [string[]]$Only = @(),
    [switch]$Sanitize,
    [string]$Python = "",
    [string]$PilotGen = $env:N3DS_PILOT_GEN,
    [string]$PilotDll = "C:\Windows\SysWOW64\D3DX9_42.dll",
    [string]$OutDir = "",
    [switch]$CleanOutDir,
    [string]$TesvSliceGen = "",
    [string]$TesvIrc = "",
    [string]$TesvExe = "",
    [string]$TesvRoot = "",
    [switch]$AllowDiagnosticFault,
    [switch]$SkipPython,
    [switch]$BuildOnly,
    [int]$TestTimeoutSec = 300
)

$ErrorActionPreference = "Continue"
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root
if (-not $TesvExe) {
    $TesvExe = @("E:\skyr\TESV.exe", "C:\skyr\TESV.exe") |
        Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
    if (-not $TesvExe) { $TesvExe = "E:\skyr\TESV.exe" }
}
if (-not $TesvRoot) {
    $TesvRoot = ""
    foreach ($candidate in @("E:\harness_skyrim", "C:\SkyrimN3DS_build\harness_skyrim")) {
        if ((Test-Path -LiteralPath $candidate) -and
            (Test-Path -LiteralPath (Join-Path $candidate "TESV.exe"))) {
            $TesvRoot = $candidate
            break
        }
    }
    if (-not $TesvRoot) { $TesvRoot = "." }
}
if (-not $TesvIrc) { $TesvIrc = $env:N3DS_IRC_PATH }
# Worktrees intentionally do not carry git-ignored staged inputs.  An external
# read-only directory can supply them without creating/modifying staged/* here.
$stagedRoot = if ($env:N3DS_STAGED_DIR) {
    $stagedCandidate = if ([System.IO.Path]::IsPathRooted($env:N3DS_STAGED_DIR)) {
        $env:N3DS_STAGED_DIR
    } else { Join-Path (Get-Location).Path $env:N3DS_STAGED_DIR }
    [System.IO.Path]::GetFullPath([string]$stagedCandidate)
} else { Join-Path $root "staged" }
if (-not (Test-Path -LiteralPath (Join-Path $stagedRoot "fpu.c"))) {
    Write-Host "[host] staged/fpu.c is absent; set N3DS_STAGED_DIR for slice/legacy tests"
}
$stagedFpu = Join-Path $stagedRoot "fpu.c"

$clangCandidates = @(
    "C:\Program Files\LLVM\bin\clang.exe",
    "C:\llvm-mingw\bin\clang.exe",
    "C:\msys64\ucrt64\bin\clang.exe",
    "C:\msys64\clang64\bin\clang.exe"
)
$clangCommand = Get-Command clang -ErrorAction SilentlyContinue
if ($clangCommand) { $clangCandidates += $clangCommand.Source }
$clang = $clangCandidates | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
if (-not $clang) { throw "clang not found (tried: $($clangCandidates -join ', '))" }
if (-not $env:CC) { $env:CC = $clang }
if (-not $env:TEX3DS) {
    $tex3ds = @("C:\devkitPro\tools\bin\tex3ds.exe",
                "C:\msys64\opt\devkitpro\tools\bin\tex3ds.exe") |
        Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
    if ($tex3ds) { $env:TEX3DS = $tex3ds }
}

$vsVarsCandidates = @(
    "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat",
    "C:\Program Files\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat",
    "C:\Program Files\Microsoft Visual Studio\17\Community\VC\Auxiliary\Build\vcvars64.bat",
    "C:\Program Files\Microsoft Visual Studio\17\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
)
$vsVars = $vsVarsCandidates | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
$script:usingMsvc = [bool]$vsVars
if ($script:usingMsvc) {
    # Import the MSVC environment once instead of calling vcvars64.bat per test.
    # Two concurrent vcvars invocations can deadlock, and each costs several seconds.
    $vsDump = & C:\Windows\System32\cmd.exe /c "call `"$vsVars`" >nul && set" 2>$null
    $vsEnv = @{}
    foreach ($line in $vsDump) {
        $i = $line.IndexOf('=')
        if ($i -gt 0) { $vsEnv[$line.Substring(0, $i)] = $line.Substring($i + 1) }
    }
    if (-not $vsEnv.ContainsKey('INCLUDE') -or -not $vsEnv.ContainsKey('LIB')) {
        throw "vcvars64.bat did not produce INCLUDE/LIB"
    }
    foreach ($k in $vsEnv.Keys) { Set-Item -Path "env:$k" -Value $vsEnv[$k] }
    $script:stackLinkFlag = "-Wl,/STACK:67108864"
} else {
    # MSYS2's MinGW clang carries its own Windows headers/import libraries. This
    # keeps the host suite usable without an administrator-only Visual Studio install.
    $clangDir = Split-Path -Parent $clang
    $env:Path = "$clangDir;$env:Path"
    $script:stackLinkFlag = "-Wl,--stack,67108864"
    Write-Host "[host] MSVC environment unavailable; using MinGW clang at $clang"
}

if (-not $Python) {
    $candidate = Join-Path $root ".venv\Scripts\python.exe"
    $Python = if (Test-Path $candidate) { $candidate } else { "python" }
}

# Shared object cache: every test compiles the same ~30 translation units, so
# cache each (source content, flags, compiler) tuple once and link from it.
# One warm cache serves all tests, all worktrees and all agents.  Delete the
# directory (or set HOST_OBJ_CACHE to another path) to force a rebuild.
$cacheRoot = $env:HOST_OBJ_CACHE
if (-not $cacheRoot) {
    $cacheRoot = if (Test-Path "E:\") { "E:\host_objcache" } else { Join-Path $root "build_host_objcache" }
}
$cacheRoot = [System.IO.Path]::GetFullPath($cacheRoot)
New-Item -ItemType Directory -Force -Path $cacheRoot | Out-Null
$script:objCache = $cacheRoot
$script:clangId = "{0}|{1}|{2}" -f $clang, (Get-Item $clang).Length, (Get-Item $clang).LastWriteTimeUtc.Ticks
# Source content alone is not enough: a header change must invalidate every
# cached object that includes it.  Hash the shared header set once (the cache
# then stays warm until a header actually changes).
$headerDirs = @((Join-Path $root "source"), (Join-Path $root "tests"))
if (Test-Path -LiteralPath $stagedRoot) { $headerDirs += $stagedRoot }
$headerParts = @()
foreach ($hdrDir in $headerDirs) {
    # `.inc` files are generated tables included by C sources (for example
    # source/d3d9_pica_vs_*_table.inc).  A header-only hash leaves the
    # including object stale after a table regeneration.
    foreach ($hdr in Get-ChildItem -LiteralPath $hdrDir -File -Recurse |
                       Where-Object { $_.Extension -in '.h', '.inc' } |
                       Sort-Object FullName) {
        $rel = if ($hdr.FullName.StartsWith($root, [System.StringComparison]::OrdinalIgnoreCase)) {
            $hdr.FullName.Substring($root.Length).TrimStart('\', '/').Replace('\', '/')
        } else { $hdr.FullName.Replace('\', '/') }
        $headerParts += "$rel=$((Get-FileHash -LiteralPath $hdr.FullName -Algorithm SHA256).Hash)"
    }
}
# These translation units include another .c file. They are dependencies, not
# headers, so a header-only hash leaves the including object stale after edits.
foreach ($cdep in @("source\ir_exec.c", "source\d3d9_citro3d.c")) {
    $depPath = Join-Path $root $cdep
    if (Test-Path -LiteralPath $depPath) {
        $headerParts += "$($cdep.Replace('\', '/'))=$((Get-FileHash -LiteralPath $depPath -Algorithm SHA256).Hash)"
    }
}
$headerSha = [System.Security.Cryptography.SHA256]::Create()
try {
    $headerBytes = [System.Text.Encoding]::UTF8.GetBytes(($headerParts -join "`n"))
    $script:headerId = -join ($headerSha.ComputeHash($headerBytes) |
        ForEach-Object { $_.ToString('x2') })
} finally {
    $headerSha.Dispose()
}

$defaultOut = -not $OutDir
$outDir = if ($OutDir) { $OutDir } else { Join-Path $env:TEMP ("srn3ds_host_" + $PID) }
# TEMP/TMP must be absolute: relative paths break the CRT's tmpfile_s in the
# steam/registry smokes. Resolve a relative -OutDir against the caller's cwd.
if (-not [System.IO.Path]::IsPathRooted($outDir)) {
    $outDir = Join-Path (Get-Location).Path $outDir
}
$outDir = [System.IO.Path]::GetFullPath($outDir)
# A single reusable run directory keeps the tree clean; explicit -OutDir is
# never wiped unless -CleanOutDir is passed.
if ($CleanOutDir -and (Test-Path $outDir)) {
    Remove-Item -Recurse -Force $outDir -ErrorAction SilentlyContinue
}
$logDir = Join-Path $outDir "logs"
$tmpDir = Join-Path $outDir "tmp"
New-Item -ItemType Directory -Force -Path $outDir, $logDir, $tmpDir | Out-Null
$env:TEMP = $tmpDir
$env:TMP = $tmpDir
$stamp = Get-Date -Format "yyyyMMdd-HHmmss"
$runId = "$stamp-$PID"
$log = Join-Path $logDir "host_tests_$runId.log"

function Write-Log([string]$text) {
    $line = "[{0}] {1}" -f (Get-Date -Format "HH:mm:ss"), $text
    Write-Host $line
    Add-Content -Path $log -Value $line
}

function Invoke-TestProcess([string]$file, [string[]]$argv, [string]$workDir, [int]$timeoutSec) {
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $file
    $psi.WorkingDirectory = $workDir
    $psi.UseShellExecute = $false
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    if ($argv.Count -gt 0) {
        $psi.Arguments = ($argv | ForEach-Object { '"' + ($_ -replace '"', '\"') + '"' }) -join ' '
    }
    $proc = New-Object System.Diagnostics.Process
    $proc.StartInfo = $psi
    $null = $proc.Start()
    $outTask = $proc.StandardOutput.ReadToEndAsync()
    $errTask = $proc.StandardError.ReadToEndAsync()
    if (-not $proc.WaitForExit($timeoutSec * 1000)) {
        try { $proc.Kill() } catch { }
        $proc.WaitForExit(5000) | Out-Null
        return @{ Code = -1; Output = @("TIMEOUT after ${timeoutSec}s"); TimedOut = $true }
    }
    $lines = @()
    $lines += ($outTask.Result -split "`r?`n")
    $lines += ($errTask.Result -split "`r?`n")
    $lines = $lines | Where-Object { $_ -ne "" }
    return @{ Code = $proc.ExitCode; Output = $lines; TimedOut = $false }
}

function Get-ObjectKey([string]$src, [string]$flagText, [string]$clangId) {
    # The relative source path is part of the key: __FILE__ and debug info then
    # match the caller even when the object comes from the shared cache.
    $rel = ($src -replace '\\', '/')
    $sha = [System.Security.Cryptography.SHA256]::Create()
    try {
        $head = [System.Text.Encoding]::UTF8.GetBytes(
            "$rel`n$flagText`n$clangId`n$script:headerId`n")
        $body = [System.IO.File]::ReadAllBytes((Resolve-Path -LiteralPath $src).Path)
        $buf = New-Object byte[] ($head.Length + $body.Length)
        [Array]::Copy($head, 0, $buf, 0, $head.Length)
        [Array]::Copy($body, 0, $buf, $head.Length, $body.Length)
        $hash = $sha.ComputeHash($buf)
        return (-join ($hash | ForEach-Object { $_.ToString('x2') }))
    } finally {
        $sha.Dispose()
    }
}

function Invoke-ClangParallel([string]$Clang, [string[]]$Flags, [string[]]$Sources, [string]$OutFile, [string]$WorkDir, [int]$Jobs) {
    $compileFlags = @($Flags | Where-Object { $_ -notmatch '^-Wl,' })
    $flagText = ($compileFlags -join ' ')
    $active = New-Object System.Collections.Generic.List[object]
    $objs = New-Object System.Collections.Generic.List[string]
    $pending = New-Object System.Collections.Generic.List[object]
    $allOut = New-Object System.Collections.Generic.List[string]
    $failed = $false
    $idx = 0

    function Start-Clang([string]$ArgText) {
        $psi = New-Object System.Diagnostics.ProcessStartInfo
        $psi.FileName = $Clang
        $psi.Arguments = $ArgText
        $psi.WorkingDirectory = (Get-Location).Path
        $psi.UseShellExecute = $false
        $psi.RedirectStandardOutput = $true
        $psi.RedirectStandardError = $true
        $p = New-Object System.Diagnostics.Process
        $p.StartInfo = $psi
        $null = $p.Start()
        return [pscustomobject]@{
            Proc = $p
            OutTask = $p.StandardOutput.ReadToEndAsync()
            ErrTask = $p.StandardError.ReadToEndAsync()
        }
    }
    function Collect-Clang($r, [ref]$FailedRef) {
        $r.Proc.WaitForExit()
        foreach ($t in @($r.OutTask,$r.ErrTask)) {
            $txt = $t.Result
            if ($txt) { $allOut.AddRange([string[]]($txt -split "`r?`n")) }
        }
        if ($r.Proc.ExitCode -ne 0) {
            $FailedRef.Value = $true
            $allOut.Add("COMPILE/LINK FAILED (exit $($r.Proc.ExitCode))")
        }
    }

    foreach ($src in $Sources) {
        $key = Get-ObjectKey $src $flagText $script:clangId
        $obj = Join-Path $script:objCache ($key + '.o')
        $objs.Add($obj)
        if (-not (Test-Path -LiteralPath $obj)) {
            $tmp = Join-Path $script:objCache ("$key.tmp.$PID.$($pending.Count)")
            $pending.Add([pscustomobject]@{ Src = $src; Obj = $obj; Tmp = $tmp })
        }
    }
    foreach ($item in $pending) {
        while ($active.Count -ge $Jobs) {
            $e = $active[0]; $active.RemoveAt(0)
            Collect-Clang $e.R ([ref]$failed)
            if ($e.R.Proc.ExitCode -eq 0) {
                try { Move-Item -LiteralPath $e.Tmp -Destination $e.Obj -Force -ErrorAction Stop }
                catch {
                    if (Test-Path -LiteralPath $e.Obj) {
                        Remove-Item -LiteralPath $e.Tmp -Force -ErrorAction SilentlyContinue
                    } else {
                        $failed = $true
                        $allOut.Add("OBJECT CACHE STORE FAILED: $($e.Obj)")
                    }
                }
            } else {
                Remove-Item -LiteralPath $e.Tmp -Force -ErrorAction SilentlyContinue
            }
        }
        $argText = "$flagText `"$($item.Src)`" -c -o `"$($item.Tmp)`""
        $active.Add([pscustomobject]@{ R = (Start-Clang $argText); Tmp = $item.Tmp; Obj = $item.Obj })
        ++$idx
    }
    while ($active.Count -gt 0) {
        $e = $active[0]; $active.RemoveAt(0)
        Collect-Clang $e.R ([ref]$failed)
        if ($e.R.Proc.ExitCode -eq 0) {
            try { Move-Item -LiteralPath $e.Tmp -Destination $e.Obj -Force -ErrorAction Stop }
            catch {
                if (-not (Test-Path -LiteralPath $e.Obj)) {
                    $failed = $true
                    $allOut.Add("OBJECT CACHE STORE FAILED: $($e.Obj)")
                }
            }
        } else {
            Remove-Item -LiteralPath $e.Tmp -Force -ErrorAction SilentlyContinue
        }
    }
    if ($failed) { return @{ Code = 1; Output = @($allOut) } }

    $objText = (($objs | ForEach-Object { "`"$_`"" }) -join ' ')
    $linkText = (($Flags -join ' ') + ' ' + $objText + ' -o "' + $OutFile + '"')
    $lr = Start-Clang $linkText
    Collect-Clang $lr ([ref]$failed)
    return @{ Code = if($failed){1}else{0}; Output = @($allOut) }
}

$common = @("-std=gnu11", "-O1", "-g", "-Isource", "-Ithird_party/lz4", "-Wno-deprecated-declarations", "-Wno-format", "-Wno-unused-function", "-Wno-unused-variable")
if ($Sanitize) {
    $resourceDir = & $clang -print-resource-dir 2>$null | Select-Object -First 1
    $rt = $null
    if ($resourceDir) {
        $candidate = Join-Path $resourceDir "lib\windows"
        if (Test-Path -LiteralPath $candidate) { $rt = Get-Item -LiteralPath $candidate }
    }
    if (-not $rt) {
        $rt = Get-ChildItem "C:\Program Files\LLVM\lib\clang\*\lib\windows" -Directory -ErrorAction SilentlyContinue |
            Sort-Object { try { [version]$_.Parent.Parent.Name } catch { [version]"0.0" } } -Descending |
            Select-Object -First 1
    }
    if ($rt) { $env:PATH = $rt.FullName + ";" + $env:PATH }
    $common += @("-fsanitize=address", "-fno-omit-frame-pointer")
}

$liftCommon = @("-std=gnu11", "-O1", "-g", "-I`"$stagedRoot`"", "-Isource", "-Ithird_party/lz4", "-fwrapv", "-fno-strict-aliasing", "-Wno-deprecated-declarations", "-Wno-format", $script:stackLinkFlag)
if ($env:N3DS_WATCH_STORE_CHECKS -eq '1') { $liftCommon += '-DN3DS_WATCH_STORE_CHECKS' }
if ($Sanitize) { $liftCommon = $common + @("-I`"$stagedRoot`"", "-fwrapv", "-fno-strict-aliasing") }

$legacySources = @("source/guest.c", "source/guest_swap.c", "third_party/lz4/lz4.c", "source/guest_heap.c", "source/pe_image.c", "source/pe_imports.c", "source/win32_shims.c", "source/bink_decode.c", "source/win32_sync.c", "source/win32_user.c", "source/win32_locale.c", "source/win32_shell.c", "source/win32_audio.c", "source/win32_audio_3ds.c", "source/win32_thread.c", "source/win32_hostctx.c", "source/win32_input.c", "source/win32_xaudio2.c", "source/win32_steam.c", "source/win32_registry.c", "source/setjmp.c", "source/n3ds_lift_runtime.c", "source/ir_core.c", "source/ir_decode.c", "source/ir_exec.c", "source/ir_container.c", "source/rt_prof.c", $stagedFpu, "source/bsa_reader.c", "source/menu_swf.c", "source/menu_bsa_runtime.c", "source/asset_stream.c", "source/stream_cell.c", "source/rep_movs.c", "source/mem_stats.c")
$comSources = $legacySources + @("source/guest_process.c", "source/n3ds_boot.c")
$d3dSources = @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c")
$d3dFull = $d3dSources + @("source/d3d9_shader.c", "source/d3d9_tev.c")
$tevSources = $d3dSources + @("source/d3d9_tev.c", "source/d3d9_menu_light.c")
$picaSources = @("source/d3d9_pica_tev.c", "source/d3d9_pica_vs.c")
$pipelineSources = @("source/d3d9_pipeline_match.c", "source/d3d9_pipeline_registry.c", "source/d3d9_menu_light.c")

$tests = [ordered]@{}
function Add-Test($name, $flags, $sources, $testArgs) {
    # d3d9_core.c calls into the emitted PICA VS module for the skinned draw
    # gate. Every test that links the core needs that module; add it once so
    # the per-test source lists stay readable and cannot drift again.
    $list = @($sources)
    if (($list -contains "source/d3d9_core.c") -and
        ($list -notcontains "source/d3d9_pica_vs.c")) {
        $list += "source/d3d9_pica_vs.c"
    }
    $tests[$name] = @{ Flags = $flags; Sources = $list; Args = $testArgs }
}

Add-Test "host" $common @("source/probe.c", "source/guest.c", "source/guest_swap.c", "third_party/lz4/lz4.c", "source/pe_image.c", "source/guest_heap.c", "source/guest_call.c", "tests/host.c") @()
# Device cfg parser/loader under the production __3DS__ guard (no libctru calls).
Add-Test "device_cfg" ($common + @("-D__3DS__")) @("source/n3ds_env_cfg.c", "tests/device_cfg_smoke.c") @()
Add-Test "mem_stats" $common @("source/mem_stats.c", "tests/mem_stats_test.c") @()
# Measured BSA resident/index/page/range bytes over E:\harness_skyrim\Data plus
# a real compressed record driven through the stream snapshot; skips without it.
Add-Test "mem_stats_bsa" $common @("source/mem_stats.c", "source/bsa_reader.c", "source/asset_stream.c", "tests/mem_stats_bsa_smoke.c") @()
Add-Test "tesv_tls_policy" $common @("tests/tesv_tls_policy.c") @()
Add-Test "tesv_sm3_probe" $common @("source/guest.c", "source/guest_swap.c", "third_party/lz4/lz4.c", "source/tesv_sm3_probe.c", "tests/tesv_sm3_probe_smoke.c") @()
Add-Test "tesv_cube_probe" $common @("source/guest.c", "source/guest_swap.c", "third_party/lz4/lz4.c", "source/tesv_cube_probe.c", "tests/tesv_cube_probe_smoke.c") @()
Add-Test "tesv_cecdc0_probe" $common @("source/guest.c", "source/guest_swap.c", "third_party/lz4/lz4.c", "source/tesv_cecdc0_probe.c", "tests/tesv_cecdc0_probe_smoke.c") @()
Add-Test "tesv_cecdc0_source" $common @("source/guest.c", "source/guest_swap.c", "third_party/lz4/lz4.c", "source/tesv_cecdc0_source.c", "tests/tesv_cecdc0_source_smoke.c") @()
Add-Test "bink_host" $common @("source/bink_decode.c", "source/guest.c", "source/guest_swap.c", "third_party/lz4/lz4.c", "tests/bink_host_smoke.c") @()
Add-Test "tesv_fault_regs" $liftCommon ($legacySources + @("tests/tesv_fault_regs_smoke.c")) @()
Add-Test "tesv_cleanup_probe" $liftCommon ($legacySources + @("source/tesv_cleanup_probe.c", "tests/tesv_cleanup_probe_smoke.c")) @()
# Deterministic menu-crash repro: real 0x60aa70/0x604750 bytes through the IR
# container tier, three constructed states (valid, bad `this`, NULL `this`).
Add-Test "menu_crash_repro" $liftCommon ($legacySources + @("tests/menu_crash_repro.c")) @()
Add-Test "tesv_cube_desc_probe" $liftCommon ($legacySources + @("tests/tesv_cube_desc_probe_smoke.c")) @()
Add-Test "pe_imports" $common @("source/guest.c", "source/guest_swap.c", "third_party/lz4/lz4.c", "source/pe_image.c", "source/pe_imports.c", "tests/pe_imports_smoke.c") @()
Add-Test "guest_paging" $common @("source/guest.c", "source/guest_swap.c", "third_party/lz4/lz4.c", "source/pe_image.c", "tests/guest_paging_smoke.c") @()
# Compressed swap: exact restore, dirty round trip, incompressible pages stay
# resident, eviction only at the safe point, named refusal when the pool is
# exhausted.
Add-Test "guest_swap" $common @("source/guest.c", "source/guest_swap.c", "third_party/lz4/lz4.c", "tests/guest_swap_smoke.c") @()
Add-Test "lift" $liftCommon ($legacySources + @("tests/lift_smoke.c", "tests/win32_smoke.c")) @()
Add-Test "boot" $liftCommon ($comSources + @("tests/boot_smoke.c", "tests/win32_smoke.c")) @()
Add-Test "graphics" $common ($d3dSources + @("source/d3d9_pica_vs.c") + @("source/d3d9_demo_scene.c", "tests/graphics_smoke.c")) @()
Add-Test "vertex" $common ($d3dSources + @("source/d3d9_pica_vs.c") + @("tests/vertex_smoke.c")) @()
Add-Test "texture_residency" $common @("source/d3d9_texcache.c", "tests/texture_residency_smoke.c") @()
Add-Test "texture_residency_upload" $common @("source/d3d9_texcache.c", "source/d3d9_texture_data.c", "tests/texture_residency_upload_smoke.c") @()
# Frame-scoped pinning: bind/draw pins survive allocations until the frame
# boundary; a pool whose candidates are all pinned refuses with a marker.
Add-Test "texcache_pinning" $common @("source/d3d9_texcache.c", "tests/texcache_pinning_smoke.c") @()
# Cache limits from N3DS_TEX_*_LIMIT plus cube/volume/RT pinning through the core.
Add-Test "texcache_limits_core" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3dx_texture_shims.c") + $picaSources + @("tests/texcache_limits_core_smoke.c")) @()
Add-Test "d3d9_scene_release" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3dx_texture_shims.c") + $picaSources + @("tests/d3d9_scene_release_smoke.c")) @()
Add-Test "texture_container" $common @("source/d3d9_texture_data.c", "tests/texture_container_smoke.c") @()
Add-Test "texture_runtime" $common @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "tests/texture_runtime_smoke.c") @()
Add-Test "texture_store_release" $common @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "tests/texture_store_release_smoke.c") @()
Add-Test "bc_shader" $common ($d3dFull + @("tests/bc_shader_smoke.c")) @()
Add-Test "tev_translate" $common ($tevSources + @("tests/tev_translate_smoke.c")) @()
Add-Test "tev_accuracy" $common ($tevSources + @("tests/tev_accuracy_smoke.c")) @()
Add-Test "menu_light" $common ($tevSources + @("tests/menu_light_smoke.c")) @()
Add-Test "pica_tev" $common @("source/d3d9_tev.c", "source/d3d9_menu_light.c", "source/d3d9_pica_tev.c", "tests/pica_tev_smoke.c") @()
Add-Test "pica_tev_color1" $common @("source/d3d9_tev.c", "source/d3d9_menu_light.c", "source/d3d9_pica_tev.c", "tests/pica_tev_color1_smoke.c") @()
Add-Test "pica_tev_rcp" $common @("source/d3d9_tev.c", "source/d3d9_menu_light.c", "source/d3d9_pica_tev.c", "tests/pica_tev_rcp_smoke.c") @()
Add-Test "shader_plan_table" $common @("source/d3d9_shader_plan.c", "source/d3d9_tev.c", "source/d3d9_adapter.c", "tests/shader_plan_table_smoke.c") @()
# Measured menu.generic.vs permutations: normal0/color1 inputs, abs opcode,
# optional color outputs, texgen dp4 c4/c5 and the zyxw colour read.
Add-Test "menu_vs_family" $common @("source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_menu_light.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_vertex.c", "tests/menu_vs_family_smoke.c") @()
# Multi-pass plan: one draw call replayed through 2..4 TEV programs with
# per-pass blend/depth state, no state leak, named refusal before submit.
Add-Test "shader_plan_multipass" $common ($d3dFull + @("source/d3d9_shader_plan.c", "tests/shader_plan_multipass_smoke.c")) @()
Add-Test "terrain_pass_dispatch" $common ($d3dFull + @("source/d3d9_shader_plan.c", "tests/terrain_pass_dispatch_smoke.c")) @()
# Verified emitted PICA VS: embedded .shbin SHA-256, declaration mapping and
# the 4-bone palette/WVP uniform bank, without opening a device.
Add-Test "pica_vs_runtime" $common @("source/d3d9_pica_vs.c", "tests/pica_vs_runtime_smoke.c") @()
Add-Test "pica_vs_texcoord_index" $common @("source/d3d9_pica_vs.c", "tests/pica_vs_texcoord_index_smoke.c") @()
# Non-certified PICA VS plan catalogue: exact-hash rows for emitted-verified
# programs the owning pack left draw-disabled.  A row is never executable and
# the split measured from the host slice (6 ui / 36 lighting / 68 skinning) is
# pinned.
Add-Test "pica_vs_plan_catalog" $common @("source/d3d9_pica_vs.c", "tests/pica_vs_plan_catalog_smoke.c") @()
Add-Test "shader_draw_trace" $common @("source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_pica_vs.c", "tests/shader_draw_trace_smoke.c") @()
# Verified PICA VS skinned draw: 256-row dirty-mask bank, declaration
# BLENDWEIGHT/BLENDINDICES decode, packed loader stream and the backend
# draw_pica_vs gate (missing program/declaration/bank/backend all refused).
Add-Test "pica_vs_draw" $common ($d3dFull + $picaSources + @("source/d3d9_menu_light.c", "tests/pica_vs_draw_smoke.c")) @()
# Verified PICA VS non-skinned (blit/lit) plain fetch: no BLENDWEIGHT/
# BLENDINDICES, identity uniform bank, null-backend submission counter.
Add-Test "pica_vs_flat_draw" $common ($d3dFull + $picaSources + @("source/d3d9_menu_light.c", "tests/pica_vs_flat_draw_smoke.c")) @()
# CreatePixelShader exact-hash plan wiring: own hash -> TEV object, foreign hash
# -> named refusal, plan draw precondition, caps unchanged.  The test hook only
# routes lookup at a caller-owned table; production builds never see it.
Add-Test "shader_plan_com" ($liftCommon + @("-DD9_SHADER_PLAN_TEST_HOOKS")) ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_demo_scene.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3d9_com_demo.c") + $picaSources + @("tests/shader_plan_com_smoke.c")) @()
Add-Test "tev_com" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c") + $picaSources + @("tests/tev_com_smoke.c")) @()
# CreateVertexShader wiring for the non-certified PICA VS plan catalogue: a
# catalogued hash is created as a named plan object (not a menu.generic.vs
# structural refusal) and the draw gate refuses by name with the pack reason.
Add-Test "pica_vs_plan_com" ($liftCommon + @("-DD9_PICA_VS_TEST_HOOKS")) ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c") + $picaSources + @("tests/pica_vs_plan_com_smoke.c")) @()
Add-Test "uicopy_host" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_capture.c") + $picaSources + $pipelineSources + @("tests/isolated/uicopy/host_smoke.c")) @()
Add-Test "com" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_demo_scene.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3d9_com_demo.c") + $picaSources + @("tests/com_smoke.c")) @()
Add-Test "com_object_table" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_demo_scene.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3d9_com_demo.c") + $picaSources + @("tests/com_object_table_smoke.c")) @()
Add-Test "device_extra_methods" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_demo_scene.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3d9_com_demo.c") + $picaSources + @("tests/device_extra_methods_smoke.c")) @()
# D3DSAMPLERSTATETYPE int/float/dword values, named refusals and 16-stage texture clears.
Add-Test "sampler_state" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_demo_scene.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3d9_com_demo.c") + $picaSources + @("tests/sampler_state_smoke.c")) @()
Add-Test "patch_process_refusals" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_demo_scene.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3d9_com_demo.c") + $picaSources + @("tests/patch_process_refusals_smoke.c")) @()
Add-Test "device_ps_constants" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_demo_scene.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3d9_com_demo.c") + $picaSources + @("tests/device_ps_constants_smoke.c")) @()
Add-Test "device_vs_constants" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_demo_scene.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3d9_com_demo.c") + $picaSources + @("tests/device_vs_constants_smoke.c")) @()
Add-Test "query" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_demo_scene.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3d9_com_demo.c") + $picaSources + @("tests/query_smoke.c")) @()
Add-Test "device_misc_state" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_demo_scene.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3d9_com_demo.c") + $picaSources + @("tests/device_misc_state_smoke.c")) @()
Add-Test "state_block" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_demo_scene.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3d9_com_demo.c") + $picaSources + @("tests/state_block_smoke.c")) @()
Add-Test "menu_text_draw" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_demo_scene.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3d9_com_demo.c", "source/menu_swf_batch.c", "source/d3d9_menu_text.c", "tests/menu_text_draw_smoke.c") + $picaSources) @()
Add-Test "menu_indexed_draw" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_demo_scene.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3d9_com_demo.c", "source/menu_swf_batch.c", "source/d3d9_menu_text.c", "tests/menu_indexed_draw_smoke.c") + $picaSources) @()
# Fixed-function DrawIndexedPrimitive with a bound index buffer: FVF/decl,
# GFx-sized batches, base/min folding, and named (never empty) refusals.
Add-Test "menu_indexed_fvf" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_demo_scene.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3d9_com_demo.c", "source/menu_swf_batch.c", "source/d3d9_menu_text.c", "tests/menu_indexed_fvf_smoke.c") + $picaSources) @()
Add-Test "menu_color_default" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_demo_scene.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3d9_com_demo.c", "tests/menu_color_default_smoke.c") + $picaSources) @()
Add-Test "menu_pipeline_e2e" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_demo_scene.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3d9_com_demo.c", "source/menu_swf_display.c", "source/menu_swf_display_list.c", "source/menu_swf_font.c", "source/menu_swf_shape.c", "source/menu_swf_tess.c", "source/menu_swf_text.c", "source/menu_swf_raster.c", "source/menu_swf_atlas.c", "source/menu_swf_batch.c", "source/d3d9_menu_text.c", "tests/menu_pipeline_e2e_smoke.c") + $picaSources) @()
Add-Test "tesv_init_contract" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_demo_scene.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3d9_com_demo.c") + $picaSources + @("tests/tesv_init_contract_smoke.c")) @()
Add-Test "private_data" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_demo_scene.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3d9_com_demo.c") + $picaSources + @("tests/private_data_smoke.c")) @()
Add-Test "tev_text_plan" $common @("source/d3d9_tev.c", "source/d3d9_pica_tev.c", "source/d3d9_adapter.c", "tests/tev_text_plan_smoke.c") @()
Add-Test "menu_text_plan_draw" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_demo_scene.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3d9_com_demo.c") + $picaSources + @("tests/menu_text_plan_draw_smoke.c")) @()
Add-Test "cube_rt" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3dx_texture_shims.c") + $picaSources + @("tests/cube_rt_smoke.c")) @()
# RT-cube sampling readiness: rendered faces are sampleable; incomplete/no-draw_cube refused.
Add-Test "cube_rt_sampling" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3dx_texture_shims.c") + $picaSources + @("tests/cube_rt_sampling_smoke.c")) @()
# Cube/volume texcache rehydration after GPU eviction.
Add-Test "cube_volume_rehydration" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3dx_texture_shims.c") + $picaSources + @("tests/cube_volume_rehydration_smoke.c")) @()
# Automatic LRU trim under device-budget pressure.
Add-Test "budget_trim" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3dx_texture_shims.c") + $picaSources + @("tests/budget_trim_smoke.c")) @()
Add-Test "swap_chain" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_demo_scene.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3d9_com_demo.c") + $picaSources + @("tests/swap_chain_smoke.c")) @()
Add-Test "device_cursor_palette" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_demo_scene.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3d9_com_demo.c") + $picaSources + @("tests/device_cursor_palette_smoke.c")) @()
Add-Test "com_postcaps" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_demo_scene.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3d9_com_demo.c") + $picaSources + @("tests/com_postcaps_smoke.c")) @()
Add-Test "render_texture" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_demo_scene.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3d9_com_demo.c") + $picaSources + @("tests/render_texture_smoke.c")) @()
Add-Test "render_texture_hdr" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_demo_scene.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3d9_com_demo.c") + $picaSources + @("tests/render_texture_hdr_smoke.c")) @()
Add-Test "adapter" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_demo_scene.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3d9_com_demo.c") + $picaSources + @("tests/adapter_smoke.c")) @()
Add-Test "check_format_matrix" $common @("source/d3d9_adapter.c", "tests/check_format_matrix_smoke.c") @()
# PICA-SR configuration/geometry: env parsing, DRS ladder, scaled target
# sizes, POT rounding, UV region and the 2D/2DQ pass plan (no GPU).
Add-Test "n3ds_sr" $common @("source/n3ds_sr.c", "tests/n3ds_sr_smoke.c") @()
Add-Test "device_create" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c") + $picaSources + @("tests/device_create_smoke.c")) @()
# IDirect3DDevice9::Reset state/resource contract.
Add-Test "device_reset" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c") + $picaSources + @("tests/device_reset_smoke.c")) @()
Add-Test "d3dx_texture_shims" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3dx_texture_shims.c") + $picaSources + @("tests/d3dx_texture_shims_smoke.c")) @()
# Sampleability of MANAGED/DYNAMIC textures vs the SYSTEMMEM refusal.
Add-Test "d3d9_texture_bind" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3dx_texture_shims.c") + $picaSources + @("tests/d3d9_texture_bind_smoke.c")) @()
# Clear rectangle lists: clipped union pixels, queued/in-scene paths and named refusals.
Add-Test "d3d9_clear_rect" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3dx_texture_shims.c") + $picaSources + @("tests/d3d9_clear_rect_smoke.c")) @()
Add-Test "d3d9_viewport_scale" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3dx_texture_shims.c") + $picaSources + @("tests/d3d9_viewport_scale_smoke.c")) @()
# D3DX cube-map loader + IDirect3DCubeTexture9 COM path; null backend face pixels.
Add-Test "d3dx_cube_texture_shims" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3dx_texture_shims.c") + $picaSources + @("tests/d3dx_cube_texture_smoke.c")) @()
# D3DX volume loader + IDirect3DVolumeTexture9 LockBox/UnlockBox; null slices.
Add-Test "d3dx_volume_texture_shims" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3dx_texture_shims.c") + $picaSources + @("tests/d3dx_volume_texture_smoke.c")) @()
# Cube/volume D9TexCache residency, accounting, retryable release and no-evict.
Add-Test "cube_volume_residency" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_null.c", "tests/cube_volume_residency_smoke.c")) @()
# File-path cube/volume D3DX exports through the sandbox + shared DDS parser.
Add-Test "d3dx_file_cube_volume" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3dx_texture_shims.c") + $picaSources + @("tests/d3dx_file_cube_volume_smoke.c")) @()
# Cube-map draw sampling via the optional draw_cube backend callback.
Add-Test "cube_sampling" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3dx_texture_shims.c") + $picaSources + @("tests/cube_sampling_smoke.c")) @()
# Volume-texture sampling via the optional draw_volume backend callback.
Add-Test "volume_sampling" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c") + $picaSources + @("tests/volume_sampling_smoke.c")) @()
# Core cube draw contract + direction table, with named level-0/no-callback refusals.
Add-Test "cube_draw_plan" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_cube_coords.c", "tests/cube_draw_plan_smoke.c")) @()
# Cube mip chain: resident-level gate and level-0 point selection.
Add-Test "cube_mip_sampling" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "tests/cube_mip_sampling_smoke.c")) @()
# PICA cube backend contract through the core path (recording backend).
Add-Test "pica_cube_texture" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_null.c", "tests/pica_cube_texture_smoke.c")) @()
# UpdateTexture / UpdateSurface / ColorFill CPU-store family.
Add-Test "texture_update" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3dx_texture_shims.c") + $picaSources + @("tests/texture_update_smoke.c")) @()
# GetRenderTargetData readback into a CPU offscreen surface; front-buffer refusal.
Add-Test "rt_readback" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3dx_texture_shims.c") + $picaSources + @("tests/rt_readback_smoke.c")) @()
# Measurement-only shader-skip probe (unknown shader -> non-executable object, draw refusal).
Add-Test "shader_skip_probe" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3dx_texture_shims.c") + $picaSources + @("tests/shader_skip_probe_smoke.c")) @()
# SM3 token walk: relative-addressed constants count an extra address token.
Add-Test "shader_relative_addressing" $common @("source/d3d9_shader.c", "source/d3d9_tev.c", "tests/shader_relative_addressing_smoke.c") @()
# CreateVertexShader/Declaration contract: INVALIDCALL vs NOTAVAILABLE vs probe object.
Add-Test "shader_create_contract" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3dx_texture_shims.c") + $picaSources + @("tests/shader_create_contract_smoke.c")) @()
Add-Test "render_target" $common @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "tests/render_target_smoke.c") @()
Add-Test "render_target_bounded" $common @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_null.c", "tests/render_target_bounded_smoke.c") @()
Add-Test "render_target_budget" $common @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "tests/render_target_budget_smoke.c") @()
Add-Test "vram_budget" $common @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "tests/vram_budget_smoke.c") @()
Add-Test "scaled_target_blit" $common @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_null.c", "tests/scaled_target_blit_smoke.c") @()
Add-Test "scaled_readback" $common @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_null.c", "tests/scaled_readback_smoke.c") @()
Add-Test "render_texture_sample" $common @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "tests/render_texture_sample_smoke.c") @()
Add-Test "stretchrect" $common @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "tests/stretchrect_smoke.c") @()
Add-Test "up_draw" $common ($d3dSources + @("source/d3d9_pica_vs.c") + @("tests/up_draw_smoke.c")) @()
Add-Test "null_backend" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_null.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c") + $picaSources + @("tests/null_backend_smoke.c")) @()
Add-Test "alpha_scissor" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_null.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c") + $picaSources + @("tests/alpha_scissor_smoke.c")) @()
Add-Test "back_buffer_lockable" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_null.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c") + $picaSources + @("tests/back_buffer_lockable_smoke.c")) @()
Add-Test "depth_pair_scaled" $liftCommon ($tests["back_buffer_lockable"].Sources) @("--scaled-pair")
Add-Test "depth_rt" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_null.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c") + $picaSources + @("tests/depth_rt_smoke.c")) @()
Add-Test "gfx_d3d9_menu_compat" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_null.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c") + $picaSources + @("tests/gfx_d3d9_menu_compat_smoke.c")) @()
Add-Test "pica_depth_attachment" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "tests/pica_depth_attachment_smoke.c")) @()
Add-Test "pica_lazy_depth" $common @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "tests/pica_lazy_depth_smoke.c") @()
Add-Test "d3d9_skin_submit" $common @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_pica_vs.c", "tests/d3d9_skin_submit_smoke.c") @()
Add-Test "d3d9_skin_tangent" $common @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_pica_vs.c", "tests/d3d9_skin_tangent_smoke.c") @()
Add-Test "d3d9_wide_fetch" $common @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_pica_vs.c", "tests/d3d9_wide_fetch_smoke.c") @()
Add-Test "depth_target_matching" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_null.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c") + $picaSources + @("tests/depth_target_matching_smoke.c")) @()
Add-Test "core_table_capacity" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_null.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c") + $picaSources + @("tests/core_table_capacity_smoke.c")) @()
Add-Test "tnl_proto_off" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_null.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c") + $picaSources + @("tests/tnl_proto_smoke.c")) @("off")
Add-Test "tnl_proto" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_null.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c") + $picaSources + @("tests/tnl_proto_smoke.c")) @("on")
# Plain D3DX9_42 surface/shader exports: FromMemory/FromSurface pixel copies and
# the named E_NOTIMPL CompileShader path, driven through win32_resolve + COM.
Add-Test "d3dx_surface_shims" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_null.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3dx_surface_shims.c", "source/d3dx_texture_shims.c") + $picaSources + @("tests/d3dx_surface_shims_smoke.c")) @()
# D3DX9_42 math exports (matrix/vector/plane).  No D3D9 session: pure guest
# float data through the real FnModule binding and n3ds_lift_invoke.
Add-Test "d3dx_math" $liftCommon ($legacySources + @("source/d3dx_math_shims.c", "tests/d3dx_math_smoke.c")) @()
Add-Test "stretchrect_com" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_null.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c") + $picaSources + @("tests/stretchrect_com_smoke.c")) @()
Add-Test "stretchrect_com_sw" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_null.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c") + $picaSources + @("tests/stretchrect_com_sw_smoke.c")) @()
Add-Test "gfxmesh_core" $common @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "tests/gfxmesh_core_smoke.c") @()
Add-Test "gfxmesh_com" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_demo_scene.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3d9_com_demo.c") + $picaSources + @("tests/gfxmesh_com_smoke.c")) @()
# Vertex-colour PICA half: stage-0 -> single TEV stage against a CPU reference,
# exact null-backend RGBA capture, and the COM-level refusal HRESULT.
Add-Test "color_tev" $common ($d3dSources + @("source/d3d9_pica_vs.c") + @("source/d3d9_color_tev.c", "tests/d3d9_color_tev_smoke.c")) @()
Add-Test "two_stage" $common ($d3dSources + @("source/d3d9_pica_vs.c") + @("tests/two_stage_smoke.c")) @()
Add-Test "texture_surface" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_demo_scene.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3d9_com_demo.c") + $picaSources + @("tests/texture_surface_smoke.c")) @()
Add-Test "color_com" $liftCommon ($legacySources + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_demo_scene.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3d9_com_demo.c") + $picaSources + @("source/d3d9_color_tev.c", "tests/d3d9_color_com_smoke.c")) @()
$menuClosureFixture = Join-Path $root "tests/fixtures/menu_closure_real_shaders.h"
if (Test-Path $menuClosureFixture) {
    Add-Test "menu_closure" $common @("source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_menu_light.c", "source/d3d9_pica_tev.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "tests/menu_closure_contract_smoke.c") @()
} else {
    Write-Log "menu_closure: tests/fixtures/menu_closure_real_shaders.h is absent; run tools/extract_closure_fixtures.py with your Shaders.bsa to enable this test"
}

# Optional: measure the TEV translator over chunks extracted from the retail
# archive.  The dump is a build artefact (tools/shaders/report.py dump).
$tevChunks = $env:SKYRIM_N3DS_TEV_CHUNKS
if (-not $tevChunks) {
    $candidate = "E:\Skyrim_N3DS_build\assets\shaders\tev_chunks.bin"
    if (Test-Path $candidate) { $tevChunks = $candidate }
}
if ($tevChunks -and (Test-Path $tevChunks)) {
    Add-Test "tev_real" $common ($tevSources + @("tests/tev_real_smoke.c")) @($tevChunks)
    Write-Log "TEV real-chunk measurement uses $tevChunks"
}
Add-Test "sync" $liftCommon @("source/guest.c", "source/guest_swap.c", "third_party/lz4/lz4.c", "source/win32_sync.c", "tests/win32_sync_smoke.c") @()
Add-Test "thread" $liftCommon ($legacySources + @("tests/win32_thread_smoke.c")) @()
Add-Test "thread_coop" $liftCommon ($legacySources + @("source/guest_process.c", "source/n3ds_boot.c", "source/n3ds_pilot.c", "tests/thread_coop.c")) @()
Add-Test "thread_coop_asm" ($liftCommon + @("-DWIN32_HOSTCTX_BACKEND=3")) ($legacySources + @("source/guest_process.c", "source/n3ds_boot.c", "source/n3ds_pilot.c", "tests/thread_coop.c")) @()
Add-Test "input" $liftCommon ($legacySources + @("tests/win32_input_smoke.c")) @()
Add-Test "user" $liftCommon @("source/guest.c", "source/guest_swap.c", "third_party/lz4/lz4.c", "source/win32_user.c", "tests/win32_user_smoke.c") @()
Add-Test "locale" $liftCommon @("source/guest.c", "source/guest_swap.c", "third_party/lz4/lz4.c", "source/win32_locale.c", "tests/win32_locale_smoke.c") @()
Add-Test "shell" $liftCommon @("source/guest.c", "source/guest_swap.c", "third_party/lz4/lz4.c", "source/win32_shell.c", "tests/win32_shell_smoke.c") @()
Add-Test "audio" $liftCommon @("source/guest.c", "source/guest_swap.c", "third_party/lz4/lz4.c", "source/win32_audio.c", "tests/audio_smoke.c") @()
# N3DS_AUDIO=ndsp host null sink: open/prepare/write/tick/reset/close, no NODRIVER.
Add-Test "audio_ndsp_host" $liftCommon @("source/guest.c", "source/guest_swap.c", "third_party/lz4/lz4.c", "source/win32_audio.c", "source/win32_audio_3ds.c", "tests/audio_ndsp_host_smoke.c") @()
# Real source/win32_audio_3ds.c against the fake libctru surface (ARM path on host).
Add-Test "audio_3ds_backend" ($common + @("-Istaged", "-D__3DS__", "-Itests/audio_3ds_stubs")) @("source/guest.c", "source/guest_swap.c", "third_party/lz4/lz4.c", "source/win32_audio.c", "source/win32_audio_3ds.c", "tests/audio_3ds_backend_smoke.c") @()
# Ported XAudio2 COM/mixer/sink path (no SDL, no engine thread).
Add-Test "xaudio2" $liftCommon ($legacySources + @("tests/xaudio2_smoke.c")) @()
# Signal-level mixer regression: sine through the graph, callbacks/context,
# SamplesPlayed drift, underruns, flush/destroy, 2-voice mix and WMA duration.
Add-Test "xaudio2_signal" $liftCommon ($legacySources + @("tests/xaudio2_signal_smoke.c")) @()
# Ported msvcrt heap/qsort/strtol/locale/setjmp behaviour.
Add-Test "win32_crt" $liftCommon ($legacySources + @("tests/win32_crt_smoke.c")) @()
# Papyrus-facing msvcrt surface: strtod/_itoa/rand/_errno/is*/math (ST0 return).
Add-Test "win32_papyrus_crt" $liftCommon ($legacySources + @("tests/win32_papyrus_crt_smoke.c")) @()
Add-Test "steam" $liftCommon @("source/guest.c", "source/guest_swap.c", "third_party/lz4/lz4.c", "source/win32_steam.c", "tests/win32_steam_smoke.c") @()
Add-Test "registry" $liftCommon @("source/guest.c", "source/guest_swap.c", "third_party/lz4/lz4.c", "source/win32_registry.c", "tests/win32_registry_smoke.c") @()
# Profile/save path mapping + a real .ess/.skse write-read-enumerate round-trip.
Add-Test "save_paths" $liftCommon ($legacySources + @("tests/win32_save_paths_smoke.c")) @()
# TESV_INI_OVERLAY read overlay: merge/replace [General] values on read only.
Add-Test "ini_overlay" $liftCommon ($legacySources + @("tests/win32_ini_overlay_smoke.c")) @()
# Read-only Data\... BSA overlay: stat/open/read through bsa_read_range with a
# compressed fallback; synthetic root plus E:\harness_skyrim when present.
Add-Test "win32_bsa_overlay" $liftCommon ($legacySources + @("tests/win32_bsa_overlay_smoke.c")) @()
Add-Test "renderer_requirements" $common @("source/d3d9_renderer_requirements.c", "tests/renderer_requirements_smoke.c") @()
Add-Test "menu_bsa" $common @("source/bsa_reader.c", "source/menu_swf.c", "source/menu_bsa_runtime.c", "source/guest.c", "source/guest_swap.c", "third_party/lz4/lz4.c", "source/guest_heap.c", "tests/menu_bsa_smoke.c") @()
# Real-archive BSA index: resident bytes, old/new reference equivalence and
# 100k random bsa_find timing.  Skips when E:\harness_skyrim\Data is absent; the
# first run dumps %TEMP%\bsa_ref_<pid>.txt and later runs compare byte-for-byte.
Add-Test "bsa_index" $common @("source/bsa_reader.c", "tests/bsa_index_smoke.c") @()
Add-Test "stream_range" $common @("source/bsa_reader.c", "source/asset_stream.c", "tests/stream_range_smoke.c") @()
Add-Test "stream_queue" $common @("source/bsa_reader.c", "source/asset_stream.c", "tests/stream_queue_smoke.c") @()
# Cell trigger: synthetic guest tuple + 2-cell index (P0, latch, trim, demand).
Add-Test "stream_cell" $common @("source/bsa_reader.c", "source/asset_stream.c", "source/stream_cell.c", "source/guest.c", "source/guest_swap.c", "third_party/lz4/lz4.c", "tests/stream_cell_smoke.c") @()
# Real-index prefetch over compressed retail records (skips without an index).
Add-Test "stream_cell_real_prefetch" $common @("source/bsa_reader.c", "source/asset_stream.c", "source/stream_cell.c", "source/guest.c", "source/guest_swap.c", "third_party/lz4/lz4.c", "tests/stream_cell_real_prefetch_smoke.c") @()
# Optional real-index Riverwood check; skips at run time unless STREAM_INDEX_REAL
# is set.  It links the generated stage headers like win32_bsa_overlay, so a
# source-only worktree simply does not register it.
if (Test-Path (Join-Path $stagedRoot "rt_table.h")) {
    Add-Test "stream_cell_real" $liftCommon ($legacySources + @("tests/stream_cell_real_smoke.c")) @()
} else {
    Write-Log "stream_cell_real: staged/rt_table.h is absent; real-index overlay test not registered"
}
Add-Test "menu_swf" $common @("source/bsa_reader.c", "source/menu_swf.c", "tests/menu_swf_smoke.c") @()
Add-Test "menu_swf_avm" $common @("source/bsa_reader.c", "source/menu_swf.c", "source/menu_swf_avm.c", "source/menu_swf_display.c", "source/menu_swf_display_list.c", "tests/menu_swf_avm_smoke.c") @()
Add-Test "menu_swf_display" $common @("source/bsa_reader.c", "source/menu_swf.c", "source/menu_swf_display.c", "tests/menu_swf_display_smoke.c") @()
Add-Test "menu_swf_display_list" $common @("source/bsa_reader.c", "source/menu_swf.c", "source/menu_swf_display.c", "source/menu_swf_display_list.c", "tests/menu_swf_display_list_smoke.c") @()
Add-Test "menu_swf_clip" $common @("source/bsa_reader.c", "source/menu_swf.c", "source/menu_swf_display.c", "source/menu_swf_display_list.c", "source/menu_swf_clip.c", "tests/menu_swf_clip_smoke.c") @()
Add-Test "menu_swf_bitmap" $common @("source/bsa_reader.c", "source/menu_swf.c", "source/menu_swf_bitmap.c", "tests/menu_swf_bitmap_smoke.c") @()
Add-Test "menu_swf_shape" $common @("source/bsa_reader.c", "source/menu_swf.c", "source/menu_swf_shape.c", "tests/menu_swf_shape_smoke.c") @()
Add-Test "menu_swf_tess" $common @("source/bsa_reader.c", "source/menu_swf.c", "source/menu_swf_shape.c", "source/menu_swf_tess.c", "tests/menu_swf_tess_smoke.c") @()
Add-Test "menu_swf_text" $common @("source/bsa_reader.c", "source/menu_swf.c", "source/menu_swf_display.c", "source/menu_swf_font.c", "source/menu_swf_shape.c", "source/menu_swf_tess.c", "source/menu_swf_text.c", "tests/menu_swf_text_smoke.c") @()
Add-Test "menu_font_resolve" $common @("source/bsa_reader.c", "source/menu_swf.c", "source/menu_swf_display.c", "source/menu_swf_font.c", "source/menu_swf_shape.c", "source/menu_swf_tess.c", "source/menu_swf_text.c", "source/menu_swf_raster.c", "source/menu_swf_atlas.c", "source/menu_swf_batch.c", "tests/menu_font_resolve_smoke.c") @()
Add-Test "menu_swf_glyph" $common @("source/bsa_reader.c", "source/menu_swf.c", "source/menu_swf_display.c", "source/menu_swf_font.c", "source/menu_swf_shape.c", "source/menu_swf_tess.c", "source/menu_swf_text.c", "source/menu_swf_raster.c", "source/menu_swf_atlas.c", "tests/menu_swf_glyph_smoke.c") @()
Add-Test "menu_swf_raster" $common @("source/bsa_reader.c", "source/menu_swf.c", "source/menu_swf_display.c", "source/menu_swf_shape.c", "source/menu_swf_tess.c", "source/menu_swf_raster.c", "tests/menu_swf_raster_smoke.c") @()
Add-Test "menu_swf_atlas" $common @("source/bsa_reader.c", "source/menu_swf.c", "source/menu_swf_display.c", "source/menu_swf_shape.c", "source/menu_swf_tess.c", "source/menu_swf_raster.c", "source/menu_swf_atlas.c", "tests/menu_swf_atlas_smoke.c") @()
Add-Test "menu_swf_batch" $common @("source/bsa_reader.c", "source/menu_swf.c", "source/menu_swf_display.c", "source/menu_swf_shape.c", "source/menu_swf_tess.c", "source/menu_swf_text.c", "source/menu_swf_raster.c", "source/menu_swf_atlas.c", "source/menu_swf_batch.c", "tests/menu_swf_batch_smoke.c") @()
Add-Test "menu_swf_fill" $common @("source/bsa_reader.c", "source/menu_swf.c", "source/menu_swf_shape.c", "source/menu_swf_tess.c", "source/menu_swf_batch.c", "tests/menu_swf_fill_smoke.c") @()
Add-Test "menu_swf_mask_batch" $common @("source/bsa_reader.c", "source/menu_swf.c", "source/menu_swf_display.c", "source/menu_swf_display_list.c", "source/menu_swf_clip.c", "source/menu_swf_shape.c", "source/menu_swf_tess.c", "source/menu_swf_batch.c", "tests/menu_swf_mask_batch_smoke.c") @()
Add-Test "menu_swf_partial_mask" $common @("source/bsa_reader.c", "source/menu_swf.c", "source/menu_swf_display.c", "source/menu_swf_display_list.c", "source/menu_swf_clip.c", "source/menu_swf_shape.c", "source/menu_swf_tess.c", "source/menu_swf_batch.c", "tests/menu_swf_partial_mask_smoke.c") @()
Add-Test "menu_swf_gradient" $common @("source/bsa_reader.c", "source/menu_swf.c", "source/menu_swf_shape.c", "source/menu_swf_tess.c", "source/menu_swf_batch.c", "tests/menu_swf_gradient_smoke.c") @()
Add-Test "menu_swf_html" $common @("source/bsa_reader.c", "source/menu_swf.c", "source/menu_swf_display.c", "source/menu_swf_shape.c", "source/menu_swf_tess.c", "source/menu_swf_text.c", "source/menu_swf_batch.c", "tests/menu_swf_html_smoke.c") @()
# One diagnostic StartMenu.swf frame -> RGBA8 (NOT an engine frame) on a
# synthetic movie, so the renderer runs in CI without retail bytes.
Add-Test "menu_swf_frame_probe" $common @("source/bsa_reader.c", "source/menu_swf.c", "source/menu_swf_display.c", "source/menu_swf_display_list.c", "source/menu_swf_font.c", "source/menu_swf_shape.c", "source/menu_swf_tess.c", "source/menu_swf_text.c", "source/menu_swf_raster.c", "source/menu_swf_atlas.c", "source/menu_swf_batch.c", "tests/menu_swf_frame_probe.c") @("--self-test")
Add-Test "d3d9_capture" $common @("source/d3d9_capture.c", "source/guest.c", "source/guest_swap.c", "third_party/lz4/lz4.c", "tests/d3d9_capture_smoke.c") @()
# Havok SSE/x87 extension forms, differential AOT vs IR over the self-authored
# corpus.  Deliberately independent of the D3DX pilot fixture so it always runs.
Add-Test "ir_havok_ext" $liftCommon ($legacySources + @("tests/ir_havok_ext_smoke.c", "tests/ir_aot_fixture.c")) @()
# Retail Havok world/body/add/step diagnostic.  The container is read-only;
# the matching PE supplies .text/.rdata/.data, while the test synthesizes the
# writable Havok globals, TLS and allocators.  It asserts the current no-solver
# result (translation unchanged), not a gravity integration.
$havokIrc = if ($TesvIrc) { $TesvIrc } else { "E:\census_ir2\ir_container\tesv.irc" }
if ((Test-Path $TesvExe) -and (Test-Path $havokIrc)) {
    Add-Test "havok_world" $liftCommon ($legacySources + @("tests/havok_world_smoke.c")) @($havokIrc, $TesvExe)
} else {
    Write-Log "havok_world: skipped (matching TESV.exe or tesv.irc absent)"
}
# Straight-line runs longer than the uint8 IR block count must split, not fault.
Add-Test "ir_long_block" $liftCommon ($legacySources + @("tests/ir_long_block_smoke.c")) @()
Add-Test "ir_cache_flush" $liftCommon ($legacySources + @("tests/ir_cache_flush_smoke.c")) @()
# Tail-call targets missing from the discovery entry list: n3ds_ir_end() uses
# the next known entry across a bounded in-image gap, and nothing else.
Add-Test "ir_gap" $liftCommon ($legacySources + @("tests/ir_gap_smoke.c")) @()
# rep movs host-pointer lifetime: force page eviction between the src and dst
# pointer fetch and require correct bytes (See the comment in
# source/n3ds_lift_runtime.c and docs/IR.md).
Add-Test "rep_movs" $liftCommon ($legacySources + @("tests/rep_movs_smoke.c")) @()
Add-Test "rep_movs_slab" $liftCommon @("source/guest.c", "source/guest_swap.c", "third_party/lz4/lz4.c", "source/rep_movs.c", "tests/rep_movs_slab_smoke.c") @()
$irPilotGen = Join-Path $root "pilot_out_mult\D3DXMatrixMultiply\gen"
if ((Test-Path (Join-Path $irPilotGen "pilot_00.c")) -and (Test-Path (Join-Path $irPilotGen "pilot_table.c"))) {
    $irPilotSrc = Get-ChildItem -Path $irPilotGen -Filter "pilot_*.c" | ForEach-Object { $_.FullName }
    Add-Test "ir_equiv" ($liftCommon + @("-I`"$irPilotGen`"")) ($legacySources + @(
        "tests/ir_equiv.c", "tests/ir_aot_fixture.c") + $irPilotSrc) @()
} else {
    Write-Log "IR equivalence test SKIPPED (pilot fixture missing)"
}

if (-not $PilotGen) {
    $preferred = Join-Path $root "pilot_out_mult\D3DXMatrixMultiply\gen"
    if (Test-Path (Join-Path $preferred "pilot_config.h")) {
        $PilotGen = $preferred
    } else {
        $candidate = Get-ChildItem -Path $root -Filter "pilot_manifest.json" -Recurse -ErrorAction SilentlyContinue |
            Sort-Object LastWriteTime -Descending | Select-Object -First 1
        if ($candidate) { $PilotGen = $candidate.DirectoryName }
    }
}
if ($PilotGen -and (Test-Path (Join-Path $PilotGen "pilot_config.h")) -and (Test-Path $PilotDll)) {
    $pilotSrc = Get-ChildItem -Path $PilotGen -Filter "*.c" | ForEach-Object { $_.FullName }
    Add-Test "pilot_real" ($liftCommon + @("-I`"$PilotGen`"")) ($legacySources + @("source/guest_process.c", "source/n3ds_pilot.c", "tests/pilot_host.c") + $pilotSrc) @($PilotDll)
    Write-Log "Pilot test uses $PilotGen"
} elseif ($PilotDll -and (Test-Path $PilotDll)) {
    Write-Log "PILOT TEST SKIPPED (no generated pilot_config.h found)"
}
$transposeGen = Join-Path $root "pilot_out_mult\D3DXMatrixTranspose\gen"
if ((Test-Path (Join-Path $transposeGen "pilot_config.h")) -and (Test-Path $PilotDll)) {
    $transposeSrc = Get-ChildItem -Path $transposeGen -Filter "*.c" | ForEach-Object { $_.FullName }
    Add-Test "pilot_transpose" ($liftCommon + @("-I`"$transposeGen`"")) ($legacySources + @("source/guest_process.c", "source/n3ds_pilot.c", "tests/pilot_host.c") + $transposeSrc) @($PilotDll)
    Write-Log "Transpose pilot test uses $transposeGen"
}
$multransposeGen = Join-Path $root "pilot_out_mult\D3DXMatrixMultiplyTranspose\gen"
if ((Test-Path (Join-Path $multransposeGen "pilot_config.h")) -and (Test-Path $PilotDll)) {
    $multransposeSrc = Get-ChildItem -Path $multransposeGen -Filter "*.c" | ForEach-Object { $_.FullName }
    Add-Test "pilot_multranspose" ($liftCommon + @("-I`"$multransposeGen`"")) ($legacySources + @("source/guest_process.c", "source/n3ds_pilot.c", "tests/pilot_host.c") + $multransposeSrc) @($PilotDll)
    Write-Log "MultiplyTranspose pilot test uses $multransposeGen"
}
$planetransformGen = Join-Path $root "pilot_out_mult\D3DXPlaneTransform\gen"
if ((Test-Path (Join-Path $planetransformGen "pilot_config.h")) -and (Test-Path $PilotDll)) {
    $planetransformSrc = Get-ChildItem -Path $planetransformGen -Filter "*.c" | ForEach-Object { $_.FullName }
    Add-Test "pilot_planetransform" ($liftCommon + @("-I`"$planetransformGen`"")) ($legacySources + @("source/guest_process.c", "source/n3ds_pilot.c", "tests/pilot_host.c") + $planetransformSrc) @($PilotDll)
    Write-Log "PlaneTransform pilot test uses $planetransformGen"
}
$vec3coordGen = Join-Path $root "pilot_out_mult\D3DXVec3TransformCoord\gen"
if ((Test-Path (Join-Path $vec3coordGen "pilot_config.h")) -and (Test-Path $PilotDll)) {
    $vec3coordSrc = Get-ChildItem -Path $vec3coordGen -Filter "*.c" | ForEach-Object { $_.FullName }
    Add-Test "pilot_vec3coord" ($liftCommon + @("-I`"$vec3coordGen`"")) ($legacySources + @("source/guest_process.c", "source/n3ds_pilot.c", "tests/pilot_host.c") + $vec3coordSrc) @($PilotDll)
    Write-Log "Vec3TransformCoord pilot test uses $vec3coordGen"
}
$vec3normalGen = Join-Path $root "pilot_out_mult\D3DXVec3TransformNormal\gen"
if ((Test-Path (Join-Path $vec3normalGen "pilot_config.h")) -and (Test-Path $PilotDll)) {
    $vec3normalSrc = Get-ChildItem -Path $vec3normalGen -Filter "*.c" | ForEach-Object { $_.FullName }
    Add-Test "pilot_vec3normal" ($liftCommon + @("-I`"$vec3normalGen`"")) ($legacySources + @("source/guest_process.c", "source/n3ds_pilot.c", "tests/pilot_host.c") + $vec3normalSrc) @($PilotDll)
    Write-Log "Vec3TransformNormal pilot test uses $vec3normalGen"
}
$vec3normalizeGen = Join-Path $root "pilot_out_mult\D3DXVec3Normalize\gen"
if ((Test-Path (Join-Path $vec3normalizeGen "pilot_config.h")) -and (Test-Path $PilotDll)) {
    $vec3normalizeSrc = Get-ChildItem -Path $vec3normalizeGen -Filter "*.c" | ForEach-Object { $_.FullName }
    Add-Test "pilot_vec3normalize" ($liftCommon + @("-I`"$vec3normalizeGen`"")) ($legacySources + @("source/guest_process.c", "source/n3ds_pilot.c", "tests/pilot_host.c") + $vec3normalizeSrc) @($PilotDll)
    Write-Log "Vec3Normalize pilot test uses $vec3normalizeGen"
}
$planenormalizeGen = Join-Path $root "pilot_out_mult\D3DXPlaneNormalize\gen"
if ((Test-Path (Join-Path $planenormalizeGen "pilot_config.h")) -and (Test-Path $PilotDll)) {
    $planenormalizeSrc = Get-ChildItem -Path $planenormalizeGen -Filter "*.c" | ForEach-Object { $_.FullName }
    Add-Test "pilot_planenormalize" ($liftCommon + @("-I`"$planenormalizeGen`"")) ($legacySources + @("source/guest_process.c", "source/n3ds_pilot.c", "tests/pilot_host.c") + $planenormalizeSrc) @($PilotDll)
    Write-Log "PlaneNormalize pilot test uses $planenormalizeGen"
}
$matrixinverseGen = Join-Path $root "pilot_out_mult\D3DXMatrixInverse\gen"
if ((Test-Path (Join-Path $matrixinverseGen "pilot_config.h")) -and (Test-Path $PilotDll)) {
    $matrixinverseSrc = Get-ChildItem -Path $matrixinverseGen -Filter "*.c" | ForEach-Object { $_.FullName }
    Add-Test "pilot_matrixinverse" ($liftCommon + @("-I`"$matrixinverseGen`"")) ($legacySources + @("source/guest_process.c", "source/n3ds_pilot.c", "tests/pilot_host.c") + $matrixinverseSrc) @($PilotDll)
    Write-Log "MatrixInverse pilot test uses $matrixinverseGen"
}

if (Test-Path $TesvExe) {
    Add-Test "tesv_probe" $liftCommon ($legacySources + @("tests/tesv_probe.c")) @($TesvExe)
    if ($TesvSliceGen -and (Test-Path (Join-Path $TesvSliceGen "tesv_table.c"))) {
        $sliceSrc = Get-ChildItem -Path $TesvSliceGen -Filter "tesv_*.c" | ForEach-Object { $_.FullName }
        # The diagnostic slice is enormous (mostly interpreted), so its own
        # optimisation level is the dominant factor in menu iteration time.
        # -O0 was the old default; -O2 is ~2.8x faster on the fixed
        # 2e8-block run and is now the default. TESV_SLICE_OPT=-O0 restores
        # the debugging build.
        $sliceOpt = if ($env:TESV_SLICE_OPT) { $env:TESV_SLICE_OPT } else { "-O2" }
        $sliceExtra = if ($env:TESV_SLICE_DEFINES) { @($env:TESV_SLICE_DEFINES -split ' ') } else { @() }
        $sliceFlags = $liftCommon + @($sliceOpt) + $sliceExtra + @("-I`"$TesvSliceGen`"")
        $sliceD3dx = @()
        if ($PilotGen -and (Test-Path (Join-Path $PilotGen "pilot_00.c")) -and (Test-Path (Join-Path $PilotGen "pilot_table.c"))) {
            $sliceFlags += @("-I`"$PilotGen`"")
            $sliceD3dx = Get-ChildItem -Path $PilotGen -Filter "pilot_*.c" | ForEach-Object { $_.FullName }
        } else {
            Write-Log "tesv_slice: no generated D3DX table; hotpatch bodies will fail explicitly"
        }
        $sliceCubeProbe = @()
        if (Select-String -Path (Join-Path $TesvSliceGen "tesv_*.c") -SimpleMatch -Pattern "tesv_cube_probe_fb5c20" -List -ErrorAction SilentlyContinue) {
            $sliceCubeProbe = @("source/tesv_cube_probe_slice.c")
        }
        $sliceCecdc0Probe = @()
        if (Select-String -Path (Join-Path $TesvSliceGen "tesv_*.c") -SimpleMatch -Pattern "tesv_cecdc0_probe_shadow" -List -ErrorAction SilentlyContinue) {
            $sliceCecdc0Probe = @("source/tesv_cecdc0_probe_slice.c")
        }
        Add-Test "tesv_slice" $sliceFlags ($legacySources + @("source/guest_process.c", "source/n3ds_boot.c", "source/n3ds_pilot.c", "source/tesv_slice_main.c", "source/tesv_sm3_probe.c", "source/tesv_cube_probe.c", "source/tesv_cecdc0_source.c", "source/tesv_cecdc0_probe.c", "source/tesv_cleanup_probe.c") + $sliceCubeProbe + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3d9_null.c", "source/d3dx_texture_shims.c", "source/d3dx_surface_shims.c", "source/d3dx_math_shims.c") + $picaSources + $sliceSrc + $sliceD3dx) @($TesvExe, $TesvRoot, "200000", "167772160")
        # Measurement-only variant: the generated cube call sites are renamed to
        # tesv_cube_probe_fb5c20() for the census build, so this spec links the
        # AOT/IR shadow that the standard slice intentionally keeps out.
        if ($sliceCubeProbe.Count -gt 0 -or $sliceCecdc0Probe.Count -gt 0) { Add-Test "tesv_slice_cube_probe" $sliceFlags ($legacySources + @("source/guest_process.c", "source/n3ds_boot.c", "source/n3ds_pilot.c", "source/tesv_slice_main.c", "source/tesv_sm3_probe.c", "source/tesv_cube_probe.c", "source/tesv_cecdc0_source.c", "source/tesv_cecdc0_probe.c", "source/tesv_cleanup_probe.c") + $sliceCubeProbe + $sliceCecdc0Probe + @("source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c", "source/d3d9_adapter.c", "source/d3d9_shader.c", "source/d3d9_tev.c", "source/d3d9_com.c", "source/d3d9_menu_closure.c", "source/d3d9_menu_shader_runtime.c", "source/d3d9_shader_plan.c", "source/d3d9_menu_light.c", "source/d3d9_capture.c", "source/d3d9_null.c", "source/d3dx_texture_shims.c", "source/d3dx_surface_shims.c", "source/d3dx_math_shims.c") + $picaSources + $sliceSrc + $sliceD3dx) @($TesvExe, $TesvRoot, "200000", "167772160") }
    }
}

if ($Only.Count -gt 0) {
    $Only = @($Only | ForEach-Object { $_ -split ',' } | Where-Object { $_ })
    $filtered = [ordered]@{}
    foreach ($key in $tests.Keys) {
        if ($Only -contains $key) { $filtered[$key] = $tests[$key] }
    }
    $missing = $Only | Where-Object { -not $tests.Contains($_) }
    if ($missing) { throw "Unknown test(s): $($missing -join ', ')" }
    $tests = $filtered
}

$failed = @()
$passed = @()
$diagnosed = @()
foreach ($name in $tests.Keys) {
    $spec = $tests[$name]
    $runDir = Join-Path $outDir "run_${name}_$PID"
    $exe = Join-Path $runDir "$name.exe"
    Remove-Item -Recurse -Force $runDir -ErrorAction SilentlyContinue
    New-Item -ItemType Directory -Force -Path $runDir | Out-Null
    if ($name -eq "tesv_slice" -or $name -eq "tesv_slice_cube_probe") {
        # Give the guest the same sandbox the 3DS title sees: the game's own
        # default INI and the two profile INIs (port display 400x240). Without
        # them the engine falls back to PC defaults and the renderer gate fails
        # on a resolution the port never intended to provide.
        $seed = if (Test-Path -LiteralPath (Join-Path $TesvRoot "Skyrim_default.ini")) {
            $TesvRoot
        } else { Join-Path $env:APPDATA "Azahar\sdmc\Skyrim" }
        foreach ($rel in @("Skyrim_default.ini", "Documents\My Games\Skyrim\SkyrimPrefs.ini", "LocalAppData\Skyrim\Skyrim.ini")) {
            $src = Join-Path $seed $rel
            if (Test-Path $src) {
                $dst = Join-Path $runDir $rel
                New-Item -ItemType Directory -Force -Path (Split-Path -Parent $dst) | Out-Null
                Copy-Item $src $dst -Force
            }
        }
    }
    $compileLog = Join-Path $logDir "${runId}_$name.build.log"
    $jobs = if ($env:HOST_CLANG_JOBS) { [int]$env:HOST_CLANG_JOBS } else { 6 }
    if ($jobs -lt 1) { $jobs = 1 }
    Write-Log "BUILD $name (clang jobs=$jobs, object cache $script:objCache)"
    $pb = Invoke-ClangParallel $clang $spec.Flags $spec.Sources $exe $runDir $jobs
    $buildOut = @($pb.Output)
    $buildCode = [int]$pb.Code
    $buildOut | Out-File -FilePath $compileLog -Encoding utf8
    if ($buildCode -ne 0 -or -not (Test-Path $exe)) {
        Write-Log "COMPILE FAIL: $name (see $compileLog)"
        $failed += $name
        continue
    }
    if ($BuildOnly) {
        Write-Log "BUILD PASS: $name"
        $passed += "build:$name"
        continue
    }
    $savedIrc = $env:N3DS_IRC_PATH
    if (($name -eq "tesv_slice" -or $name -eq "tesv_slice_cube_probe") -and $TesvIrc) { $env:N3DS_IRC_PATH = $TesvIrc }
    else { Remove-Item Env:N3DS_IRC_PATH -ErrorAction SilentlyContinue }
    try {
        if ($name -eq "tesv_slice" -or $name -eq "tesv_slice_cube_probe") {
            Write-Log "tesv_slice game root: $TesvRoot"
        }
        $run = Invoke-TestProcess $exe @($spec.Args) $runDir $TestTimeoutSec
    } finally {
        if ($savedIrc) { $env:N3DS_IRC_PATH = $savedIrc }
        else { Remove-Item Env:N3DS_IRC_PATH -ErrorAction SilentlyContinue }
    }
    $rc = $run.Code
    $runOut = $run.Output
    $runOut | ForEach-Object { Write-Log "  $($_)" }
    if ($run.TimedOut) {
        Write-Log "HOST FAIL: $name timed out after ${TestTimeoutSec}s"
        $failed += $name
        continue
    }
    if ($name -eq "tesv_slice" -or $name -eq "tesv_slice_cube_probe") {
        $diag = ($runOut -join "`n") -match 'first fault: Guest fault at'
        $exit = ($runOut -join "`n") -match '\[guest\] ExitProcess\((\d+)\) from ([0-9a-fA-F]+)'
        if ($diag) {
            Write-Log "HOST DIAG: tesv_slice reached a documented guest fault (not a PASS)"
            $diagnosed += $name
        } elseif ($exit) {
            $code = $Matches[1]; $from = $Matches[2]
            $mb = ($runOut -join "`n") -match '\[messagebox\] (.+)'
            $msg = if ($mb) { $Matches[1].Trim() } else { "" }
            Write-Log "HOST DIAG: guest called ExitProcess($code) from 0x$from$(if($msg){" after messagebox '$msg'"})"
            $diagnosed += $name
        } else {
            Write-Log "HOST FAIL: tesv_slice ended without a diagnosable guest fault (exit $rc)"
            $failed += $name
        }
        continue
    }
    if ($rc -eq 0) {
        Write-Log "HOST PASS: $name"
        $passed += $name
    } else {
        Write-Log "HOST FAIL: $name (exit $rc)"
        $failed += $name
    }
}

Write-Log "PYTHON tests"
$pyTests = @("tools/check_shim_bases.py", "tests/hotpatch_resolver_test.py", "tests/import_bindings_test.py", "tests/slice_pe_test.py", "tests/grow_hybrid_slice_test.py", "tests/instrument_generated_test.py", "tests/skyrim_assets_test.py", "tests/texture_pipeline_test.py", "tests/ir_partition_test.py", "tests/ir_select_rank_test.py", "tests/ir_container_test.py", "tests/menu_harness_test.py", "tests/menu_shader_usage_test.py", "tests/menu_swf_probe_test.py", "tests/menu_swf_assets_test.py", "tests/shader_plan_merge_test.py", "tests/shader_plan_extensions_test.py", "tests/pica_runtime_audit_test.py", "tests/blit_vs_runtime_test.py", "tests/vs_wide_runtime_test.py", "tests/wide_vs_certification_test.py", "tests/shader_draw_resolution_test.py", "tests/vs_plan_catalog_test.py", "tests/multipass_split_test.py", "tests/terrain_multipass_test.py", "tests/world_shader_audit_test.py", "tests/deploy_device_test.py", "tests/stream_index_build_test.py", "tests/save_ess_test.py", "tests/capture_raster_test.py", "tests/capture_info_test.py", "tests/pex_dump_test.py", "source/shader_packs/skinning/test_pack.py", "source/shader_packs/terrain/test_terrain_classes.py", "source/shader_packs/lighting/test_lighting_plans.py", "tests/sm3_phase1_test.py", "tests/sm3_asm_gaps_test.py")
$pyTests += "tests/shader_demand_test.py"
if ($SkipPython) {
    $pyTests = @()
} else {
    $realContainer = "E:\Skyrim_N3DS_build\ir_container\tesv.irc"
    if (Test-Path $realContainer) { $pyTests += "tests/ir_container_growth_test.py" }
}
foreach ($script in $pyTests) {
    if (-not (Test-Path $script)) { continue }
    $out = & $Python $script 2>&1
    $rc = $LASTEXITCODE
    $out | ForEach-Object { Write-Log "  $($_)" }
    if ($rc -eq 0) { $passed += "py:$script" } else { $failed += "py:$script" }
}

Write-Log ("Summary: {0} passed, {1} diagnostic, {2} failed" -f $passed.Count, $diagnosed.Count, $failed.Count)
if ($diagnosed.Count -gt 0) { Write-Log ("Diagnostic (not PASS): " + ($diagnosed -join ", ")) }
if ($failed.Count -gt 0) {
    Write-Log ("Failed: " + ($failed -join ", "))
    exit 1
}
if ($diagnosed.Count -gt 0 -and -not $AllowDiagnosticFault) {
    Write-Log "Failing because a diagnostic fault was produced without -AllowDiagnosticFault"
    exit 2
}
exit 0
