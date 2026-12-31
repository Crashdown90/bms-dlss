# Nastaveni hrace pri kazde instalaci (vola install.ps1, i kdyz jde o stejnou verzi): opravy a ladici hodnoty maji po ni
# vsichni stejne (vychozi), osobni volby (preset, FG, limit FPS, menu, klavesy, volby pro potize) zustanou.
# Seznam hlida tools\release\local\check_ini.py: kazdy klic, ktery kod cte, musi byt bud tady, nebo mezi osobnimi.
$FixKeys = @{
    jitter  = 'Phases Scale StartEnabled'
    bridge  = 'DebugCycle'
    dlaa    = 'LightHistoryFix LightHistoryThreshold LightHistoryAlpha LightHistoryMinMotion LightHistoryMaxArea ' +
              'LightHistorySteady LightHistoryHoldMs LightFlashOnly LightDemod LightDemodRadius LightDemodStrength ' +
              'LightDemodMean LightDemodGlobal LightDemodGlobalMs LightDemodWeapon WeaponTrailFix WeaponTrailEdge ' +
              'WeaponTrailEdgeMode ThinMotion Stabilize StabilizeLow StabilizeHigh StabilizeStrength StabilizeStill ' +
              'StabilizeMove StabilizeMoveAlpha StabilizeMoveLow StabilizeMoveHigh StabilizeMoveMax StabilizeMoveStrength ' +
              'InputMode InputModeK InputModeL AutoPresetK CamHold ITMStrength JitterSignX JitterSignY MVScaleX MVScaleY ' +
              'ViewmodelDepth CutDistance CutAngle MVDebugRange'
    mv      = 'DepthTol TeleportDist Validate Viewmodel'
    upscale = 'MipBiasMode DownsampleFilter DownsampleLinear LightJitterFix SkipGameFxaa SceneEndSkipModel ClipPlaneJitter ' +
              'OcclusionSmooth StripMsaa LiveScreens WaterReactive WaterDlss WaterEdge FsrShadingChange FsrInput FsrNonLinear ' +
              'LaserFix LaserMaskMin ArcMaskMin ScrollFix ScrollReactive ScrollWaterDlss ParticleFix ParticleReactive ReactiveMask ReactiveScale ' +
              'ReactiveMax ReactiveFsr ReactiveTC ReactiveGlass'
    fg      = 'HudLess HudLessReShade HudLessUse DlssgWeaponEdge DlssgWeaponEdgeDepth DlssgSelect DlssgWatch DlssgFareyMax ' +
              'MatrixTranspose GamePresentEarly GamePresentPriority Catchup LimiterAdapt LimiterAdaptFsr AdaptIdleSkip ' +
              'AdaptLockDen AdaptSnapPct AdaptiveSnapMs ResumeGuard LiveRefreshMs LiveRefreshMode HealComposed ' +
              'PresentStartSkip BridgeStartSkip SeparateQueue DynamicRes MenuDetection'
    present = 'MinimizeNoActivate ActivateRepair'
    debug   = 'SurfFix MeshAlpha PartMist ArcSpriteDlss WaterKeep WaterOcclusion StabMoveDark InputEncK HeapCompactOff ' +
              'PrefBackpressure NoGenCap GameThreads LatChain SelfCheck SelfCheckTest PresentEngineDxvk PresentLowLat ' +
              'AsyncCreate CreateSkipEval'
}

function Get-IniText([string]$file) {   # text a kodovani; Latin-1 zachova bajty ANSI i UTF-8 souboru beze zmeny
    $b = [IO.File]::ReadAllBytes($file)
    $enc = [Text.Encoding]::GetEncoding(28591); $skip = 0
    if ($b.Length -ge 2 -and $b[0] -eq 0xFF -and $b[1] -eq 0xFE) { $enc = [Text.Encoding]::Unicode; $skip = 2 }
    elseif ($b.Length -ge 2 -and $b[0] -eq 0xFE -and $b[1] -eq 0xFF) { $enc = [Text.Encoding]::BigEndianUnicode; $skip = 2 }
    return @{ Text = $enc.GetString($b, $skip, $b.Length - $skip); Enc = $enc; Bom = [byte[]]@($b | Select-Object -First $skip) }
}

# Vrati radky pro vypis. $template = sablona z balicku (vychozi hodnoty), $version = verze modu.
function Update-FixSettings([string]$file, [string]$template, [string]$version) {
    $f = Get-IniText $file
    $fix = @{}
    foreach ($s in $FixKeys.Keys) { foreach ($k in $FixKeys[$s].Split(' ')) { $fix["$s.$k"] = $true } }
    $def = @{}; $sec = ''
    foreach ($l in (Get-IniText $template).Text -split '\r?\n') {
        if ($l -match '^\[(\w+)\]') { $sec = $Matches[1] }
        elseif ($l -match '^(?:; ?)?(\w+)=(\S*)\s*$' -and -not $def.ContainsKey("$sec.$($Matches[1])")) { $def["$sec.$($Matches[1])"] = $Matches[2] }
    }
    $nl = if ($f.Text -match '\r\n' -or $f.Text -notmatch '\n') { "`r`n" } else { "`n" }
    $out = New-Object Text.StringBuilder; $sec = ''; $last = ''; $msg = @(); $seen = @{}; $hit = $false
    foreach ($l in [regex]::Split($f.Text, '(?<=\n)')) {
        $t = $l.Trim()
        if ($t -match '^\[([^\]]*)\]') { $sec = $Matches[1].Trim() }
        elseif ($t -match '^([^=;]+?)\s*=\s*(.*)$') {
            $k = $Matches[1]; $v = $Matches[2].Trim('"', "'"); $id = "$sec.$k"
            if ($fix.ContainsKey($id)) {
                $hit = $true; $d = $def[$id]
                $a = 0.0; $b = 0.0; $ci = [Globalization.CultureInfo]::InvariantCulture
                $same = $v -eq $d -or ([double]::TryParse(($v -replace ',', '.'), 'Float', $ci, [ref]$a) -and [double]::TryParse($d, 'Float', $ci, [ref]$b) -and $a -eq $b)
                if (-not $same -and -not $seen.ContainsKey($id)) { $msg += "  [$sec] $k=$v$(if ($null -ne $d) { " -> $d" })" }
                $seen[$id] = $true
                # misto radku zakomentovana vychozi hodnota (jako v sablone): plati hodnota z modu
                if ($null -eq $d -or $last -eq "; $k=$d") { continue }
                $l = "; $k=$d$nl"; $t = "; $k=$d"
            }
        }
        [void]$out.Append($l); if ($t) { $last = $t }
    }
    if (-not $hit) { return }
    if ((Get-Item $file).IsReadOnly) { return @('WARNING: bms_dlss.ini is read-only, the fixes in it were not set to their defaults.') }
    $bak = "$file.before-$version"; for ($i = 2; Test-Path $bak; ++$i) { $bak = "$file.before-$version-$i" }
    Copy-Item $file $bak
    [byte[]]$data = $f.Bom + $f.Enc.GetBytes($out.ToString())
    [IO.File]::WriteAllBytes("$file.new", $data); Move-Item "$file.new" $file -Force
    if ($msg.Count) { return @("Fixes set to the defaults of this version (your old file: $(Split-Path $bak -Leaf)). Changed:") + $msg }
}
