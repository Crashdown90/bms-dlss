# Nainstaluje proxy d3d9.dll do Black Mesa (pouze pro volbu "Hrat DXVK").
# Puvodni DXVK se zachova jako d3d9_dxvk.dll a zaloha d3d9.dll.original.
# Spousti ho install.bat z balicku (bms-dlss-setup.ps1 najde hru a preda -GameDir).
param([string]$GameDir = '')
$ErrorActionPreference = 'Stop'
if (-not $GameDir) { throw 'Run bms-dlss\install.bat from the release package (or pass -GameDir "<Black Mesa folder>").' }
$marker = 'BMS_DLSS_PROXY_MARKER_v1'
$dst = Join-Path $GameDir 'bin\thirdparty\dxvk-windows-x86'
$src = Join-Path $PSScriptRoot 'build\d3d9.dll'

if (Get-Process bms -ErrorAction SilentlyContinue) { throw "Black Mesa is running - close the game first." }
if (-not (Test-Path $src)) { throw "Missing $src - the package is incomplete, extract the whole zip again (developers: run build.ps1)." }
if (-not (Test-Path "$dst\d3d9.dll")) { throw "Not found: $dst\d3d9.dll" }

function IsProxy($f) { [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($f)).Contains($marker) }
# ReShade pro Direct3D 9 (reshade.ps1): kde je a jak ho zapojit pred proxy. Bez ReShade se nic nemeni.
$rsSetup = $null
$rsLib = Join-Path $PSScriptRoot 'reshade.ps1'
if (Test-Path $rsLib) { . $rsLib; $rsSetup = Find-RsSetup }

if (IsProxy "$dst\d3d9.dll") {
    if (-not (Test-Path "$dst\d3d9_dxvk.dll")) { throw "d3d9.dll is the bms-dlss proxy but d3d9_dxvk.dll is missing - verify the game files in Steam." }
    Write-Host "bms-dlss is already installed - updating it."
} elseif ($rsSetup -and $rsSetup.DxvkIsRs) {
    # d3d9.dll ve slozce DXVK je ReShade (retez z minule instalace nebo ReShade dany rucne): DXVK musi byt d3d9_dxvk.dll
    if (-not (Test-Path "$dst\d3d9_dxvk.dll")) {
        $o = "$dst\d3d9.dll.original"
        if ((Test-Path $o) -and -not (IsProxy $o) -and -not (Get-RsInfo $o)) {
            Copy-Item $o "$dst\d3d9_dxvk.dll" -Force
            Write-Host "DXVK restored from d3d9.dll.original as d3d9_dxvk.dll."
        } else {
            throw ("d3d9.dll in $dst is ReShade and the game's DXVK is missing - verify the game files in Steam, " +
                   "install ReShade again with ReShade setup (Direct3D 9) and run install.bat again.")
        }
    }
    Write-Host "bms-dlss with ReShade is already installed - updating it."
} else {
    # Puvodni (nebo Steamem aktualizovane) DXVK
    Copy-Item "$dst\d3d9.dll" "$dst\d3d9_dxvk.dll" -Force
    Copy-Item "$dst\d3d9.dll" "$dst\d3d9.dll.original" -Force
    Write-Host "Original DXVK kept as d3d9_dxvk.dll (+ backup d3d9.dll.original)."
}
# (s ReShade v retezu se proxy jmenuje bms_dlss_d3d9.dll a d3d9.dll je ReShade - Install-RsChain nize)
if (-not $rsSetup -or $rsSetup.Mode -ne 'dxvk') { Copy-Item $src "$dst\d3d9.dll" -Force }
$helper = Join-Path $PSScriptRoot 'build\bms_dlss_helper.exe'
if (Test-Path $helper) { Copy-Item $helper "$dst\bms_dlss_helper.exe" -Force }
# Runtime NVIDIA DLSS pro helper (DLAA); hleda se vedle bms_dlss_helper.exe
$ngx = Join-Path $PSScriptRoot 'build\nvngx_dlss.dll'
if (Test-Path $ngx) { Copy-Item $ngx "$dst\nvngx_dlss.dll" -Force }
# Runtime NVIDIA DLSS Frame Generation (DLSS-G, [fg] Mode=dlssg): release knihovna z buildu (build.ps1 bere jen
# lib/.../rel z DLSS SDK; vyvojova "dev" se neinstaluje nikdy). Bez ni helper FG ohlasi jako nedostupne.
$ngxg = Join-Path $PSScriptRoot 'build\nvngx_dlssg.dll'
if (Test-Path $ngxg) { Copy-Item $ngxg "$dst\nvngx_dlssg.dll" -Force }
else { Write-Host "WARNING: $ngxg is missing - DLSS Frame Generation will not work." }
# Runtime AMD FSR pro helper ([upscale] Upscaler=fsr / auto, [fg] Mode=fsr2x): podepsany loader ffx API + upscaler
# + frame generation, taky vedle helperu.
# Cizi soubor stejneho jmena (hra ho nema, ale pro jistotu) se jednou zazalohuje jako .bms-dlss-zaloha.
foreach ($name in @('amd_fidelityfx_loader_vk.dll', 'amd_fidelityfx_upscaler_vk.dll',
                    'amd_fidelityfx_framegeneration_vk.dll')) {
    $f = Join-Path $PSScriptRoot "build\$name"
    if (-not (Test-Path $f)) {
        if ($name -match 'framegeneration') { Write-Host "WARNING: $f is missing - FSR Frame Generation will not work." }
        else { Write-Host "WARNING: $f is missing - FSR will not work (DLSS is used)." }
        continue
    }
    $t = Join-Path $dst $name
    if ((Test-Path $t) -and -not (Test-Path "$t.bms-dlss-zaloha") -and
        (Get-FileHash $t).Hash -ne (Get-FileHash $f).Hash -and
        (Get-AuthenticodeSignature $t).SignerCertificate.Subject -notmatch 'Advanced Micro Devices') {
        Copy-Item $t "$t.bms-dlss-zaloha" -Force
        Write-Host "Original $name saved as $name.bms-dlss-zaloha."
    }
    Copy-Item $f $t -Force
}
# x64 Visual C++ runtime pro DLL AMD do podslozky vcrt (helper ho pouzije jen kdyz v systemu chybi nebo je stary)
$vcrtSrc = Join-Path $PSScriptRoot 'build\vcrt'
if (Test-Path (Join-Path $vcrtSrc 'msvcp140.dll')) {
    New-Item -ItemType Directory -Force "$dst\vcrt" | Out-Null
    foreach ($name in @('msvcp140.dll', 'vcruntime140.dll', 'vcruntime140_1.dll')) {
        $f = Join-Path $vcrtSrc $name
        if (Test-Path $f) { Copy-Item $f "$dst\vcrt\$name" -Force }
    }
} else { Write-Host "WARNING: $vcrtSrc is missing - FSR needs the Microsoft Visual C++ Redistributable x64." }
$ini = Join-Path $PSScriptRoot 'bms_dlss.ini'
# Osobni nastaveni hrace zustava. Opravy a ladici hodnoty se pri kazde instalaci vrati na vychozi, aby je meli vsichni stejne
# (settings.ps1). Nova sablona se ulozi vedle jako bms_dlss.ini.default; chybejici klice proxy i helper doplni sami.
$had = Test-Path "$dst\bms_dlss.ini"
if ($had) { Copy-Item $ini "$dst\bms_dlss.ini.default" -Force } else { Copy-Item $ini "$dst\bms_dlss.ini" -Force }
try {
    . (Join-Path $PSScriptRoot 'settings.ps1')
    $lines = @(Update-FixSettings "$dst\bms_dlss.ini" $ini (Get-Item $src).VersionInfo.ProductVersion.Trim())
    if ($had) { Write-Host 'Your settings were kept (bms_dlss.ini; new template: bms_dlss.ini.default).' }
    $lines | Where-Object { $_ } | ForEach-Object { Write-Host $_ }
} catch { Write-Host "WARNING: the fixes in bms_dlss.ini were not updated: $($_.Exception.Message)" }
# cfg modu + radek exec v autoexec.cfg: po startu hry vzdy nativni rozliseni renderu (mat_viewportscale se uklada do
# config.cfg; rezimy zmenseneho renderu a klavesa F4 byly odstraneny, cfg uz F4 nenastavuje).
$cfgDir = Join-Path $GameDir 'bms\cfg'
if (Test-Path $cfgDir) {
    Copy-Item (Join-Path $PSScriptRoot 'bms_dlss_upscale.cfg') (Join-Path $cfgDir 'bms_dlss_upscale.cfg') -Force
    $ae = Join-Path $cfgDir 'autoexec.cfg'
    $line = 'exec bms_dlss_upscale'
    # Text i kodovani autoexecu (BOM: UTF-8 / UTF-16 z Poznamkoveho bloku) zachovat, jen pripsat na konec
    $t = ''; $enc = New-Object Text.UTF8Encoding $false
    if (Test-Path $ae) {
        $r = New-Object IO.StreamReader($ae, $enc, $true)
        try { $t = $r.ReadToEnd(); $enc = $r.CurrentEncoding } finally { $r.Close() }
    }
    # Klavesa F4 se uz nenastavuje. Komentar "previous F4 binding" ze starsi instalace v autoexec.cfg zustava
    # (uninstall.ps1 podle nej vrati puvodni prirazeni).
    $changed = $false
    # Znovu po odinstalaci: radek "mat_viewportscale 1" z uninstall.ps1 uz neni potreba (cfg modu vraci nativni render)
    $n = $t -replace '(?m)^// bms-dlss uninstalled:.*\r?\n(mat_viewportscale 1\r?\n)?', ''
    if ($n -ne $t) { $t = $n; $changed = $true }
    if ($t -notmatch '(?m)^[ \t]*exec[ \t]+bms_dlss_upscale\b') {
        if ($t.Length -gt 0 -and -not $t.EndsWith("`n")) { $t += "`r`n" }
        $t += "// bms-dlss: startup settings (native render resolution); removed by uninstall.bat`r`n$line`r`n"
        $changed = $true
        Write-Host "autoexec.cfg: added line '$line' (native render resolution at game start)."
    }
    if ($changed) { [IO.File]::WriteAllText($ae, $t, $enc) }
} else {
    Write-Host "WARNING: $cfgDir not found - the line 'exec bms_dlss_upscale' was not added to autoexec.cfg."
}
if ($rsSetup) { Install-RsChain $rsSetup $src }
Write-Host "Done: bms-dlss installed to $dst"
