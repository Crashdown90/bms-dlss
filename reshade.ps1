# bms-dlss + ReShade for Direct3D 9: chain  game -> ReShade (d3d9.dll) -> bms-dlss (bms_dlss_d3d9.dll) -> DXVK
# (d3d9_dxvk.dll). ReShade then draws its effects before the mod copies the frame, so they are also in the frames made
# by frame generation, and the mod menu stays on top of them.
# Dot-sourced by install.ps1 and uninstall.ps1 (needs $GameDir and $dst). Without ReShade nothing here writes a file.
#
# Where ReShade can be (the game looks for d3d9.dll next to bms.exe, then in bin\, then in the DXVK folder):
#  - bin\d3d9.dll       ReShade setup puts it here for Black Mesa (Direct3D 9). The game loads it before the DXVK folder;
#                       without the chain ReShade then uses Windows' Direct3D 9: no DXVK and no bms-dlss at all.
#  - <game>\d3d9.dll    manual install next to bms.exe (also loaded before the DXVK folder).
#    Both: mode 'place' - ReShade stays, [PROXY] makes it load bms_dlss_d3d9.dll (a copy of the proxy).
#  - DXVK folder        manual install as d3d9.dll there, DXVK as d3d9_dxvk.dll (mode 'dxvk').
# ReShade reads its settings from <base>\ReShade.ini; <base> is [INSTALL] BasePath of ReShade.ini next to bms.exe
# (written by ReShade setup: ...\bin), otherwise the folder of the loaded ReShade d3d9.dll. [PROXY] ProxyLibrary is
# relative to <base>; [PROXY] exists since ReShade 6.7.1 (crosire/reshade 67be779 "Add explicit proxy library
# option", first tag v6.7.1). [INSTALL] MaxEffectRuntimes=1: only the first swap chain (the game) gets effects -
# without it ReShade adds runtimes ReShade2.ini / ReShade3.ini for the hidden windows of the game's Qt menu.

$RsProxyName = 'bms_dlss_d3d9.dll'
$RsStateFile = Join-Path $dst 'bms_dlss_reshade.ini'   # what install.ps1 changed (for uninstall.ps1 / next install)
$RsMinVersion = [version]'6.7.1'
$RsNone = '<none>'
$RsMarker = 'BMS_DLSS_PROXY_MARKER_v1'

function Get-RsPeMachine([string]$f) {
    try {
        $fs = [IO.File]::OpenRead($f)
        try {
            $b = New-Object byte[] 4096
            [void]$fs.Read($b, 0, $b.Length)
            $pe = [BitConverter]::ToInt32($b, 0x3C)
            if ($pe -lt 0 -or $pe -gt 4000) { return 0 }
            return [BitConverter]::ToUInt16($b, $pe + 4)
        } finally { $fs.Close() }
    } catch { return 0 }
}

# ReShade DLL: object with Path, Version, X86 (32-bit build), Ver ([version]); $null when the file is not ReShade
function Get-RsInfo([string]$f) {
    if (-not (Test-Path -LiteralPath $f -PathType Leaf)) { return $null }
    $vi = (Get-Item -LiteralPath $f).VersionInfo
    if ($vi.ProductName -ne 'ReShade') { return $null }
    $v = $null; try { $v = [version]("$($vi.FileMajorPart).$($vi.FileMinorPart).$($vi.FileBuildPart)") } catch {}
    [pscustomobject]@{ Path = $f; Version = $vi.FileVersion; Ver = $v; X86 = (Get-RsPeMachine $f) -eq 0x14C }
}
function Test-RsVersionOk($rs) { $rs.Ver -and $rs.Ver -ge $RsMinVersion }
function Test-RsIsProxy([string]$f) {
    try { [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($f)).Contains($RsMarker) } catch { $false }
}

# --- ReShade.ini: only the given keys change; BOM, line endings and the final newline stay as they were ---
function Read-RsText([string]$f) {
    if (-not (Test-Path -LiteralPath $f)) { return '' }
    $r = New-Object IO.StreamReader($f, (New-Object Text.UTF8Encoding $false), $true)
    try { return $r.ReadToEnd() } finally { $r.Close() }
}
function Write-RsText([string]$f, [string]$t) {
    $bom = $true   # ReShade writes UTF-8 with BOM; an existing file keeps what it has
    if (Test-Path -LiteralPath $f) {
        $b = [IO.File]::ReadAllBytes($f)
        $bom = $b.Length -ge 3 -and $b[0] -eq 0xEF -and $b[1] -eq 0xBB -and $b[2] -eq 0xBF
    }
    [IO.File]::WriteAllText($f, $t, (New-Object Text.UTF8Encoding $bom))
}
function Get-RsIniValue([string]$t, [string]$sec, [string]$key) {
    $in = $false
    foreach ($l in ($t -split "`r?`n")) {
        if ($l -match '^\s*\[(.+?)\]\s*$') { $in = $Matches[1] -eq $sec; continue }
        if ($in -and $l -match "^\s*$([regex]::Escape($key))\s*=(.*)$") { return $Matches[1].Trim() }
    }
    return $null
}
# $value = $null: remove the key (a section left without keys is removed too)
function Set-RsIniValue([string]$t, [string]$sec, [string]$key, $value) {
    $nl = if ($t -match "`r`n") { "`r`n" } elseif ($t -match "`n") { "`n" } else { "`r`n" }
    $endNl = $t.Length -eq 0 -or $t.EndsWith("`n")
    $lines = New-Object Collections.Generic.List[string]
    if ($t.Length) { $lines.AddRange([string[]]($t -split "`r?`n")) }
    if ($t.Length -and $endNl) { $lines.RemoveAt($lines.Count - 1) }
    $secAt = -1; $end = $lines.Count; $keyAt = -1
    for ($i = 0; $i -lt $lines.Count; $i++) {
        if ($lines[$i] -match '^\s*\[(.+?)\]\s*$') {
            if ($secAt -ge 0) { $end = $i; break }
            if ($Matches[1] -eq $sec) { $secAt = $i }
        } elseif ($secAt -ge 0 -and $keyAt -lt 0 -and $lines[$i] -match "^\s*$([regex]::Escape($key))\s*=") { $keyAt = $i }
    }
    if ($null -eq $value) {
        if ($keyAt -lt 0) { return $t }
        $lines.RemoveAt($keyAt); $end--
        $hasKey = $false
        for ($i = $secAt + 1; $i -lt $end; $i++) { if ($lines[$i].Trim() -ne '' -and $lines[$i] -notmatch '^\s*[;#]') { $hasKey = $true } }
        if (-not $hasKey) {
            # empty section: remove header and its lines; a section added at the top (below) loses its blank line too
            for ($i = $end - 1; $i -ge $secAt; $i--) { if ($lines[$i].Trim() -eq '' -or $i -eq $secAt) { $lines.RemoveAt($i) } }
            if ($secAt -gt 0 -and $secAt -eq $lines.Count -and $lines[$secAt - 1] -eq '') { $lines.RemoveAt($secAt - 1) }
        }
    } elseif ($keyAt -ge 0) {
        $lines[$keyAt] = "$key=$value"
    } elseif ($secAt -ge 0) {
        $at = $end
        while ($at - 1 -gt $secAt -and $lines[$at - 1].Trim() -eq '') { $at-- }
        $lines.Insert($at, "$key=$value")
    } else {   # new section at the top of the file, followed by one blank line
        $lines.Insert(0, ''); $lines.Insert(0, "$key=$value"); $lines.Insert(0, "[$sec]")
    }
    $o = $lines -join $nl
    if ($endNl -and $lines.Count) { $o += $nl }
    return $o
}
function Test-RsIniHasKeys([string]$t) {
    foreach ($l in ($t -split "`r?`n")) { if ($l -match '^\s*[^\[;#\s].*=') { return $true } }
    return $false
}

# Folder whose ReShade.ini the loaded ReShade reads ($dllDir = folder of the ReShade d3d9.dll that the game loads)
function Get-RsBasePath([string]$dllDir) {
    $bp = Get-RsIniValue (Read-RsText (Join-Path $GameDir 'ReShade.ini')) 'INSTALL' 'BasePath'
    if ($bp) {
        $p = if ([IO.Path]::IsPathRooted($bp)) { $bp } else { Join-Path $dllDir $bp }
        if (Test-Path -LiteralPath $p -PathType Container) { return (Resolve-Path -LiteralPath $p).ProviderPath.TrimEnd('\') }
    }
    return $dllDir.TrimEnd('\')
}
# ProxyLibrary: relative to the base folder when the file is inside it, otherwise the full path
function Get-RsRelPath([string]$base, [string]$file) {
    if ($file.StartsWith("$base\", [StringComparison]::OrdinalIgnoreCase)) { return $file.Substring($base.Length + 1) }
    return $file
}
function Test-RsOurs($v) { $v -and ((Split-Path -Leaf ($v.Trim('"'))) -ieq $RsProxyName) }

function Read-RsState {
    if (-not (Test-Path -LiteralPath $RsStateFile)) { return $null }
    $s = @{}
    try { foreach ($l in [IO.File]::ReadAllLines($RsStateFile)) { if ($l -match '^(\w+)=(.*)$') { $s[$Matches[1]] = $Matches[2] } } } catch {}
    return $s
}
function Write-RsState([hashtable]$s) {
    $o = @('[state]', '; bms-dlss: ReShade chain set up by install.bat (uninstall.bat restores the values below)')
    foreach ($k in ($s.Keys | Sort-Object)) { $o += "$k=$($s[$k])" }
    [IO.File]::WriteAllLines($RsStateFile, [string[]]$o)
}
function Get-RsOrig($v) { if ($null -eq $v) { $RsNone } else { $v } }
function Write-RsManual([string]$ini, [string]$what) {
    Write-Host "WARNING: $ini cannot be changed ($what)." -ForegroundColor Yellow
    Write-Host "  Make it writable (Properties > uncheck Read-only) and run the .bat again, or edit it by hand."
    Write-Host "CZ: $ini nejde zmenit - zrus u nej 'Jen pro cteni' a spust .bat znovu, nebo ho uprav rucne."
}

# Which ReShade the game loads with "Play DXVK" (before install.ps1 changes anything). Search order of the game:
# next to bms.exe, then bin\, then the DXVK folder - the first d3d9.dll found is used. Throws when the DXVK folder
# holds a ReShade d3d9.dll that install.ps1 would have to overwrite or mistake for DXVK.
function Find-RsSetup {
    $st = Read-RsState
    $rootF = Join-Path $GameDir 'd3d9.dll'; $binF = Join-Path $GameDir 'bin\d3d9.dll'; $dxF = Join-Path $dst 'd3d9.dll'
    $root = Get-RsInfo $rootF; $bin = Get-RsInfo $binF; $dx = Get-RsInfo $dxF
    foreach ($f in $rootF, $binF) {   # other d3d9.dll in front of the mod: the game loads it instead of the mod
        if ((Test-Path -LiteralPath $f) -and -not (Get-RsInfo $f)) {
            if (Test-RsIsProxy $f) {
                Write-Host "WARNING: $f is a copy of bms-dlss in the wrong place - the game loads it before the mod's folder (without DXVK). Delete it." -ForegroundColor Yellow
                Write-Host "CZ: $f je kopie modu na spatnem miste - hra ji nacte misto modu (bez DXVK). Smaz ji."
            } else {
                Write-Host "WARNING: $f is an unknown d3d9.dll - the game loads it before DXVK and bms-dlss, so the mod is not used. Remove it if you do not need it." -ForegroundColor Yellow
                Write-Host "CZ: $f je neznamy d3d9.dll - hra ho nacte driv nez DXVK a mod, mod se pak nepouzije."
            }
        }
    }
    foreach ($r in @($root, $bin, $dx)) {
        if ($r -and -not $r.X86) {
            Write-Host "WARNING: $($r.Path) is a 64-bit ReShade - Black Mesa is 32-bit, this file is never used. Install ReShade again with ReShade setup (it picks the right build)." -ForegroundColor Yellow
            Write-Host "CZ: $($r.Path) je 64bitovy ReShade - Black Mesa je 32bitova, soubor se nepouzije."
        }
    }
    $rootIni = Join-Path $GameDir 'ReShade.ini'
    if ((Test-Path -LiteralPath $rootIni) -and -not $root -and -not (Get-RsIniValue (Read-RsText $rootIni) 'INSTALL' 'BasePath')) {
        Write-Host "WARNING: $rootIni has no [INSTALL] BasePath - this is usually ReShade for Vulkan. With frame generation its effects are not visible; uninstall it in ReShade setup if you use ReShade for Direct3D 9." -ForegroundColor Yellow
        Write-Host "CZ: $rootIni bez [INSTALL] BasePath - obvykle ReShade pro Vulkan; s frame generation neni videt, odinstaluj ho v instalatoru ReShade."
    }
    $place = $null
    foreach ($r in @($root, $bin)) { if (-not $place -and $r -and $r.X86) { $place = $r } }
    if ($dx -and ($place -or -not $dx.X86)) {
        throw ("d3d9.dll in $dst is ReShade $($dx.Version) ($(if ($dx.X86) { '32-bit' } else { '64-bit' }))" +
               $(if ($place) { " and ReShade is also in $(Split-Path $place.Path -Parent)" } else { '' }) + ". bms-dlss does not " +
               "overwrite it and cannot use it as DXVK. Move it out of the DXVK folder, verify the game files in Steam " +
               "(restores DXVK), install ReShade with ReShade setup (Direct3D 9) and run install.bat again.`n" +
               "CZ: d3d9.dll ve slozce DXVK je ReShade - mod ho neprepise. Presun ho jinam, over soubory hry ve Steamu, " +
               "nainstaluj ReShade jeho instalatorem (Direct3D 9) a spust install.bat znovu.")
    }
    $s = $null
    if ($place) { $s = [pscustomobject]@{ Mode = 'place'; Rs = $place; DllDir = (Split-Path $place.Path -Parent); State = $st; DxvkIsRs = $false } }
    elseif ($dx) { $s = [pscustomobject]@{ Mode = 'dxvk'; Rs = $dx; DllDir = $dst; State = $st; DxvkIsRs = $true } }
    elseif ($st -or (Test-Path -LiteralPath (Join-Path $dst $RsProxyName))) { return [pscustomobject]@{ Mode = 'gone'; Rs = $null; DllDir = $dst; State = $st; DxvkIsRs = $false } }
    else { return $null }
    if (-not (Test-RsVersionOk $s.Rs)) {
        Write-Host ''
        Write-Host "WARNING: ReShade $($s.Rs.Version) is too old - ReShade can load bms-dlss only from version $RsMinVersion on." -ForegroundColor Red
        Write-Host "  The chain is set up anyway, but until you update ReShade (reshade.me) the game runs WITHOUT DXVK and WITHOUT bms-dlss." -ForegroundColor Red
        Write-Host "CZ: ReShade $($s.Rs.Version) je moc stary (mod umi nacist az od $RsMinVersion). Aktualizuj ReShade, jinak hra bezi bez DXVK a bez modu." -ForegroundColor Red
        Write-Host ''
    }
    return $s
}

# Every ReShade.ini that ReShade can read now (resolved at this moment, not taken from the state file)
function Get-RsIniCandidates($st) {
    $c = New-Object Collections.Generic.List[string]
    foreach ($f in (Join-Path $GameDir 'd3d9.dll'), (Join-Path $GameDir 'bin\d3d9.dll'), (Join-Path $dst 'd3d9.dll')) {
        if (Get-RsInfo $f) { $c.Add((Join-Path (Get-RsBasePath (Split-Path $f -Parent)) 'ReShade.ini')) }
    }
    foreach ($f in (Join-Path $GameDir 'bin\ReShade.ini'), (Join-Path $GameDir 'ReShade.ini'), (Join-Path $dst 'ReShade.ini')) { $c.Add($f) }
    if ($st -and $st['Ini']) { $c.Add($st['Ini']) }
    return @($c | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } | Sort-Object -Unique)
}

# Remove the chain from every ReShade.ini whose ProxyLibrary points at bms_dlss_d3d9.dll (with or without the state
# file): the user's values back when known, otherwise ReShade setup's defaults (EnableProxyLibrary=0, ProxyLibrary=).
# $keepDxvkRs: ReShade stays as d3d9.dll in the DXVK folder (mode 'dxvk') and now loads DXVK (d3d9_dxvk.dll) directly.
# ReShade's own files are never deleted. Errors in ReShade.ini only print instructions (DXVK restore goes on).
function Undo-RsChain($st, [bool]$keepDxvkRs) {
    if (-not $st) { $st = @{} }
    $dxBase = Get-RsBasePath $dst
    foreach ($ini in (Get-RsIniCandidates $st)) {
        try {
            $t = Read-RsText $ini; $n = $t
            if (Test-RsOurs (Get-RsIniValue $t 'PROXY' 'ProxyLibrary')) {
                $mine = $st['Ini'] -and ($st['Ini'] -ieq $ini)
                if ($keepDxvkRs -and ((Split-Path $ini -Parent) -ieq $dxBase)) {
                    $n = Set-RsIniValue $n 'PROXY' 'EnableProxyLibrary' '1'
                    $n = Set-RsIniValue $n 'PROXY' 'ProxyLibrary' (Get-RsRelPath $dxBase (Join-Path $dst 'd3d9_dxvk.dll'))
                } elseif ($mine -and $st.ContainsKey('OrigProxyLibrary') -and -not (Test-RsOurs $st['OrigProxyLibrary'])) {
                    foreach ($k in 'EnableProxyLibrary', 'ProxyLibrary') {
                        $o = $st["Orig$k"]
                        $n = Set-RsIniValue $n 'PROXY' $k $(if ($null -eq $o -or $o -eq $RsNone) { $null } else { $o })
                    }
                } else {
                    $n = Set-RsIniValue $n 'PROXY' 'EnableProxyLibrary' '0'
                    $n = Set-RsIniValue $n 'PROXY' 'ProxyLibrary' ''
                }
                # MaxEffectRuntimes=1: pridal install.bat (stav), nebo stav chybi - ReShade setup tento klic nepise
                if ((-not $mine -or $st['OrigMaxEffectRuntimes'] -eq $RsNone) -and (Get-RsIniValue $n 'INSTALL' 'MaxEffectRuntimes') -eq '1') {
                    $n = Set-RsIniValue $n 'INSTALL' 'MaxEffectRuntimes' $null
                }
            }
            if ($st['IniCreated'] -eq '1' -and $st['Ini'] -ieq $ini -and -not (Test-RsIniHasKeys $n)) {
                Remove-Item -LiteralPath $ini -Force
                Write-Host "ReShade: $ini (created by install.bat) removed."
            } elseif ($n -ne $t) {
                Write-RsText $ini $n
                Write-Host "ReShade: [PROXY] in $ini restored."
            }
        } catch {
            Write-RsManual $ini $_.Exception.Message
            Write-Host "  In [PROXY] set EnableProxyLibrary=0 and ProxyLibrary= (empty) - otherwise ReShade looks for the removed $RsProxyName."
        }
    }
    $px = Join-Path $dst $RsProxyName
    if (Test-Path -LiteralPath $px) { Remove-Item -LiteralPath $px -Force }
    if (Test-Path -LiteralPath $RsStateFile) { Remove-Item -LiteralPath $RsStateFile -Force }
}

# install.ps1, at the end (proxy installed, d3d9_dxvk.dll = DXVK): build the chain for $setup (Find-RsSetup).
#  'place': ReShade stays where it is (bin\ from ReShade setup, or next to bms.exe) and is loaded by the game before
#           the DXVK folder; it loads the proxy copy bms_dlss_d3d9.dll. d3d9.dll in the DXVK folder stays the proxy,
#           so when ReShade is uninstalled the mod keeps working without any change.
#  'dxvk':  ReShade was put as d3d9.dll into the DXVK folder by hand; it stays there.
function Install-RsChain($setup, [string]$proxySrc) {
    $st = $setup.State
    if ($setup.Mode -eq 'gone') {
        Undo-RsChain $st $false
        Write-Host 'ReShade is no longer installed - the chain was removed, bms-dlss works on its own.'
        Write-Host 'CZ: ReShade uz neni nainstalovany - retez odebran, mod bezi sam.'
        return
    }
    if (-not $st) { $st = @{} }
    $base = Get-RsBasePath $setup.DllDir
    $ini = Join-Path $base 'ReShade.ini'
    if ($st['Ini'] -and $st['Ini'] -ine $ini) { Undo-RsChain $st $false; $st = @{} }   # ReShade moved: old one back first
    $proxyDst = Join-Path $dst $RsProxyName
    $proxySet = Get-RsRelPath $base $proxyDst
    $t = ''
    $readOk = $true
    try { $t = Read-RsText $ini } catch { $readOk = $false }
    if (-not $st['Ini']) {   # first chain: remember the user's values for uninstall (never our own entry)
        $pl = Get-RsIniValue $t 'PROXY' 'ProxyLibrary'
        if (Test-RsOurs $pl) {
            $st['OrigEnableProxyLibrary'] = '0'; $st['OrigProxyLibrary'] = ''
            $mx = Get-RsIniValue $t 'INSTALL' 'MaxEffectRuntimes'   # zbytek starsiho retezu: =1 je nase
            $st['OrigMaxEffectRuntimes'] = $(if ($mx -eq '1') { $RsNone } else { Get-RsOrig $mx })
        } else {
            $st['OrigEnableProxyLibrary'] = Get-RsOrig (Get-RsIniValue $t 'PROXY' 'EnableProxyLibrary')
            $st['OrigProxyLibrary'] = Get-RsOrig $pl
            $st['OrigMaxEffectRuntimes'] = Get-RsOrig (Get-RsIniValue $t 'INSTALL' 'MaxEffectRuntimes')
        }
        $st['IniCreated'] = $(if (Test-Path -LiteralPath $ini) { '0' } else { '1' })
    }
    $st['Mode'] = $setup.Mode; $st['Source'] = $setup.Rs.Path; $st['Ini'] = $ini; $st['ProxySet'] = $proxySet
    $st['ReShadeVersion'] = $setup.Rs.Version
    Write-RsState $st   # first, so that uninstall.bat can undo a half-done change
    Copy-Item -LiteralPath $proxySrc $proxyDst -Force
    $iniOk = $false
    try {
        if (-not $readOk) { throw 'cannot be read' }
        $n = Set-RsIniValue $t 'PROXY' 'EnableProxyLibrary' '1'
        $n = Set-RsIniValue $n 'PROXY' 'ProxyLibrary' $proxySet
        if ($null -eq (Get-RsIniValue $n 'INSTALL' 'MaxEffectRuntimes')) { $n = Set-RsIniValue $n 'INSTALL' 'MaxEffectRuntimes' '1' }
        if ($n -ne $t) { Write-RsText $ini $n }
        $iniOk = $true
    } catch {
        Write-RsManual $ini $_.Exception.Message
        Write-Host "  Needed in it: [PROXY] EnableProxyLibrary=1, ProxyLibrary=$proxySet and [INSTALL] MaxEffectRuntimes=1."
    }
    Write-Host "ReShade $($setup.Rs.Version) for Direct3D 9 found ($($setup.Rs.Path)) - $(if ($iniOk) { 'chain set up' } else { 'chain NOT complete (see above)' }):"
    Write-Host "  game -> ReShade ($($setup.Rs.Path)) -> bms-dlss ($RsProxyName) -> DXVK (d3d9_dxvk.dll)"
    Write-Host "  $ini : [PROXY] EnableProxyLibrary=1, ProxyLibrary=$proxySet"
    Write-Host "  Check after starting the game: $dst\bms_dlss.log must contain 'ReShade: D3D9 chained'."
    Write-Host '  After reinstalling ReShade or bms-dlss, run install.bat again.'
    Write-Host "CZ: Nalezen ReShade pro Direct3D 9 - retez $(if ($iniOk) { 'nastaven' } else { 'NEDOKONCEN (viz vyse)' }) (ReShade -> bms-dlss -> DXVK). Kontrola: v bms_dlss.log radek 'ReShade: D3D9 chained'. Po preinstalaci ReShade spust install.bat znovu."
}
