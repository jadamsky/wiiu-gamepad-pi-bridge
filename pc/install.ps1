# SPDX-License-Identifier: GPL-3.0-only
# Installs the built app on the gaming PC. Run it there as administrator:
#   powershell -ExecutionPolicy Bypass -File pc\install.ps1 [step] -Bridge ADDRESS-OF-THE-PI
# Steps: app, driver, settings, autostart, home, status, undo. None = all but undo.
param([string] $Step = 'all', [string] $Bridge = '')
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$from = if (Test-Path "$PSScriptRoot\Toffee.exe") { $PSScriptRoot } else { "$PSScriptRoot\toffee\dist" } # deploy.sh puts them together
$to = "$env:LOCALAPPDATA\Programs\Toffee"
$link = "$env:APPDATA\Microsoft\Windows\Start Menu\Programs\Toffee (GamePad).lnk"
$startup = "$env:APPDATA\Microsoft\Windows\Start Menu\Programs\Startup\Toffee (GamePad).lnk"
$driver = 'ViGEm.ViGEmBus'
$gameBar = 'HKCU:\Software\Microsoft\GameBar'

function Get-Bus { Get-PnpDevice -PresentOnly -ErrorAction SilentlyContinue | Where-Object FriendlyName -match 'Virtual Gamepad Emulation|ViGEm' }
function Assert-Closed { if (Get-Process Toffee, toffee-cli -ErrorAction SilentlyContinue) { throw 'Toffee is running. Close it first.' } }

function New-Shortcut([string] $path, [string] $arguments) {
    $shell = New-Object -ComObject WScript.Shell
    $shortcut = $shell.CreateShortcut($path)
    $shortcut.TargetPath = "$to\Toffee.exe"
    $shortcut.Arguments = $arguments
    $shortcut.WorkingDirectory = $to
    $shortcut.Save()
}

function Install-App {
    New-Item -ItemType Directory -Force $to | Out-Null
    foreach ($name in 'Toffee.exe', 'toffee-cli.exe') {
        # Windows lets a running program be renamed but not overwritten, so nobody has to stop playing
        Remove-Item "$to\$name.old" -ErrorAction SilentlyContinue
        if (Get-Process ([IO.Path]::GetFileNameWithoutExtension($name)) -ErrorAction SilentlyContinue) {
            # If an .old is still there, that is the one running, and the other can simply be replaced
            if (-not (Test-Path "$to\$name.old")) { Move-Item "$to\$name" "$to\$name.old" }
            "app: $name is running; the new version starts when it is closed and opened again"
        }
        Copy-Item "$from\$name" "$to\$name" -Force
        if ((Get-FileHash "$from\$name").Hash -ne (Get-FileHash "$to\$name").Hash) { throw "$name was not copied correctly" }
    }
    New-Shortcut $link ''
    "app: installed in $to"
}

function Install-Driver {
    if (Get-Bus) { 'driver: already there'; return }
    winget install --id $driver -e --source winget --silent --disable-interactivity --accept-source-agreements --accept-package-agreements 2>&1 |
        Where-Object { $_ -match '\w{3}' -and $_ -notmatch '[^\x00-\x7f]' }
    "driver: installer finished with code $LASTEXITCODE"
    if (-not (Get-Bus)) { throw 'driver: Windows does not show the virtual gamepad bus' }
}

function Set-Settings {
    Assert-Closed # it would write its own values back when it closes
    $key = 'HKCU:\Software\Toffee\Toffee\Frontend'
    if (-not (Test-Path $key)) { New-Item $key -Force | Out-Null }
    if (-not $Bridge -and -not (Get-ItemProperty $key).networkBridge) { throw 'settings: give the address of the Pi with -Bridge' }
    $wanted = [ordered]@{ networkBridge = $Bridge; autoStream = 'true'; virtualPad = 'true'; touchAsMouse = 'true' }
    foreach ($name in $wanted.Keys) {
        # Only what is not set yet: later choices in the app win
        if (-not (Get-ItemProperty $key).$name) { Set-ItemProperty $key $name $wanted[$name] }
        "setting: $name = $((Get-ItemProperty $key).$name)"
    }
}

function Set-Autostart {
    New-Shortcut $startup '--minimized'
    'autostart: Toffee opens minimised when this user logs in'
}

function Set-HomeButton {
    # Steam ignores the Xbox button, which is what HOME arrives as, while Windows' Game Bar uses it.
    # Same as Windows Settings > Gaming > Game Bar; Steam notices at once.
    if (-not (Test-Path $gameBar)) { New-Item $gameBar -Force | Out-Null }
    Set-ItemProperty $gameBar UseNexusForGameBarEnabled 0 -Type DWord
    'home: the HOME button goes to Steam, not to the Game Bar'
}

function Show-Status {
    foreach ($name in 'Toffee.exe', 'toffee-cli.exe') {
        if (Test-Path "$to\$name") { "app: $name $((Get-FileHash "$to\$name").Hash.Substring(0, 16).ToLower())" } else { "app: no $name" }
    }
    "autostart: $(if (Test-Path $startup) { 'on' } else { 'off' })"
    "home: goes to $(if ((Get-ItemProperty $gameBar -ErrorAction SilentlyContinue).UseNexusForGameBarEnabled -eq 0) { 'Steam' } else { 'the Game Bar' })"
    $bus = Get-Bus
    if ($bus) { "driver: $($bus.FriendlyName), $($bus.Status)" } else { 'driver: not installed' }
    foreach ($flag in 'Component Based Servicing\RebootPending', 'WindowsUpdate\Auto Update\RebootRequired') {
        if (Test-Path "HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\$flag") { "Windows wants a restart ($flag)" }
    }
}

function Remove-All {
    Assert-Closed
    Remove-Item $link, $startup -ErrorAction SilentlyContinue
    foreach ($folder in $to, "$env:LOCALAPPDATA\Toffee") { if (Test-Path $folder) { Remove-Item $folder -Recurse } }
    if (Test-Path 'HKCU:\Software\Toffee') { Remove-Item 'HKCU:\Software\Toffee' -Recurse }
    Remove-ItemProperty $gameBar UseNexusForGameBarEnabled -ErrorAction SilentlyContinue # Windows' default again
    if (Get-Bus) { winget uninstall --id $driver -e --silent --disable-interactivity | Select-Object -Last 1 }
    'removed; the driver may need a restart to disappear completely'
}

switch ($Step) {
    'all' { Install-App; Install-Driver; Set-Settings; Set-Autostart; Set-HomeButton; Show-Status }
    'app' { Install-App }
    'driver' { Install-Driver }
    'settings' { Set-Settings }
    'autostart' { Set-Autostart }
    'home' { Set-HomeButton }
    'status' { Show-Status }
    'undo' { Remove-All }
    default { throw "unknown step $Step" }
}
