<#
setup.ps1: sets up the BusyESP light for the person signed in. No admin rights, nothing downloaded.

What it does, and all it does:
  1. Copies busyesp.ps1 to  %LOCALAPPDATA%\BusyESP
  2. Puts a shortcut called "BusyESP" in your Startup folder, so it starts when you sign in
  3. Starts it now, in a minimized window you can open, read and close
No services, no scheduled tasks, no registry changes, and it never goes online.

Set up:  double-click "Set up BusyESP.cmd"        Undo:  double-click "Remove BusyESP.cmd"
#>
param(
    [switch]$Remove,
    [switch]$NoStart,
    [string]$InstallTo = (Join-Path $env:LOCALAPPDATA 'BusyESP'),
    [string]$Startup   = [Environment]::GetFolderPath('Startup')
)
$ErrorActionPreference = 'Stop'
$script   = Join-Path $InstallTo 'busyesp.ps1'
$shortcut = Join-Path $Startup 'BusyESP.lnk'
$ps       = Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe'

function Stop-Running {
    # Only a PowerShell that is running our installed copy, nothing else.
    Get-CimInstance Win32_Process -Filter "Name = 'powershell.exe'" |
        Where-Object { $_.ProcessId -ne $PID -and $_.CommandLine -and $_.CommandLine.Contains("`"$script`"") } |
        ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }
}

try {
    if ($Remove) {
        Stop-Running
        if (Test-Path -LiteralPath $shortcut) { Remove-Item -LiteralPath $shortcut }
        if (Test-Path -LiteralPath $script)   { Remove-Item -LiteralPath $script }
        # The folder goes only if nothing else is in it.
        if ((Test-Path -LiteralPath $InstallTo) -and -not (Get-ChildItem -LiteralPath $InstallTo -Force)) { Remove-Item -LiteralPath $InstallTo }
        Write-Host 'BusyESP is removed. You can unplug the light.' -ForegroundColor Green
        exit 0
    }

    # Things that would stop it working. If your IT team has locked scripts down, this stops; it doesn't work around it.
    if ($ExecutionContext.SessionState.LanguageMode -ne 'FullLanguage') {
        throw 'PowerShell is restricted on this PC. Ask your IT team to approve BusyESP.'
    }
    $rule = @((Get-ExecutionPolicy -Scope MachinePolicy), (Get-ExecutionPolicy -Scope UserPolicy)) | Where-Object { $_ -ne 'Undefined' } | Select-Object -First 1
    if ($rule -in 'Restricted', 'AllSigned') {
        throw "Your company's settings don't allow this script ($rule). Ask your IT team to approve BusyESP."
    }
    if (-not (Test-Path 'Registry::HKEY_CLASSES_ROOT\Outlook.Application\CLSID')) {
        throw "BusyESP needs classic Outlook for Windows, and it isn't on this PC. Nothing was changed."
    }

    Stop-Running
    New-Item -ItemType Directory -Force -Path $InstallTo | Out-Null
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'busyesp.ps1') -Destination $script -Force
    Unblock-File -LiteralPath $script      # you chose to install it, so clear the "from the internet" mark on this one copy

    $link = (New-Object -ComObject WScript.Shell).CreateShortcut($shortcut)
    $link.TargetPath       = $ps
    $link.Arguments        = "-NoLogo -NoProfile -ExecutionPolicy RemoteSigned -File `"$script`""
    $link.WorkingDirectory = $InstallTo
    $link.WindowStyle      = 7             # minimized, not hidden
    $link.Description      = 'Shows your next meeting on the BusyESP light'
    $link.Save()

    if (-not $NoStart) { Start-Process -FilePath $shortcut }

    Write-Host 'BusyESP is set up. It starts by itself every time you sign in.' -ForegroundColor Green
    Write-Host 'Plug in the light and open Outlook. It changes within about 30 seconds.'
    if ((Get-ItemProperty 'HKCU:\Software\Microsoft\Office\16.0\Outlook\Preferences' -ErrorAction SilentlyContinue).UseNewOutlook -eq 1) {
        Write-Host "You're using the new Outlook, which BusyESP can't read. Switch back to classic Outlook for the light to work." -ForegroundColor Yellow
    }
    exit 0
} catch {
    Write-Host $_.Exception.Message -ForegroundColor Red
    exit 1
}
