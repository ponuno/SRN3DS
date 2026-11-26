#requires -Version 5.1
<#
.SYNOPSIS
  Land an agent branch onto main commit by commit.

.DESCRIPTION
  Cherry-picks every commit in <Branch> that is not yet in main, one at a time
  and in order.  A conflict confined to docs/PORT_LOG.md is resolved
  automatically: the agent's new numbered table rows are appended after the
  last numbered row, renumbered, and every existing line is kept (see
  tools/resolve_port_log.py).  A conflict in any other file aborts the pick and
  prints the conflicted paths; nothing is pushed unless -Push is given.

  The script finds the worktree that has main checked out, refuses to run on a
  dirty main tree, and optionally runs the targeted or full host suite after
  the picks.

.PARAMETER Branch
  Branch to land.  If omitted, -Worktree's current branch is used.
.PARAMETER Worktree
  Optional path to the agent's worktree.  Used to detect the branch and to warn
  about uncommitted work.  The picks still happen in the main worktree.
.PARAMETER NoPush
  Never push (the default).  Kept explicit so callers can state the intent.
.PARAMETER Push
  Push main to the remote after a successful landing.  Requires -Push; -NoPush
  always wins.
.PARAMETER Tests
  Targeted C test names for run_host_tests.ps1 (comma separated or repeated).
.PARAMETER Full
  Run the full host suite via tools/run_host_tests_parallel.ps1 (falls back to
  the sequential runner if the parallel script is absent).
.EXAMPLE
  powershell -ExecutionPolicy Bypass -File tools\land_agent.ps1 `
    -Branch menu-fonts -Worktree C:\Users\vasya\Documents\Skyrim_N3DS_wt\menu-fonts `
    -Full -NoPush
#>
param(
    [string]$Branch = "",
    [string]$Worktree = "",
    [switch]$NoPush,
    [switch]$Push,
    [string]$Remote = "origin",
    [Alias('Test')][string[]]$Tests = @(),
    [switch]$Full,
    [switch]$SkipPython,
    [string]$Python = "",
    [string]$TesvSliceGen = "",
    [string]$TesvIrc = "",
    [string]$OutDir = "",
    [int]$Jobs = 4,
    [switch]$AllowDirtyWorktree,
    [switch]$DryRun
)

$ErrorActionPreference = "Continue"

function Log([string]$text) {
    Write-Host ("[land {0}] {1}" -f (Get-Date -Format "HH:mm:ss"), $text)
}

function Quote-Arg([string]$s) {
    if ($s -match '[\s"]') { return '"' + ($s -replace '"', '\"') + '"' }
    return $s
}

$scriptRoot = $PSScriptRoot
$repo = (& git -C (Split-Path -Parent $scriptRoot) rev-parse --show-toplevel 2>$null)
if ($LASTEXITCODE -ne 0 -or -not $repo) { throw "not inside a git worktree: $scriptRoot" }
$repo = $repo.Trim()

function Invoke-GitCmd([string[]]$GitArgs) {
    $out = & git -C $script:mainRoot @GitArgs 2>&1
    return [pscustomobject]@{ Code = $LASTEXITCODE; Output = @($out) }
}

function Invoke-GitText([string[]]$GitArgs) {
    $r = Invoke-GitCmd $GitArgs
    if ($r.Code -ne 0) { throw "git $($GitArgs -join ' ') failed ($($r.Code)):`n$($r.Output -join "`n")" }
    return (@($r.Output) -join "`n").Trim()
}

function Convert-GitPath([string]$p) {
    $p = $p.Trim()
    if ($p -match '^/([a-zA-Z])/(.*)$') {
        return ($Matches[1] + ":\" + $Matches[2].Replace('/', '\'))
    }
    if ($p -match '^/home/([^/]+)/(.*)$' -and $Matches[1] -eq $env:USERNAME) {
        return (Join-Path $env:USERPROFILE $Matches[2].Replace('/', '\'))
    }
    return $p.Replace('/', '\')
}

$repo = [System.IO.Path]::GetFullPath((Convert-GitPath $repo))

function Get-Worktrees {
    $text = (& git -C $repo worktree list --porcelain) -join "`n"
    $items = @()
    foreach ($block in ($text -split "`n`n")) {
        if (-not $block.Trim()) { continue }
        $path = $null; $branch = $null
        foreach ($line in ($block -split "`n")) {
            if ($line -match '^worktree (.+)$') { $path = $Matches[1].Trim() }
            elseif ($line -match '^branch (.+)$') { $branch = $Matches[1].Trim() }
        }
        if ($path) {
            $full = [System.IO.Path]::GetFullPath((Convert-GitPath $path))
            $items += [pscustomobject]@{ Path = $full; Branch = $branch }
        }
    }
    return $items
}

$worktrees = @(Get-Worktrees)

# The main worktree is the parent of the common .git directory.  Prefer that
# over parsing "git worktree list", whose paths can be MSYS-style on Windows.
$mainWt = $null
$common = ("" + (& git -C $repo rev-parse --git-common-dir 2>$null)).Trim()
if ($LASTEXITCODE -eq 0 -and $common) {
    $common = Convert-GitPath $common
    if (-not [System.IO.Path]::IsPathRooted($common)) { $common = Join-Path $repo $common }
    $candidate = Split-Path -Parent ([System.IO.Path]::GetFullPath($common))
    if (Test-Path -LiteralPath $candidate) {
        $candBranch = ("" + (& git -C $candidate symbolic-ref --short HEAD 2>$null)).Trim()
        if ($candBranch -eq "main") {
            $mainWt = [pscustomobject]@{ Path = $candidate; Branch = "refs/heads/main" }
        }
    }
}
if (-not $mainWt) {
    $mainWt = $worktrees | Where-Object { $_.Branch -eq "refs/heads/main" } | Select-Object -First 1
}
if (-not $mainWt) {
    $curBranch = ("" + (& git -C $repo symbolic-ref --short HEAD 2>$null)).Trim()
    if ($curBranch -eq "main") {
        $mainWt = [pscustomobject]@{ Path = $repo; Branch = "refs/heads/main" }
    }
}
if (-not $mainWt) { throw "no worktree has main checked out; check out main in one worktree first" }
$script:mainRoot = $mainWt.Path
if ([System.IO.Path]::GetFullPath($repo) -ne $script:mainRoot) {
    Log "main worktree: $script:mainRoot (script ran from $repo)"
}

# ---------------------------------------------------------------- branch
$agentRoot = $repo
if ($Worktree) {
    $agentRoot = [System.IO.Path]::GetFullPath($Worktree)
    if (-not (Test-Path -LiteralPath $agentRoot)) { throw "worktree not found: $agentRoot" }
    $wtTop = (& git -C $agentRoot rev-parse --show-toplevel 2>$null)
    if ($LASTEXITCODE -ne 0) { throw "not a git worktree: $agentRoot" }
    $wtTop = [System.IO.Path]::GetFullPath((Convert-GitPath $wtTop.Trim()))
    if (-not ($worktrees | Where-Object { $_.Path -eq $wtTop })) {
        throw "$wtTop is not a worktree of this repository"
    }
    $agentRoot = $wtTop
}

if (-not $Branch) {
    $Branch = (& git -C $agentRoot rev-parse --abbrev-ref HEAD 2>$null)
    if ($LASTEXITCODE -ne 0) { throw "cannot detect branch in $agentRoot; pass -Branch" }
    $Branch = $Branch.Trim()
}
if ($Branch -eq "main" -or $Branch -eq "refs/heads/main") { throw "refusing to land main onto itself" }
$branchSha = (& git -C $script:mainRoot rev-parse --verify $Branch 2>$null)
if ($LASTEXITCODE -ne 0) { throw "unknown branch/commit: $Branch" }
$branchSha = $branchSha.Trim()

$wtBranch = (& git -C $agentRoot rev-parse --abbrev-ref HEAD 2>$null)
if ($Worktree -and $LASTEXITCODE -eq 0 -and $wtBranch -and $wtBranch.Trim() -ne $Branch) {
    throw "-Worktree has '$($wtBranch.Trim())' checked out, but -Branch is '$Branch'"
}

if ($Worktree) {
    $dirtyWt = @(& git -C $agentRoot status --porcelain 2>$null | Where-Object { $_ })
    if ($dirtyWt.Count -gt 0 -and -not $AllowDirtyWorktree) {
        Log "agent worktree has uncommitted changes (landing committed commits only):"
        $dirtyWt | Select-Object -First 20 | ForEach-Object { Write-Host "  $_" }
        throw "refusing a partial landing; commit the worktree or pass -AllowDirtyWorktree"
    }
}

# ---------------------------------------------------------------- preflight
$cur = ("" + (& git -C $script:mainRoot symbolic-ref --short HEAD 2>$null)).Trim()
if ($cur -ne "main") { throw "main worktree is on '$cur', expected main" }
$mainStatus = @(& git -C $script:mainRoot status --porcelain | Where-Object { $_ })
if ($mainStatus.Count -gt 0) {
    Log "main worktree is dirty:"
    $mainStatus | Select-Object -First 20 | ForEach-Object { Write-Host "  $_" }
    throw "commit/stash main first; land_agent will not mix local edits with picks"
}
$mergeCommits = @(& git -C $script:mainRoot rev-list --merges "main..$Branch")
if ($mergeCommits.Count -gt 0) {
    throw "$Branch contains merge commits; rebase it to a linear history before landing"
}
$commits = @(& git -C $script:mainRoot rev-list --reverse --topo-order "main..$Branch")
if ($commits.Count -eq 0) {
    Log "$Branch is already contained in main ($branchSha); nothing to land"
    exit 0
}

# Cherry-picked commits get new SHAs; -x records the source.  Also accept
# plain patch-equivalence (git cherry) for branches merged by other tools.
$equiv = @{}
foreach ($line in @(& git -C $script:mainRoot cherry main $Branch)) {
    if ($line -match '^-\s+([0-9a-fA-F]+)') { $equiv[$Matches[1]] = $true }
}
$mainMsgs = (@(& git -C $script:mainRoot log --format='%B' -n 1000) -join "`n")
$todo = @()
foreach ($sha in $commits) {
    if ($equiv.ContainsKey($sha)) { Log "skip $($sha.Substring(0,12)) (patch already in main)"; continue }
    if ($mainMsgs.Contains("(cherry picked from commit $sha)")) {
        Log "skip $($sha.Substring(0,12)) (cherry-picked into main)"
        continue
    }
    $todo += $sha
}
if ($todo.Count -eq 0) {
    Log "$Branch has no commits left to land (already cherry-picked)"
    exit 0
}
Log ("branch {0} at {1}: {2} commit(s) to pick" -f $Branch, $branchSha.Substring(0, 12), $todo.Count)
foreach ($sha in $todo) {
    $subject = (& git -C $script:mainRoot log -1 --format='%h %s' $sha)
    Write-Host "  $subject"
}
if ($DryRun) { Log "-DryRun: no cherry-pick performed"; exit 0 }

# ---------------------------------------------------------------- picks
# The resolver needs a native Windows Python.  `python` on PATH can be the
# devkitPro/MSYS2 build, which cannot open "E:\..." paths, so probe candidates
# and keep the first one that reports a real Windows sys.executable.
function Get-NativePython([string]$exe, [string[]]$prefix = @()) {
    if (-not (Get-Command $exe -ErrorAction SilentlyContinue)) { return $null }
    $out = & $exe @prefix -c "import sys; print(sys.executable)" 2>$null
    if ($LASTEXITCODE -ne 0) { return $null }
    $p = ("" + (@($out) | Select-Object -Last 1)).Trim()
    if ($p -match 'msys|devkitPro') { return $null }
    if ($p -notmatch '^[A-Za-z]:[\\/]') { return $null }
    return $p
}
$pythonExe = if ($Python) { $Python } else {
    $venv = Join-Path $script:mainRoot ".venv\Scripts\python.exe"
    if (Test-Path $venv) {
        $venv
    } else {
        $found = Get-NativePython "python"
        if (-not $found) { $found = Get-NativePython "py" @("-3") }
        if ($found) { $found } else { "python" }
    }
}
$tmpRoot = if (Test-Path "E:\") { "E:\host_land_tmp" } else { Join-Path ([System.IO.Path]::GetTempPath()) "host_land" }
$tmp = Join-Path $tmpRoot ("land_$PID")
New-Item -ItemType Directory -Force -Path $tmp | Out-Null
$editor = Join-Path $tmp "editor.cmd"
Set-Content -LiteralPath $editor -Value "@exit /b 0" -Encoding Ascii
$oldEditor = $env:GIT_EDITOR
$env:GIT_EDITOR = $editor
$resolvedCount = 0
$picked = @()

try {
    foreach ($sha in $todo) {
        $short = $sha.Substring(0, 12)
        Log "cherry-pick $short"
        $cp = Invoke-GitCmd @("cherry-pick", "-x", $sha)
        if ($cp.Code -eq 0) {
            $picked += $sha
            continue
        }

        $unmerged = @(& git -C $script:mainRoot diff --name-only --diff-filter=U |
            ForEach-Object { $_.Trim().Replace('\', '/') } | Where-Object { $_ })
        Log ("conflict in: " + ($unmerged -join ", "))

        if ($unmerged.Count -ne 1 -or $unmerged[0] -ne "docs/PORT_LOG.md") {
            if ($unmerged.Count -gt 0) {
                Log "code/docs conflict outside docs/PORT_LOG.md; aborting the pick"
                foreach ($f in $unmerged) { Write-Host "  $f" }
            } else {
                Log "cherry-pick failed without an unmerged path:"
                $cp.Output | Select-Object -Last 20 | ForEach-Object { Write-Host "  $_" }
            }
            & git -C $script:mainRoot cherry-pick --abort 2>$null | Out-Null
            throw "stopped at $short; main was restored to its previous tip"
        }

        $ours = Join-Path $tmp "PORT_LOG.ours.md"
        $theirs = Join-Path $tmp "PORT_LOG.theirs.md"
        $baseFile = Join-Path $tmp "PORT_LOG.base.md"
        $err = Join-Path $tmp "git.err"
        $p1 = Start-Process -FilePath "git" -ArgumentList ("-C " + (Quote-Arg $script:mainRoot) + " show HEAD:docs/PORT_LOG.md") `
            -RedirectStandardOutput $ours -RedirectStandardError $err -NoNewWindow -Wait -PassThru
        if ($p1.ExitCode -ne 0) { throw "git show ours failed: $(Get-Content $err -Raw)" }
        $p2 = Start-Process -FilePath "git" -ArgumentList ("-C " + (Quote-Arg $script:mainRoot) + " show " + (Quote-Arg "${sha}:docs/PORT_LOG.md")) `
            -RedirectStandardOutput $theirs -RedirectStandardError $err -NoNewWindow -Wait -PassThru
        if ($p2.ExitCode -ne 0) { throw "git show theirs failed: $(Get-Content $err -Raw)" }
        $p3 = Start-Process -FilePath "git" -ArgumentList ("-C " + (Quote-Arg $script:mainRoot) + " show " + (Quote-Arg "${sha}^:docs/PORT_LOG.md")) `
            -RedirectStandardOutput $baseFile -RedirectStandardError $err -NoNewWindow -Wait -PassThru
        if ($p3.ExitCode -ne 0) { throw "git show base failed: $(Get-Content $err -Raw)" }

        & $pythonExe (Join-Path $PSScriptRoot "resolve_port_log.py") --file (Join-Path $script:mainRoot "docs/PORT_LOG.md") --ours $ours --theirs $theirs --base $baseFile
        if ($LASTEXITCODE -ne 0) {
            & git -C $script:mainRoot cherry-pick --abort 2>$null | Out-Null
            throw "PORT_LOG.md could not be resolved safely; main was restored"
        }
        $markers = @(Select-String -LiteralPath (Join-Path $script:mainRoot "docs/PORT_LOG.md") -Pattern '^(<<<<<<<|=======|>>>>>>>)' -ErrorAction SilentlyContinue)
        if ($markers.Count -gt 0) { throw "conflict markers remain after resolution" }

        $add = Invoke-GitCmd @("add", "docs/PORT_LOG.md")
        if ($add.Code -ne 0) { throw "git add docs/PORT_LOG.md failed" }
        $cont = Invoke-GitCmd @("cherry-pick", "--continue")
        if ($cont.Code -ne 0) {
            $cont.Output | Select-Object -Last 20 | ForEach-Object { Write-Host "  $_" }
            & git -C $script:mainRoot cherry-pick --abort 2>$null | Out-Null
            throw "cherry-pick --continue failed for $short; main was restored"
        }
        $resolvedCount += 1
        $picked += $sha
    }
} finally {
    if ($null -eq $oldEditor) { Remove-Item Env:GIT_EDITOR -ErrorAction SilentlyContinue }
    else { $env:GIT_EDITOR = $oldEditor }
    Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue
}

Log ("landed {0}/{1} commit(s); {2} PORT_LOG conflict(s) auto-resolved" -f $picked.Count, $todo.Count, $resolvedCount)
$head = (& git -C $script:mainRoot log -1 --format='%h %s')
Log "main tip: $head"

# ---------------------------------------------------------------- tests
$testExit = 0
if ($Full -or $Tests.Count -gt 0) {
    if (-not $OutDir) {
        $OutDir = if (Test-Path "E:\") { "E:\host_land" } else { Join-Path $script:mainRoot "build_host_land" }
    }
    Push-Location $script:mainRoot
    try {
        if ($Full) {
            $par = Join-Path $script:mainRoot "tools\run_host_tests_parallel.ps1"
            if (Test-Path $par) {
                $runArgs = @("-NoProfile", "-ExecutionPolicy", "Bypass", "-File", $par, "-Jobs", "$Jobs", "-OutDir", $OutDir)
                if ($Python) { $runArgs += @("-Python", $Python) }
                if ($TesvSliceGen) { $runArgs += @("-TesvSliceGen", $TesvSliceGen) }
                if ($TesvIrc) { $runArgs += @("-TesvIrc", $TesvIrc) }
                if ($SkipPython) { $runArgs += "-SkipPython" }
                Log "full suite: run_host_tests_parallel.ps1 -Jobs $Jobs"
            } else {
                $seq = Join-Path $script:mainRoot "tools\run_host_tests.ps1"
                $runArgs = @("-NoProfile", "-ExecutionPolicy", "Bypass", "-File", $seq, "-OutDir", $OutDir)
                if ($Python) { $runArgs += @("-Python", $Python) }
                if ($TesvSliceGen) { $runArgs += @("-TesvSliceGen", $TesvSliceGen) }
                if ($TesvIrc) { $runArgs += @("-TesvIrc", $TesvIrc) }
                if ($SkipPython) { $runArgs += "-SkipPython" }
                Log "full suite: run_host_tests.ps1 (parallel script absent)"
            }
        } else {
            $seq = Join-Path $script:mainRoot "tools\run_host_tests.ps1"
            $runArgs = @("-NoProfile", "-ExecutionPolicy", "Bypass", "-File", $seq,
                      "-Only", ($Tests -join ','), "-SkipPython", "-OutDir", $OutDir)
            if ($Python) { $runArgs += @("-Python", $Python) }
            if ($TesvSliceGen) { $runArgs += @("-TesvSliceGen", $TesvSliceGen) }
            if ($TesvIrc) { $runArgs += @("-TesvIrc", $TesvIrc) }
            Log ("targeted suite: " + ($Tests -join ','))
        }
        & powershell @runArgs
        $testExit = $LASTEXITCODE
    } finally {
        Pop-Location
    }
    if ($testExit -ne 0) {
        Log "tests failed (exit $testExit); the picks are committed, fix or revert explicitly"
        exit $testExit
    }
    Log "tests passed"
}

# ---------------------------------------------------------------- push
if ($Push -and -not $NoPush) {
    $remoteUrl = (& git -C $script:mainRoot remote get-url $Remote 2>$null)
    if ($LASTEXITCODE -ne 0) { throw "remote '$Remote' not configured; not pushed" }
    Log "pushing main to $Remote ($remoteUrl)"
    & git -C $script:mainRoot push $Remote main
    if ($LASTEXITCODE -ne 0) { throw "git push failed" }
    Log "pushed"
} else {
    Log "not pushed (pass -Push to allow it; -NoPush forces this off)"
}

exit 0
