# SPDX-License-Identifier: GPL-3.0-only
# VISIBLE ON THIS PC: opens the app's window.
# The app window with "Stream by itself" switched on: it must connect, stream, and come back by itself after the
# GamePad was off (seconds 9-14) and after the bridge was gone (seconds 20-24). Streams this PC's display to a fake
# GamePad in WSL; nothing is recorded. Restores the app's settings afterwards.
# -Minimized starts it as Windows does after logging in, and opens it a second time near the end.
param([string] $Screenshot = '', [switch] $Minimized)
$root = Split-Path -Parent $PSScriptRoot
$key = 'HKCU:\Software\Toffee\Toffee\Frontend'
$old = @{}
foreach ($name in 'networkBridge', 'autoStream', 'screenSize') { $old[$name] = (Get-ItemProperty $key -ErrorAction SilentlyContinue).$name }
$out = New-TemporaryFile
$rig = Start-Process wsl.exe -ArgumentList '-d', 'Ubuntu', '--cd', "`"$root`"", '--', 'bash', 'tests/app_rig.sh', '32', 'pad-off=9-14', 'bridge-off=20-24' `
    -RedirectStandardOutput $out -NoNewWindow -PassThru
while (-not ($line = Select-String -Path $out -Pattern '^tcp:(\S+)')) { Start-Sleep -Milliseconds 100 }
$address = $line.Matches[0].Groups[1].Value
if (-not (Test-Path $key)) { New-Item $key -Force | Out-Null }
Set-ItemProperty $key networkBridge $address
Set-ItemProperty $key autoStream 'true'
Set-ItemProperty $key screenSize '' # never change this PC's screen
$program = "$root\pc\toffee\dist\Toffee.exe"
$app = if ($Minimized) { Start-Process $program '--minimized' -PassThru } else { Start-Process $program -PassThru }
try {
    if ($Minimized) {
        Add-Type -Namespace Win -Name Window -MemberDefinition '[DllImport("user32.dll")] public static extern bool IsIconic(IntPtr w);'
        Start-Sleep 28
        $app.Refresh()
        "minimised before the second start: $([Win.Window]::IsIconic($app.MainWindowHandle))"
        $second = Start-Process $program -PassThru
        "second copy ended by itself: $($second.WaitForExit(3000))"
        Start-Sleep 1
        "minimised after it: $([Win.Window]::IsIconic($app.MainWindowHandle))"
    }
    if ($Screenshot) {
        Start-Sleep 5
        Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes, System.Drawing
        Add-Type -Namespace Win -Name Api -MemberDefinition '[DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr w, IntPtr dc, uint flags); [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr w, out System.Drawing.Rectangle r);' -ReferencedAssemblies System.Drawing.Primitives, System.Drawing.Common -ErrorAction SilentlyContinue
        $app.Refresh()
        $window = [Windows.Automation.AutomationElement]::FromHandle($app.MainWindowHandle)
        $named = New-Object Windows.Automation.PropertyCondition([Windows.Automation.AutomationElement]::NameProperty, 'Settings')
        $button = $window.FindFirst('Descendants', $named)
        if ($button) { $button.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke() } else { 'no Settings button found' }
        Start-Sleep 1
        $r = $window.Current.BoundingRectangle
        $bitmap = New-Object Drawing.Bitmap([int]$r.Width, [int]$r.Height)
        $graphics = [Drawing.Graphics]::FromImage($bitmap)
        $dc = $graphics.GetHdc()
        [Win.Api]::PrintWindow($app.MainWindowHandle, $dc, 2) | Out-Null
        $graphics.ReleaseHdc($dc)
        $bitmap.Save($Screenshot)
    }
    $rig.WaitForExit(45000) | Out-Null
} finally {
    if (-not $app.HasExited) { $app.CloseMainWindow() | Out-Null; if (-not $app.WaitForExit(4000)) { $app.Kill(); 'the app had to be killed' } }
    foreach ($name in $old.Keys) {
        if ($null -eq $old[$name]) { Remove-ItemProperty $key $name -ErrorAction SilentlyContinue } else { Set-ItemProperty $key $name $old[$name] }
    }
}
Get-Content $out
Remove-Item $out
