# Checks a Windows package on its own: the .zip cpack makes, unpacked, or the setup .exe, installed silently and
# uninstalled at the end. With nothing but Windows on PATH, the Qt plugins are there, the programs start, a dictionary
# imports and a conjugated word is found. Used by CI and the release.
#   powershell -File .github/scripts/smoke-test-windows.ps1 <package.zip | setup.exe> [-NoGui]
# -NoGui installs the setup .exe without the settings window (/NOGUI): the daemon and lexiglancectl must work alone,
# and an update over it must keep the settings window out.
# The installer check registers and unregisters Lexiglance for the current user (Start menu, Apps list, autostart):
# run it where Lexiglance is not installed, as CI does.
param([Parameter(Mandatory = $true)][string]$Package, [switch]$NoGui)

$ErrorActionPreference = 'Stop'
$work = Join-Path ([IO.Path]::GetTempPath()) ('lexiglance-smoke-' + [Guid]::NewGuid().ToString('N'))
$failures = 0
function Check([string]$What, [bool]$Ok) {
    if ($Ok) { "ok    $What" } else { "FAIL  $What"; $script:failures++ }
}

$installer = $Package.EndsWith('.exe')
$shortcut  = Join-Path ([Environment]::GetFolderPath('Programs')) 'Lexiglance.lnk'
$runKey    = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run'
function Autostart { $null -ne (Get-ItemProperty $runKey -Name Lexiglance -ErrorAction SilentlyContinue) }
if ($installer) {
    # A silent first install into a folder of its own (/D comes last and unquoted). The .zip checked before may have
    # left a shortcut to itself; the installer has to make its own.
    Remove-Item $shortcut -ErrorAction SilentlyContinue
    $target = Join-Path $work 'installed'
    $options = if ($NoGui) { '/S /NOGUI' } else { '/S' }
    $setup  = Start-Process $Package -ArgumentList "$options /D=$target" -Wait -PassThru
    Check 'the installer runs silently' ($setup.ExitCode -eq 0)
    if ($NoGui) {
        # Once more as an update would run it, without the option: what is installed decides.
        $update = Start-Process $Package -ArgumentList "/S /D=$target" -Wait -PassThru
        Check 'an update keeps the settings window out' ($update.ExitCode -eq 0 -and -not (Test-Path (Join-Path $target 'bin\lexiglance.exe')))
        Check 'no Start menu entry without the settings window' (-not (Test-Path $shortcut))
    } else {
        Check 'the installer adds a Start menu entry' (Test-Path $shortcut)
    }
    Check 'the installer starts Lexiglance with Windows' (Autostart)
} else {
    Expand-Archive -Path $Package -DestinationPath $work
}
$bin  = (Get-ChildItem $work -Recurse -Filter lexiglanced.exe | Select-Object -First 1).DirectoryName
$root = Split-Path $bin -Parent

# Nothing of the build environment (MSYS2) may help the programs find what they load.
$env:PATH = "$env:SystemRoot\System32;$env:SystemRoot;$env:SystemRoot\System32\WindowsPowerShell\v1.0"
# A portable home, so the test leaves the user's settings and dictionaries alone.
$env:LEXIGLANCE_HOME = Join-Path $work 'home'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

if ($NoGui) {
    Check 'neither the settings window nor Qt is installed' (@(Get-ChildItem $bin -Include 'lexiglance.exe', 'Qt6*.dll', 'libicu*.dll', 'qt.conf' -Recurse).Count -eq 0 -and -not (Test-Path (Join-Path $root 'share\qt6')))
} else {
    foreach ($plugin in 'platforms\qwindows.dll', 'styles\*.dll', 'imageformats\*.dll', 'tls\qschannelbackend.dll') {
        Check "Qt plugin $plugin" (@(Get-ChildItem (Join-Path $root "share\qt6\plugins\$plugin") -ErrorAction SilentlyContinue).Count -gt 0)
    }
    Check 'qt.conf next to the programs' (Test-Path (Join-Path $bin 'qt.conf'))
}

# lexiglancectl is a console program. (The words are spelled as code points: this script stays ASCII.)
$fixture   = Join-Path $PSScriptRoot '..\..\tests\data\fixture'
$conjugated = -join [char[]](0x98DF, 0x3079, 0x3055, 0x305B, 0x3089, 0x308C, 0x306A, 0x304B, 0x3063, 0x305F)
$lemma      = -join [char[]](0x98DF, 0x3079, 0x308B)
& "$bin\lexiglancectl.exe" import $fixture | Out-Null
Check 'lexiglancectl imports a dictionary' ($LASTEXITCODE -eq 0)
$found = (& "$bin\lexiglancectl.exe" lookup $conjugated) -join "`n"
Check 'a conjugated word is found' ($LASTEXITCODE -eq 0 -and $found.Contains($lemma))

# The daemon and the settings application are windowed programs: they are waited for. A missing DLL fails at start.
$daemon = Start-Process "$bin\lexiglanced.exe" -ArgumentList '--version' -Wait -PassThru
Check 'the daemon starts' ($daemon.ExitCode -eq 0)
# As the installer hands it over, and as it reads it back from the settings; an unknown one changes nothing.
$codes = foreach ($code in 'ja', 'xx') { (Start-Process "$bin\lexiglanced.exe" -ArgumentList '--interface-language', $code -Wait -PassThru).ExitCode }
Check 'the daemon keeps the language chosen in the installer' ("$codes" -eq '0 2' -and (Get-Content "$env:LEXIGLANCE_HOME\config\config.json" -Raw).Contains('"interface_language": "ja"'))
if (-not $NoGui) {
    $shot     = Join-Path $work 'about.png'
    $settings = Start-Process "$bin\lexiglance.exe" -ArgumentList '--screenshot', 'about', "`"$shot`"", '100' -Wait -PassThru
    Check 'the settings application starts and draws a page' ($settings.ExitCode -eq 0 -and (Test-Path $shot) -and (Get-Item $shot).Length -gt 10000)
}

if ($installer) {
    # _? runs the uninstaller in place and waits for it, instead of starting a copy of it and returning at once.
    function Uninstall([string]$Options) {
        (Start-Process (Join-Path $target 'Uninstall.exe') -ArgumentList "$Options _?=$target" -Wait -PassThru).ExitCode -eq 0
    }
    # The settings, dictionaries and models the programs keep outside the program's folder. Only on CI: elsewhere they
    # would be someone's own, which the second uninstall below deletes.
    $data = @((Join-Path $env:APPDATA 'Lexiglance\config\smoke-test'), (Join-Path $env:LOCALAPPDATA 'Lexiglance\data\smoke-test'))
    $ci = [bool]$env:GITHUB_ACTIONS
    if ($ci) {
        foreach ($file in $data) { New-Item -ItemType File -Force -Path $file | Out-Null }
    }
    $removed = Uninstall '/S /KEEPDATA'
    Check 'the uninstaller removes the programs and the Start menu entry' ($removed -and -not (Test-Path (Join-Path $target 'bin')) -and -not (Test-Path $shortcut))
    Check 'the uninstaller stops starting Lexiglance with Windows' (-not (Autostart))
    if ($ci) {
        Check 'the uninstaller keeps settings and dictionaries when asked to (/KEEPDATA)' (@($data | Where-Object { Test-Path $_ }).Count -eq 2)
        # Installed again, and uninstalled as by default: everything goes.
        $again = Start-Process $Package -ArgumentList "/S /D=$target" -Wait -PassThru
        $removed = $again.ExitCode -eq 0 -and (Uninstall '/S')
        Check 'the uninstaller deletes settings and dictionaries by default' ($removed -and @($data | Where-Object { Test-Path $_ }).Count -eq 0 -and -not (Test-Path (Join-Path $env:LOCALAPPDATA 'Lexiglance')))
        Check 'the uninstaller removes the Apps list entry' (-not (Test-Path 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\Lexiglance'))
    }
}

Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
if ($failures -gt 0) {
    Write-Output "$failures checks failed"
    exit 1
}
Write-Output 'the package works on its own'
