#requires -Version 5.1
<#
.SYNOPSIS
  Assemble the production TESV CIA + SD tree for the New 3DS / Azahar.
.DESCRIPTION
  This packages the real engine path: the TESV slice under the lifted x86
  runtime (build.ps1 -Mode tesv -MemProfile 96x24), not the isolated
  menu_frame/PICA diagnostic harness.

  The SD tree follows docs/CIA_INSTALL.md section 4: TESV.exe, its DLLs, the
  IR container, the two INI roots, and the archive/string/loose sets needed to
  reach StartMenu or the starting cell.  The default archive set is the
  documented StartMenu set (Misc, Shaders, Interface, Textures + Update.bsa);
  -FullData copies every file under the source Data root instead.

  Files are hard-linked when source and destination are on the same volume and
  copied otherwise.  MANIFEST.json records the real size and SHA-256 of every
  payload file, plus the CIA exheader check.

.PARAMETER Cia
  Production 96x24 CIA.  Default: artifacts\cia\Skyrim_N3DS_tesv_96x24_memgate.cia
.PARAMETER OutDir
  Package (SD root) directory.  Default: E:\Skyrim_N3DS_tesv_sd
.PARAMETER SourceSd
  Existing working SD game root used for TESV.exe/DLL/INI/IR and the two INI
  trees.  Default: E:\azahar_sd\Skyrim
.PARAMETER DataRoot
  Retail Data root.  Default: E:\harness_skyrim\Data
.PARAMETER FullData
  Copy/link every file under DataRoot instead of the documented StartMenu set.
.PARAMETER SkipManifestHashes
  Skip per-file SHA-256 in MANIFEST.json (sizes are still recorded).
#>
param(
    [string]$Cia = "",
    [string]$OutDir = "E:\Skyrim_N3DS_tesv_sd",
    [string]$SourceSd = "E:\azahar_sd\Skyrim",
    [string]$DataRoot = "E:\harness_skyrim\Data",
    [switch]$FullData,
    [switch]$SkipManifestHashes
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
if (-not $Cia) { $Cia = Join-Path $root "artifacts\cia\Skyrim_N3DS_tesv_96x24_memgate.cia" }

foreach ($p in @($Cia, $SourceSd, $DataRoot)) {
    if (-not (Test-Path -LiteralPath $p)) { throw "Missing input: $p" }
}

function Read-CiaExHeader([string]$path) {
    $b = [IO.File]::ReadAllBytes($path)
    $ascii = [Text.Encoding]::ASCII.GetString($b)
    $magicAt = $ascii.IndexOf("NCCH")
    if ($magicAt -lt 0x100) { throw "No NCCH magic in $path" }
    $ncch = $magicAt - 0x100
    if ([Text.Encoding]::ASCII.GetString($b, $ncch + 0x100, 4) -ne "NCCH") {
        throw "NCCH magic is not at signature+0x100 in $path"
    }
    $ex = $ncch + 0x200
    $exSize = [BitConverter]::ToUInt32($b, $ncch + 0x180)
    if ($exSize -ne 0x400) { throw "Unexpected exheader size 0x$($exSize.ToString('X'))" }
    $flags = [uint32]$b[$ex + 0x20C]
    $modeExt = [uint32]$b[$ex + 0x20D]
    $mode = [uint32]$b[$ex + 0x20E]
    $stack = [BitConverter]::ToUInt32($b, $ex + 0x1C)
    $titleId = [BitConverter]::ToUInt64($b, $ncch + 0x108)
    $problems = @()
    if ($flags -ne 0x03) { $problems += "exheader+0x20C=0x$($flags.ToString('X2')), expected 0x03 (804MHz + L2)" }
    if ($modeExt -ne 0x02) { $problems += "exheader+0x20D=0x$($modeExt.ToString('X2')), expected 0x02 (178MB)" }
    if ($mode -ne 0x24) { $problems += "exheader+0x20E=0x$($mode.ToString('X2')), expected 0x24 (96MB Application)" }
    if ($stack -ne 0x40000) { $problems += "exheader+0x1C=0x$($stack.ToString('X')), expected 0x40000 (256 KiB stack)" }
    if ($titleId -ne 0x000400000F0D5900L) { $problems += ("title id {0:X16}, expected 000400000F0D5900" -f $titleId) }
    if ($problems.Count) { throw ("CIA exheader check failed:`n  " + ($problems -join "`n  ")) }
    [pscustomobject]@{
        title_id        = ('{0:X16}' -f $titleId)
        ncch_offset     = ('0x{0:X}' -f $ncch)
        content_bytes   = [BitConverter]::ToUInt32($b, $ncch + 0x104) * 0x200
        exheader_offset = ('0x{0:X}' -f $ex)
        exheader_bytes  = $exSize
        stack_bytes     = $stack
        flag_byte       = ('0x{0:X2}' -f $flags)
        sysmode_ext     = ('0x{0:X2}' -f $modeExt)
        sysmode         = ('0x{0:X2}' -f $mode)
    }
}

$ciaInfo = Read-CiaExHeader $Cia
$ciaHash = (Get-FileHash -LiteralPath $Cia -Algorithm SHA256).Hash.ToLower()

$sdOut = Join-Path $OutDir "Skyrim"
$dataOut = Join-Path $sdOut "Data"
$ciasOut = Join-Path $OutDir "cias"
foreach ($d in @($sdOut, $dataOut, $ciasOut)) { New-Item -ItemType Directory -Force -Path $d | Out-Null }

$script:payload = New-Object System.Collections.ArrayList

function Link-File([string]$src, [string]$dst, [string]$rel) {
    $srcFull = (Resolve-Path -LiteralPath $src).Path
    $dstFull = [IO.Path]::GetFullPath($dst)
    if ($srcFull -eq $dstFull) { return }
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $dst) | Out-Null
    if (Test-Path -LiteralPath $dst) { Remove-Item -LiteralPath $dst -Force }
    $link = "copy"
    if ((Split-Path -Qualifier $srcFull) -eq (Split-Path -Qualifier $dstFull)) {
        try {
            New-Item -ItemType HardLink -Path $dst -Target $srcFull -ErrorAction Stop | Out-Null
            $link = "hardlink"
        } catch { }
    }
    if ($link -eq "copy") { Copy-Item -LiteralPath $src -Destination $dst -Force }
    $size = (Get-Item -LiteralPath $dst).Length
    $sha = if ($SkipManifestHashes) { "" } else { (Get-FileHash -LiteralPath $dst -Algorithm SHA256).Hash.ToLower() }
    [void]$script:payload.Add([pscustomobject]@{ path = $rel; bytes = $size; sha256 = $sha; link = $link })
}

function Link-Tree([string]$srcDir, [string]$dstDir, [string]$relBase) {
    foreach ($f in Get-ChildItem -LiteralPath $srcDir -Recurse -File) {
        $rel = $f.FullName.Substring($srcDir.Length).TrimStart('\', '/')
        $rel = "$relBase/$($rel.Replace('\', '/'))"
        Link-File $f.FullName (Join-Path $dstDir $rel.Substring($relBase.Length).TrimStart('/')) $rel
    }
}

# Root files the TESV slice needs.
$rootFiles = @(
    "TESV.exe", "binkw32.dll", "d3dx9_42.dll", "steam_api.dll", "X3DAudio1_7.dll"
)
foreach ($f in $rootFiles) {
    Link-File (Join-Path $SourceSd $f) (Join-Path $sdOut $f) "Skyrim/$f"
}
Link-File (Join-Path $SourceSd "ir\tesv.irc") (Join-Path $sdOut "ir\tesv.irc") "Skyrim/ir/tesv.irc"

# Data: the documented StartMenu set, or the whole Data root.
$dataFiles = @(
    "Skyrim.esm", "Update.esm", "Update.bsa",
    "Skyrim - Misc.bsa", "Skyrim - Shaders.bsa", "Skyrim - Interface.bsa", "Skyrim - Textures.bsa"
)
if ($FullData) {
    foreach ($f in Get-ChildItem -LiteralPath $DataRoot -Recurse -File) {
        $rel = $f.FullName.Substring($DataRoot.Length).TrimStart('\', '/')
        Link-File $f.FullName (Join-Path $dataOut $rel) ("Skyrim/Data/" + $rel.Replace('\', '/'))
    }
} else {
    foreach ($f in $dataFiles) {
        Link-File (Join-Path $DataRoot $f) (Join-Path $dataOut $f) "Skyrim/Data/$f"
    }
    Link-Tree (Join-Path $DataRoot "Strings") (Join-Path $dataOut "Strings") "Skyrim/Data/Strings"
    foreach ($d in @("Interface", "textures")) {
        $src = Join-Path $DataRoot $d
        if (Test-Path -LiteralPath $src) { Link-Tree $src (Join-Path $dataOut $d) "Skyrim/Data/$d" }
    }
}

# INI trees: keep the measured 400x240/profile settings, remove the cell
# starting point and use the documented StartMenu archive list.
$menuArchiveList = "Skyrim - Misc.bsa, Skyrim - Shaders.bsa, Skyrim - Interface.bsa, Skyrim - Textures.bsa"
$rootIni = @"
[General]
sLanguage=ENGLISH
sIntroSequence=
bPreloadIntroSequence=0

[Archive]
sResourceArchiveList=$menuArchiveList
"@
$rootIniPath = Join-Path $sdOut "Skyrim.ini"
$rootIni | Set-Content -LiteralPath $rootIniPath -Encoding ASCII
[void]$script:payload.Add([pscustomobject]@{ path = "Skyrim/Skyrim.ini"; bytes = (Get-Item $rootIniPath).Length; sha256 = (Get-FileHash $rootIniPath -Algorithm SHA256).Hash.ToLower(); link = "written" })

$docSrc = Join-Path $SourceSd "Documents\My Games\Skyrim"
$docOut = Join-Path $sdOut "Documents\My Games\Skyrim"
New-Item -ItemType Directory -Force -Path $docOut | Out-Null
$prefsSrc = Join-Path $docSrc "SkyrimPrefs.ini"
Link-File $prefsSrc (Join-Path $docOut "SkyrimPrefs.ini") "Skyrim/Documents/My Games/Skyrim/SkyrimPrefs.ini"
$docIniSrc = Join-Path $docSrc "Skyrim.INI"
if (Test-Path -LiteralPath $docIniSrc) {
    $doc = Get-Content -LiteralPath $docIniSrc -Raw
    $doc = $doc -replace '(?m)^\s*sStartingCell\s*=.*\r?\n?', ''
    if ($doc -notmatch '(?m)^\s*sIntroSequence\s*=') {
        $doc = $doc -replace '(?m)^(sLanguage\s*=.*)$', "`$1`r`nsIntroSequence=`r`nbPreloadIntroSequence=0"
    }
    $docIniOut = Join-Path $docOut "Skyrim.INI"
    $doc | Set-Content -LiteralPath $docIniOut -Encoding ASCII
    [void]$script:payload.Add([pscustomobject]@{ path = "Skyrim/Documents/My Games/Skyrim/Skyrim.INI"; bytes = (Get-Item $docIniOut).Length; sha256 = (Get-FileHash $docIniOut -Algorithm SHA256).Hash.ToLower(); link = "edited" })
}

$localSrc = Join-Path $SourceSd "LocalAppData\Skyrim\Skyrim.ini"
$localOut = Join-Path $sdOut "LocalAppData\Skyrim\Skyrim.ini"
New-Item -ItemType Directory -Force -Path (Split-Path -Parent $localOut) | Out-Null
$local = Get-Content -LiteralPath $localSrc -Raw
$local = $local -replace '(?m)^\s*sResourceArchiveList\s*=.*$', "sResourceArchiveList=$menuArchiveList"
$local = $local -replace '(?m)^\s*sResourceArchiveList2\s*=.*$', 'sResourceArchiveList2='
$local | Set-Content -LiteralPath $localOut -Encoding ASCII
[void]$script:payload.Add([pscustomobject]@{ path = "Skyrim/LocalAppData/Skyrim/Skyrim.ini"; bytes = (Get-Item $localOut).Length; sha256 = (Get-FileHash $localOut -Algorithm SHA256).Hash.ToLower(); link = "edited" })

# Device flags: budget + device-side menu trace.  No capability probe.
"32" | Set-Content -LiteralPath (Join-Path $sdOut "tesv_d3d9_budget.txt") -Encoding ASCII
Set-Content -LiteralPath (Join-Path $sdOut "tesv_trace.flag") -Value "" -Encoding ASCII
foreach ($f in @("tesv_d3d9_budget.txt", "tesv_trace.flag")) {
    $p = Join-Path $sdOut $f
    [void]$script:payload.Add([pscustomobject]@{ path = "Skyrim/$f"; bytes = (Get-Item $p).Length; sha256 = (Get-FileHash $p -Algorithm SHA256).Hash.ToLower(); link = "written" })
}

$cfgSrc = Join-Path $root "artifacts\cia\Skyrim_N3DS.cfg"
$cfgOut = Join-Path $OutDir "Skyrim_N3DS.cfg"
Copy-Item -LiteralPath $cfgSrc -Destination $cfgOut -Force
[void]$script:payload.Add([pscustomobject]@{ path = "Skyrim_N3DS.cfg"; bytes = (Get-Item $cfgOut).Length; sha256 = (Get-FileHash $cfgOut -Algorithm SHA256).Hash.ToLower(); link = "copy" })

$ciaDst = Join-Path $ciasOut ([IO.Path]::GetFileName($Cia))
Link-File $Cia $ciaDst ("cias/" + [IO.Path]::GetFileName($Cia))

$readme = @'
Skyrim N3DS - production TESV CIA + SD package (New 3DS / Azahar)

WHAT THIS IS
  The real engine path: the TESV startup slice under the lifted x86 runtime,
  built with -Mode tesv -MemProfile 96x24.  It boots TESV.exe and runs the
  engine's own startup/menu/load code.  It does NOT use the isolated
  menu_frame/PICA diagnostic harness.

FILES
  cias\Skyrim_N3DS_tesv_96x24_memgate.cia   install this title
  Skyrim\                                   game root (TESV.exe, DLLs, INIs, IR, Data)
  Skyrim_N3DS.cfg                           device runtime settings (SD root)

INSTALL
  1. Copy "cias", "Skyrim" and "Skyrim_N3DS.cfg" to the SD card root.
     FAT32: copy real files; do not copy junctions.
  2. Install the CIA with FBI/GodMode9 (hardware, New 3DS CFW) or Azahar
     File > Install CIA..., or:
       azahar.exe -i "<path>\Skyrim_N3DS_tesv_96x24_memgate.cia"
  3. Launch the installed "Skyrim N3DS" title.

WHAT TO EXPECT (measured)
  The engine logs to sdmc:/Skyrim_N3DS_stderr.log and
  sdmc:/Skyrim_N3DS_mem.log.  The current frontier is the D3D9 renderer gate,
  not a drawn menu.  With the honest DevCaps (no caps probe) the engine exits:

    [d3d9] GetDeviceCaps: device type is not D3DDEVTYPE_HAL
    [messagebox] Failed to initialize renderer.
    Hardware T&L required but not supported by Adapter.
    exit code=0 from=0069107d

  It does boot the real engine and report app_region=178 MiB, guest_used about
  36 MB, and the IR container (90,903 functions).  On Azahar the engine reached
  this gate in about 11 minutes; the capture window was left open longer.
  Do not call it stuck early.

  Engine proof to look for:
    [d3d9] Present: frame=N draws=M     (M>0 is a real draw; M=0 is not)
    [menu] enter 00876f60                (StartMenu creation)
  A screenshot alone is not proof.

LOCAL BUILD ONLY - the CIA, BSA and data are derived from the owner's game
files.  Do not distribute.
'@
$readmePath = Join-Path $OutDir "README.txt"
$readme | Set-Content -LiteralPath $readmePath -Encoding ASCII
[void]$script:payload.Add([pscustomobject]@{ path = "README.txt"; bytes = (Get-Item $readmePath).Length; sha256 = (Get-FileHash $readmePath -Algorithm SHA256).Hash.ToLower(); link = "written" })

$manifest = [ordered]@{
    package = "Skyrim_N3DS_tesv_sd"
    created_at = [DateTime]::Now.ToString("o")
    purpose = "Production TESV 96x24 CIA + documented StartMenu SD tree (real engine path)"
    not = "This is not the menu_frame/PICA diagnostic harness."
    artifact = [ordered]@{
        cia = $ciaDst
        cia_bytes = (Get-Item $ciaDst).Length
        cia_sha256 = $ciaHash
        title_id = $ciaInfo.title_id
        content_bytes = $ciaInfo.content_bytes
        exheader = [ordered]@{
            offset = $ciaInfo.exheader_offset
            bytes = $ciaInfo.exheader_bytes
            stack_bytes = ('0x{0:X}' -f $ciaInfo.stack_bytes)
            cpu_and_l2_byte = $ciaInfo.flag_byte
            system_mode_ext = $ciaInfo.sysmode_ext
            system_mode = $ciaInfo.sysmode
            checked = "804MHz + L2, 178MB region, 96MB Application, 256KiB stack, title 000400000F0D5900"
        }
    }
    data = [ordered]@{
        source_sd = (Resolve-Path -LiteralPath $SourceSd).Path
        source_data = (Resolve-Path -LiteralPath $DataRoot).Path
        mode = if ($FullData) { "full" } else { "documented StartMenu set" }
        archive_list = $menuArchiveList
        note = "Root/LocalAppData INIs use the documented StartMenu list; sStartingCell is removed from Documents\...\Skyrim.INI."
    }
    files = @($script:payload)
    note = "Local build only. Contains generated code and retail-derived data; do not distribute."
}
$manifestPath = Join-Path $OutDir "MANIFEST.json"
$manifest | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath $manifestPath -Encoding utf8

Write-Host ""
Write-Host "Package:  $OutDir"
Write-Host "CIA:      $ciaDst ($((Get-Item $ciaDst).Length) bytes)"
Write-Host "SHA-256:  $ciaHash"
Write-Host "Title ID: $($ciaInfo.title_id)"
Write-Host "Exheader: 804MHz+L2 (0x$($ciaInfo.flag_byte.Substring(2))), 178MB (0x$($ciaInfo.sysmode_ext.Substring(2))), 96MB App (0x$($ciaInfo.sysmode.Substring(2))), stack 0x$($ciaInfo.stack_bytes.ToString('X'))"
Write-Host "Data:     $($manifest.data.mode), archive list = $menuArchiveList"
Write-Host "Manifest: $manifestPath"
exit 0
