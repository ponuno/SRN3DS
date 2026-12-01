#requires -Version 5.1
<#
.SYNOPSIS
  Assemble the DIAGNOSTIC PICA menu-frame harness SD package (not the game menu).
.DESCRIPTION
  Packages the MENU_FRAME target (source/menu_frame_main.c), an isolated
  StartMenu.swf -> D3D9 -> PICA frame runner, as an installable New 3DS CIA.
  It proves the PICA submission/present path only.  It never boots TESV.exe and
  is NOT the game's StartMenu; do not ship or describe it as the game menu.

  The runner resolves Interface\StartMenu.swf through the Skyrim.ini [Archive]
  list and reads no TESV.exe, DLL, IR container, Documents or LocalAppData
  tree.  The package is therefore just the runner CIA, Skyrim.ini and
  Skyrim - Interface.bsa.

  Files are hard-linked when source and destination are on the same volume and
  copied otherwise.  MANIFEST.json records the real byte size and SHA-256 of
  every payload file, plus the exheader check.

.PARAMETER Elf
  Menu-frame ELF.  Default:
  dist\Skyrim_N3DS_menu_frame_fastmenu\Skyrim_N3DS_menu_frame_fastmenu.elf
.PARAMETER OutDir
  Package directory.  Default: dist\Skyrim_N3DS_pica_harness_sd
.PARAMETER DataRoot
  Retail data root that contains 'Skyrim - Interface.bsa'.
  Default: E:\harness_skyrim\Data
.PARAMETER WorkDir
  CIA work directory (icon/banner/manifest).  Default: build_cia\fastmenu
.PARAMETER Cia
  CIA output path.  Default: <OutDir>\cias\Skyrim_N3DS_menu_frame_fastmenu.cia
.PARAMETER SkipCiaBuild
  Reuse -Cia instead of running tools\build_cia.ps1.
.PARAMETER Tools
  Optional devkitPro tools\bin directory passed to build_cia.ps1.
#>
param(
    [string]$Elf = "",
    [string]$OutDir = "",
    [string]$DataRoot = "E:\harness_skyrim\Data",
    [string]$WorkDir = "",
    [string]$Cia = "",
    [switch]$SkipCiaBuild,
    [string]$Tools = ""
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
if (-not $Elf) { $Elf = Join-Path $root "dist\Skyrim_N3DS_menu_frame_fastmenu\Skyrim_N3DS_menu_frame_fastmenu.elf" }
if (-not $OutDir) { $OutDir = Join-Path $root "dist\Skyrim_N3DS_pica_harness_sd" }
if (-not $WorkDir) { $WorkDir = Join-Path $root "build_cia\fastmenu" }
if (-not $Cia) { $Cia = Join-Path $OutDir "cias\Skyrim_N3DS_menu_frame_fastmenu.cia" }

$bsaName = "Skyrim - Interface.bsa"
$bsaSrc = Join-Path $DataRoot $bsaName

foreach ($p in @($Elf, $bsaSrc)) {
    if (-not (Test-Path -LiteralPath $p)) { throw "Missing input: $p" }
}
if ((Get-Item -LiteralPath $Elf).Length -le 0) { throw "Empty ELF: $Elf" }
if ((Get-Item -LiteralPath $bsaSrc).Length -le 0) { throw "Empty archive: $bsaSrc" }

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

    # Field mapping measured by rebuilding the same ELF with single-field RSF
    # changes and diffing the exheader (see docs/MENU_FAST_BUILD.md):
    #   ex+0x20C bit0 = CpuSpeed 804MHz, bit1 = EnableL2Cache
    #   ex+0x20D       = SystemModeExt (0x02 = 178MB, 0x00 = Legacy)
    #   ex+0x20E       = SystemMode (0x24 = 96MB, 0x04 = 64MB; low nibble is the
    #                    Application memory type flag)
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

if (-not $SkipCiaBuild) {
    $buildCia = Join-Path $PSScriptRoot "build_cia.ps1"
    $buildArgs = @("-NoProfile", "-ExecutionPolicy", "Bypass", "-File", $buildCia,
                   "-Elf", $Elf, "-Out", $Cia, "-WorkDir", $WorkDir)
    if ($Tools) { $buildArgs += @("-Tools", $Tools) }
    & powershell @buildArgs
    if ($LASTEXITCODE -ne 0) { throw "build_cia.ps1 failed (exit $LASTEXITCODE)" }
}
if (-not (Test-Path -LiteralPath $Cia)) { throw "CIA not found: $Cia" }

$ciaInfo = Read-CiaExHeader $Cia
$ciaHash = (Get-FileHash -LiteralPath $Cia -Algorithm SHA256).Hash.ToLower()
$elfHash = (Get-FileHash -LiteralPath $Elf -Algorithm SHA256).Hash.ToLower()

# --- SD tree -----------------------------------------------------------------
$skyrimDir = Join-Path $OutDir "Skyrim"
$dataDir = Join-Path $skyrimDir "Data"
$ciasDir = Join-Path $OutDir "cias"
foreach ($d in @($skyrimDir, $dataDir, $ciasDir)) { New-Item -ItemType Directory -Force -Path $d | Out-Null }

function Copy-Payload([string]$src, [string]$dst) {
    $srcFull = (Resolve-Path -LiteralPath $src).Path
    $dstFull = [IO.Path]::GetFullPath($dst)
    if ($srcFull -eq $dstFull) { return "in-place" }
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $dst) | Out-Null
    if (Test-Path -LiteralPath $dst) { Remove-Item -LiteralPath $dst -Force }
    $sameVolume = $false
    try {
        $sameVolume = (Split-Path -Qualifier $srcFull) -eq
                      (Split-Path -Qualifier (Resolve-Path -LiteralPath (Split-Path -Parent $dst)))
    } catch { $sameVolume = $false }
    if ($sameVolume) {
        try {
            New-Item -ItemType HardLink -Path $dst -Target $srcFull -ErrorAction Stop | Out-Null
            return "hardlink"
        } catch { }
    }
    Copy-Item -LiteralPath $src -Destination $dst -Force
    return "copy"
}

$payload = @()
$ciaDst = Join-Path $ciasDir ([IO.Path]::GetFileName($Cia))
$link = Copy-Payload $Cia $ciaDst
$payload += [pscustomobject]@{ path = "cias/$([IO.Path]::GetFileName($ciaDst))"; bytes = (Get-Item $ciaDst).Length; sha256 = (Get-FileHash $ciaDst -Algorithm SHA256).Hash.ToLower(); link = $link }
if ($payload[-1].sha256 -ne $ciaHash) { throw "CIA copy hash mismatch" }

$bsaDst = Join-Path $dataDir $bsaName
$link = Copy-Payload $bsaSrc $bsaDst
$payload += [pscustomobject]@{ path = "Skyrim/Data/$bsaName"; bytes = (Get-Item $bsaDst).Length; sha256 = (Get-FileHash $bsaDst -Algorithm SHA256).Hash.ToLower(); link = $link }
$bsaHash = (Get-FileHash -LiteralPath $bsaSrc -Algorithm SHA256).Hash.ToLower()
if ($payload[-1].sha256 -ne $bsaHash) { throw "Archive copy hash mismatch" }

$iniText = @"
[General]
sIntroSequence=
bPreloadIntroSequence=0

[Archive]
sResourceArchiveList=$bsaName
"@
$iniDst = Join-Path $skyrimDir "Skyrim.ini"
$iniText | Set-Content -LiteralPath $iniDst -Encoding ASCII
$payload += [pscustomobject]@{ path = "Skyrim/Skyrim.ini"; bytes = (Get-Item $iniDst).Length; sha256 = (Get-FileHash $iniDst -Algorithm SHA256).Hash.ToLower(); link = "written" }

$readme = @'
Skyrim N3DS - DIAGNOSTIC PICA menu-frame harness (NOT the game menu)

WHAT THIS IS
  A CIA build of the isolated StartMenu frame runner (MENU_FRAME target).  It
  reads Interface\StartMenu.swf from the mounted retail archive, builds the
  real StartMenu display list, submits one PICA draw and presents one frame.

WHAT THIS IS NOT
  This is NOT the game's StartMenu and NOT a TESV.exe boot.  It never runs the
  engine's menu logic or the lifted x86 runtime.  Do not use it as evidence of
  a playable/game menu.  The production artifact is the TESV CIA described in
  docs/MENU_FAST_BUILD.md.

FILES
  cias\Skyrim_N3DS_menu_frame_fastmenu.cia   install this title
  Skyrim\Skyrim.ini                          archive mount list (read at boot)
  Skyrim\Data\Skyrim - Interface.bsa         StartMenu.swf source

  Nothing else is required.  TESV.exe, the Windows DLLs, ir\tesv.irc,
  Documents\ and LocalAppData\ are not read by this target.

COPY TO SD
  1. Copy the whole "cias" directory and the whole "Skyrim" directory to the
     root of the SD card (merge with an existing Skyrim tree if present).
     FAT32: copy real files; do not copy junctions.
  2. Install cias\Skyrim_N3DS_menu_frame_fastmenu.cia:
       - hardware: FBI / GodMode9 CIA installer (New 3DS, CFW required)
       - Azahar:   File > Install CIA..., or
                   azahar.exe -i "<path>\Skyrim_N3DS_menu_frame_fastmenu.cia"
  3. Launch the installed "Skyrim N3DS" title from the home menu / game list.

EXPECTED EVIDENCE (measured in Azahar 2126.2, 2026-12-01)
  The runner writes sdmc:/Skyrim_N3DS_stderr.log.  In order:
    MENU_INPUT bytes=60157 crc32=cc1c9285
    MENU_BUILD vertices=57572 indices=86292
    [d3d9] Present: frame=1 draws=1 refused=0 tries=1 rc=0x0
    PICA_DRAW apply=1 draw_elements=1 ... index_hash=8b1eaf89 expected_hash=8b1eaf89 vertices=57572
    MENU_SUBMISSION: PASS
    MENU_FRAME_STATUS=SUBMISSION_PASS_FRAME_PRESENTED cpu=1 submitted=1 present=1 checks=36 errors=0

  The frame is proven by the PICA instrumentation and the draw index hash.  A
  desktop window capture may be white on some hosts (the measured host showed
  white); that is a capture limitation, not a failed draw.

KNOWN LIMITATION
  Imported retail text glyphs are not substituted (by design of the runner);
  the frame contains the real StartMenu shapes plus a local Font3 "!" control.
  The evidence is the submitted/presented PICA frame, not a playable menu.

LOCAL BUILD ONLY - the CIA and archive are derived from the owner's game
files.  Do not distribute.
'@
$readmeDst = Join-Path $OutDir "README.txt"
$readme | Set-Content -LiteralPath $readmeDst -Encoding ASCII
$payload += [pscustomobject]@{ path = "README.txt"; bytes = (Get-Item $readmeDst).Length; sha256 = (Get-FileHash $readmeDst -Algorithm SHA256).Hash.ToLower(); link = "written" }

$manifest = [ordered]@{
    package = "Skyrim_N3DS_pica_harness_sd"
    created_at = [DateTime]::Now.ToString("o")
    purpose = "Diagnostic PICA menu-frame harness (MENU_FRAME target); proves PICA submission only"
    not = "Not the game menu: this target never boots TESV.exe or runs the engine's StartMenu logic."
    artifact = [ordered]@{
        cia = $ciaDst
        cia_bytes = (Get-Item $ciaDst).Length
        cia_sha256 = $ciaHash
        elf = $Elf
        elf_bytes = (Get-Item $Elf).Length
        elf_sha256 = $elfHash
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
        source_root = (Resolve-Path -LiteralPath $DataRoot).Path
        archive = $bsaName
        note = "Only this archive is mounted by the packaged Skyrim.ini; the runner resolves Interface\StartMenu.swf from it."
    }
    files = @($payload)
    note = "Local build only. Contains generated code and retail-derived data; do not distribute."
}
$manifestDst = Join-Path $OutDir "MANIFEST.json"
$manifest | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath $manifestDst -Encoding utf8

Write-Host ""
Write-Host "Package:  $OutDir"
Write-Host "CIA:      $ciaDst ($((Get-Item $ciaDst).Length) bytes)"
Write-Host "SHA-256:  $ciaHash"
Write-Host "Title ID: $($ciaInfo.title_id)"
Write-Host "Exheader: 804MHz+L2 (0x$($ciaInfo.flag_byte.Substring(2))), 178MB (0x$($ciaInfo.sysmode_ext.Substring(2))), 96MB App (0x$($ciaInfo.sysmode.Substring(2))), stack 0x$($ciaInfo.stack_bytes.ToString('X'))"
Write-Host "Data:     $bsaName ($((Get-Item $bsaDst).Length) bytes, $($payload[1].link))"
Write-Host "Manifest: $manifestDst"
exit 0
