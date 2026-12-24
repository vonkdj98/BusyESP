<#
busyesp.ps1: tells the BusyESP light how soon your next meeting is.

WINDOWS + CLASSIC OUTLOOK ONLY. It reads the calendar through classic Outlook's COM interface
(Outlook.Application), which the new Outlook and Mac Outlook don't have.
Built-in Windows PowerShell 5.1: nothing to install, no admin rights.

Privacy: it reads only Start, End, BusyStatus and AllDayEvent of each appointment. It never reads
the subject, location, body, organizer or attendees. The light only ever gets one short line:
  FREE        nothing in the next 60 minutes
  NEXT <n>    a meeting starts in n minutes (n = 1..60)
  BUSY <n>    you're in a meeting that ends in n minutes
Minutes are rounded up, so "NEXT 16" holds until exactly 15:00 is left.

Easy way: double-click "Set up BusyESP.cmd" once and it starts by itself when you sign in.
By hand: powershell -NoProfile -ExecutionPolicy Bypass -File .\busyesp.ps1
Stop:  Ctrl+C

Set up the easy way, it has no window. It shows as a small coloured dot by the clock (-Tray): same colour as the
light, grey if something's missing. Point at it to see the status, right-click it to quit.
#>
param([int]$IntervalSeconds = 30, [switch]$Tray)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Runtime.InteropServices

# Outlook's BusyStatus values we count as "a meeting". Free (0) and Working Elsewhere (4) are skipped.
$Counted = @(1, 2, 3)   # Tentative, Busy, Out of Office

function Write-Tick([string]$text) { '{0:HH:mm:ss}  {1}' -f (Get-Date), $text }

# ---------- Outlook: work out the code ----------

function Get-Outlook {
    # Attach to the Outlook that's already running. This never starts Outlook itself.
    try { [Runtime.InteropServices.Marshal]::GetActiveObject('Outlook.Application') } catch { $null }
}

function Get-LightCode($outlook) {
    $now     = Get-Date
    $horizon = $now.AddMinutes(61)

    $items = $outlook.Session.GetDefaultFolder(9).Items     # 9 = default calendar
    $items.IncludeRecurrences = $true                       # expand repeating meetings
    $items.Sort('[Start]')                                  # must come before Restrict
    $filter = "[End] > '{0}' AND [Start] < '{1}'" -f $now.ToString('g'), $horizon.ToString('g')
    $found  = $items.Restrict($filter)                      # not ended, starts within 61 min

    $busyUntil = $null; $nextStart = $null
    $it = $found.GetFirst()
    while ($null -ne $it) {
        # Only these four properties are ever touched.
        $start = $it.Start; $end = $it.End; $status = $it.BusyStatus; $allDay = $it.AllDayEvent
        [void][Runtime.InteropServices.Marshal]::ReleaseComObject($it)
        if ($start -ge $horizon) { break }                  # sorted, so nothing later matters

        if (-not $allDay -and $Counted -contains $status -and $end -gt $now) {
            if ($start -le $now) {
                # In a meeting now. With overlaps, stay busy until the last one ends.
                if ($null -eq $busyUntil -or $end -gt $busyUntil) { $busyUntil = $end }
            } elseif ($null -eq $nextStart -or $start -lt $nextStart) {
                $nextStart = $start
            }
        }
        $it = $found.GetNext()
    }

    if ($busyUntil) {
        return 'BUSY {0}' -f [math]::Max(1, [math]::Ceiling(($busyUntil - $now).TotalMinutes))
    }
    if ($nextStart -and ($nextStart - $now).TotalMinutes -le 60) {
        return 'NEXT {0}' -f [math]::Max(1, [math]::Ceiling(($nextStart - $now).TotalMinutes))
    }
    return 'FREE'
}

# ---------- The light: find it by USB ID, check it's really ours ----------

function Open-Light {
    # Espressif USB serial: VID 303A, PID 1001. Only the COM number is used, nothing else.
    $ports = Get-CimInstance Win32_PnPEntity -Filter "PNPDeviceID LIKE 'USB\\VID_303A&PID_1001%'" |
        ForEach-Object { if ($_.Name -match '\((COM\d+)\)') { $Matches[1] } }

    foreach ($name in $ports) {
        $sp = New-Object System.IO.Ports.SerialPort $name, 115200
        $sp.DtrEnable = $false          # set BEFORE Open() so the board doesn't reset
        $sp.RtsEnable = $false
        $sp.NewLine = "`n"
        $sp.ReadTimeout = 500
        $sp.WriteTimeout = 1000
        try {
            $sp.Open()
            Start-Sleep -Milliseconds 300
            $sp.DiscardInBuffer()
            $sp.WriteLine('PING')
            $deadline = (Get-Date).AddSeconds(2)
            while ((Get-Date) -lt $deadline) {
                try { $line = $sp.ReadLine().Trim() } catch [TimeoutException] { continue }
                if ($line -like 'PONG BusyESP*') { return $sp }
            }
        } catch { }
        # Wrong answer or no answer: not our light, leave this port alone.
        try { $sp.Close() } catch { }
        $sp.Dispose()
    }
    return $null
}

# ---------- Main loop ----------

# Only one copy at a time: two would fight over the light.
$onlyOne = New-Object System.Threading.Mutex $false, 'Local\BusyESP'
try { $mine = $onlyOne.WaitOne(0) } catch [System.Threading.AbandonedMutexException] { $mine = $true }
if (-not $mine) { 'BusyESP is already running.'; exit 0 }
try { $Host.UI.RawUI.WindowTitle = 'BusyESP' } catch { }

# The dot by the clock
$dot = $null; $icons = @{}; $script:quit = $false
if ($Tray) {
    Add-Type -AssemblyName System.Windows.Forms, System.Drawing
    foreach ($c in @{ FREE = '#00AA46'; NEXT = '#0057E7'; SOON = '#FFC800'; BUSY = '#D60000'; OFF = '#808080' }.GetEnumerator()) {
        $bmp = New-Object System.Drawing.Bitmap 32, 32
        $g = [System.Drawing.Graphics]::FromImage($bmp); $g.SmoothingMode = 'AntiAlias'
        $brush = New-Object System.Drawing.SolidBrush ([System.Drawing.ColorTranslator]::FromHtml($c.Value))
        $pen = New-Object System.Drawing.Pen ([System.Drawing.Color]::White), 3
        $g.FillEllipse($brush, 3, 3, 25, 25); $g.DrawEllipse($pen, 3, 3, 25, 25); $g.Dispose()
        $icons[$c.Key] = [System.Drawing.Icon]::FromHandle($bmp.GetHicon())
    }
    $dot = New-Object System.Windows.Forms.NotifyIcon
    $menu = New-Object System.Windows.Forms.ContextMenuStrip
    $menuText = $menu.Items.Add('Starting'); $menuText.Enabled = $false
    $menu.Items.Add('Quit BusyESP').add_Click({ $script:quit = $true })
    $dot.ContextMenuStrip = $menu
}
function Show-Dot([string]$icon, [string]$text) {
    if (-not $dot) { return }
    $dot.Icon = $icons[$icon]; $dot.Text = "BusyESP: $text"; $menuText.Text = $text; $dot.Visible = $true
}
Show-Dot 'OFF' 'starting'

$light = $null; $outlook = $null
$lastNote = ''
function Note([string]$text) {
    # Status messages print once, not every tick.
    if ($text -ne $script:lastNote) { Write-Tick $text; $script:lastNote = $text }
}

try {
    while (-not $script:quit) {
        $tickStart = Get-Date

        if (-not $light) {
            $light = Open-Light
            if ($light) { Note "light found on $($light.PortName)" } else { Note 'light not found - waiting' }
        }

        if (-not $outlook) { $outlook = Get-Outlook }
        $code = $null
        if ($outlook) {
            try { $code = Get-LightCode $outlook }
            catch { $outlook = $null; Note 'Outlook not answering - retrying' }
        } else {
            Note "Outlook isn't open - retrying"
        }

        if ($light -and $code) {
            try {
                $light.DiscardInBuffer()
                $light.WriteLine($code)
                Write-Tick $code
                $lastNote = ''
            } catch {
                try { $light.Close() } catch { }
                $light = $null
                Note 'light unplugged - waiting'
            }
        }

        if (-not $outlook) { Show-Dot 'OFF' "Outlook isn't open" }
        elseif (-not $light) { Show-Dot 'OFF' "light isn't plugged in" }
        elseif ($code -eq 'FREE') { Show-Dot 'FREE' 'free' }
        elseif ($code) {
            $kind, $min = $code -split ' '
            if ($kind -eq 'BUSY') { Show-Dot 'BUSY' "in a meeting, $min min left" }
            else { Show-Dot $(if ([int]$min -le 15) { 'SOON' } else { 'NEXT' }) "meeting in $min min" }
        }

        # Wait for the next check. The dot needs a look a few times a second, or its menu wouldn't open.
        $next = $tickStart.AddSeconds($IntervalSeconds)
        while (-not $script:quit -and (Get-Date) -lt $next) {
            if ($dot) { [System.Windows.Forms.Application]::DoEvents() }
            Start-Sleep -Milliseconds 200
        }
    }
}
finally {
    if ($dot) { $dot.Visible = $false; $dot.Dispose() }
    if ($light) { try { $light.Close() } catch { } }
    $onlyOne.ReleaseMutex()
}
