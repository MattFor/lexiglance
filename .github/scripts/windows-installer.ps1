# Builds the Windows installer (lexiglance-<version>-windows-setup.exe) with NSIS from what `cmake --install` put in a
# prefix. It installs for the current user only and needs no administrator rights. Used by CI and the release.
#   pwsh .github/scripts/windows-installer.ps1 <build directory> <install prefix> <output directory>
param(
    [Parameter(Mandatory = $true)][string]$Build,
    [Parameter(Mandatory = $true)][string]$Prefix,
    [Parameter(Mandatory = $true)][string]$Output
)

$ErrorActionPreference = 'Stop'
$makensis = Join-Path ${env:ProgramFiles(x86)} 'NSIS\makensis.exe'
if (-not (Test-Path $makensis)) {
    choco install nsis --version 3.10.0 --no-progress -y | Out-Null
}

$version = (Select-String -Path (Join-Path $Build 'CMakeCache.txt') -Pattern '^CMAKE_PROJECT_VERSION:STATIC=(.+)$').Matches[0].Groups[1].Value
New-Item -ItemType Directory -Force -Path $Output | Out-Null
$setup = Join-Path (Resolve-Path $Output).Path "lexiglance-$version-windows-setup.exe"
$script = Join-Path $PSScriptRoot '..\..\data\windows\installer.nsi'

# The Visual C++ Redistributable the settings application installs: the SHA-256 it knows and the link that ends in it.
$gui = Join-Path $PSScriptRoot '..\..\apps\gui'
$redist = foreach ($cpu in 'x64', 'arm64') {
    $hash = (Select-String -Path (Join-Path $gui 'OcrInstall.cpp') -Pattern "`"VC_redist\.$cpu\.exe`".*`"([0-9a-f]{64})`"").Matches[0].Groups[1].Value
    $link = (Select-String -Path (Join-Path $gui 'VcRedist.cpp') -Pattern "[0-9a-f-]{36}/$hash").Matches[0].Value
    "/DVC_REDIST_$($cpu.ToUpper())=$link"
}

# The setup in every language of the interface, translated in data/interface.
$languages = Join-Path (Resolve-Path $Build).Path 'installer-languages'
python -B (Join-Path $PSScriptRoot '..\..\tools\installer-texts.py') (Split-Path $makensis) $languages
if ($LASTEXITCODE -ne 0) {
    exit $LASTEXITCODE
}

& $makensis /V2 "/DVERSION=$version" "/DSTAGE=$((Resolve-Path $Prefix).Path)" "/DOUTFILE=$setup" "/DLANGUAGES=$languages" @redist $script
if ($LASTEXITCODE -ne 0) {
    exit $LASTEXITCODE
}
Write-Output $setup
