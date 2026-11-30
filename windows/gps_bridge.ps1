# windows/gps_bridge.ps1 - a USB GPS for kraken_doa on Windows.
# Added in the Dreikor17 fork of the suite (2026-11-29); MIT like the rest of windows/.
#
# kraken_doa takes its position from gpsd's JSON protocol on 127.0.0.1:2947
# (src/networking/gpsd_client.cpp), and there is no gpsd on Windows. This
# script stands in for it: it reads the GPS's NMEA sentences from its COM
# port and serves the few gpsd reports kraken_doa reads - DEVICES (a GPS is
# there), TPV (fix mode, time, lat / lon, altitude, speed, course) and SKY
# (satellites used / seen) - on 127.0.0.1:2947. Nothing to install: Windows
# PowerShell 5.1 has the serial port and the socket.
#
#   gps.bat                     find the GPS (the COM port that sends NMEA) and serve it
#   gps.bat -Port COM5          that port (-Baud 9600 to skip the speed search)
#   gps.bat -List               show the COM ports and stop
#   gps.bat -Replay file.nmea   play a recorded NMEA file instead of a GPS (tests)
#   gps.bat -Stop               stop a running bridge
#
# kraken_doa runs it when the page's Connect asks (src/gps_bridge.cpp: -Managed
# -StatusFile <file> -LogFile <file>, with no window) - never by itself at launch -
# and stops it when the location source changes or kraken_doa ends; Refresh runs
# -List -StatusFile <file> for the port list. The page's Station Information shows
# the state it writes (searching / running / lost / failed / busy, why, and the
# COM ports). One attempt per Connect: a search that finds nothing says why and
# ends. A port in use is waited for a few seconds before it counts as in use.
# -Auto: quiet when a bridge already runs. The port and speed that worked are
# remembered (%LOCALAPPDATA%\KrakenSDR\gps_bridge.json) and tried first by Auto.
# A GPS unplugged while it runs is waited for on the same port. kraken_doa
# connects by itself (it retries every few seconds). Ctrl+C stops it.
param(
    [string]$Port = '',
    [int]$Baud = 0,
    [int]$ListenPort = 2947,
    [string]$Replay = '',
    [switch]$List,
    [switch]$Auto,
    [switch]$Stop,
    [switch]$Managed,
    [string]$StatusFile = '',
    [string]$LogFile = ''
)
$ErrorActionPreference = 'Stop'
if ($Managed) { $Auto = $true }
try { $Host.UI.RawUI.WindowTitle = 'KrakenSDR GPS' } catch { }
$Inv = [Globalization.CultureInfo]::InvariantCulture   # JSON and NMEA use '.' whatever Windows' language
# What it does goes to the console, and with -LogFile to that file too (kraken_doa runs it with no
# window: the log is where a failure explains itself). Started afresh each run, kept small
if ($LogFile) { try { Set-Content -LiteralPath $LogFile -Value ("gps_bridge.ps1 started " + [DateTime]::Now.ToString('yyyy-MM-dd HH:mm:ss', [Globalization.CultureInfo]::InvariantCulture)) -Encoding ascii } catch { $LogFile = '' } }
function Say([string]$m) {
    Write-Host $m
    if ($LogFile) {
        try {
            if ((Get-Item -LiteralPath $LogFile).Length -lt 1MB) {
                Add-Content -LiteralPath $LogFile -Value ([DateTime]::Now.ToString('HH:mm:ss ', [Globalization.CultureInfo]::InvariantCulture) + $m) -Encoding ascii
            }
        } catch { }
    }
}
function Num([double]$v, [string]$fmt) { return $v.ToString($fmt, $Inv) }

# --- the COM ports and what Windows calls them --------------------------------
function Get-ComPorts {
    $names = @{}
    try {
        Get-CimInstance Win32_PnPEntity -ErrorAction Stop | Where-Object { $_.Name -match '\((COM\d+)\)' } |
            ForEach-Object { if ($_.Name -match '\((COM\d+)\)') { $names[$Matches[1]] = $_.Name } }
    } catch { }
    $ports = [System.IO.Ports.SerialPort]::GetPortNames() | Sort-Object -Unique
    foreach ($p in $ports) {
        $n = if ($names.ContainsKey($p)) { $names[$p] } else { $p }
        [pscustomobject]@{ Port = $p; Name = $n;
                           LooksGps = ($n -match 'u-blox|ublox|GPS|GNSS|SiRF|Prolific|PL2303|BU-353|Garmin|NMEA') }
    }
}

# Open a port without touching DTR / RTS: on many boards (ESP32 and the like)
# those lines are wired to reset, and a GPS needs neither
function Open-Port([string]$p, [int]$b) {
    $sp = [System.IO.Ports.SerialPort]::new($p, $b, [System.IO.Ports.Parity]::None, 8, [System.IO.Ports.StopBits]::One)
    $sp.DtrEnable = $false
    $sp.RtsEnable = $false
    $sp.Handshake = [System.IO.Ports.Handshake]::None
    $sp.ReadTimeout = 200
    $sp.Open()
    return $sp
}

# Does the port send NMEA at this speed? Listens up to 2.5 s
# Does the port send NMEA at this speed? Listens up to 2.5 s. 'nmea', 'quiet' (open, but no
# NMEA: another speed, a binary mode, not a GPS), 'busy' (another program has the port - waited
# for up to 6 s first: a bridge that was just stopped lets go of it a moment later) or 'gone'
# (it can't be opened at all). A busy port used to count as "no NMEA" at once, at every speed
function Test-Nmea([string]$p, [int]$b) {
    $sp = $null
    $busyUntil = [DateTime]::UtcNow.AddSeconds(6)
    while (-not $sp) {
        try { $sp = Open-Port $p $b }
        catch [System.UnauthorizedAccessException] {
            if ([DateTime]::UtcNow -ge $busyUntil) { return 'busy' }
            Start-Sleep -Milliseconds 500
        }
        catch { if ($_.Exception.InnerException -is [System.UnauthorizedAccessException] -and [DateTime]::UtcNow -lt $busyUntil) { Start-Sleep -Milliseconds 500 } else { return $(if ($_.Exception.InnerException -is [System.UnauthorizedAccessException]) { 'busy' } else { 'gone' }) } }
    }
    try {
        $buf = ''
        $until = [DateTime]::UtcNow.AddSeconds(2.5)
        while ([DateTime]::UtcNow -lt $until) {
            if ($sp.BytesToRead -gt 0) { $buf += $sp.ReadExisting() }
            if ($buf -match '\$G[PNLAB](RMC|GGA),') { return 'nmea' }
            Start-Sleep -Milliseconds 100
        }
        return 'quiet'
    } catch { return 'gone' }
    finally { try { $sp.Close() } catch { } }
}

# -Stop: every other running bridge (run.bat stop)
if ($Stop) {
    $n = 0
    $script:stopped = @()
    Get-CimInstance Win32_Process -Filter "Name='powershell.exe'" |
        Where-Object { $_.ProcessId -ne $PID -and $_.CommandLine -match 'gps_bridge\.ps1' -and $_.CommandLine -notmatch '-Stop' } |
        ForEach-Object { try { Stop-Process -Id $_.ProcessId -Force -ErrorAction Stop; $n++; $script:stopped += @($_.ProcessId) } catch { } }
    if ($n) {
        # gone for real before this returns: the next bridge probes the COM port right after
        foreach ($id in $script:stopped) { try { Wait-Process -Id $id -Timeout 5 -ErrorAction Stop } catch { } }
        Start-Sleep -Milliseconds 500   # Windows lets go of the port a moment after the process ends
        Say "GPS bridge stopped."
    }
    exit 0
}

# The port that worked last time (tried first, so a restart doesn't search)
$MemDir = Join-Path $env:LOCALAPPDATA 'KrakenSDR'
$MemFile = Join-Path $MemDir 'gps_bridge.json'
$mem = $null
try { if (Test-Path -LiteralPath $MemFile) { $mem = Get-Content -LiteralPath $MemFile -Raw | ConvertFrom-Json } } catch { $mem = $null }

$ports = @(Get-ComPorts)

# The state for kraken_doa (-StatusFile): key=value lines, then one "comport=<port><TAB><name>"
# per COM port. Replaced whole (a temporary file moved over it), so a reader never sees half of it
function Write-Status([string]$state, [string]$port = '', [int]$baud = 0, [string]$message = '') {
    if (-not $StatusFile) { return }
    $clean = { param($t) ($t -replace '[\r\n\t]', ' ') }
    $lines = @("state=$state", "port=$port", "baud=$baud", ("message=" + (& $clean $message)))   # (a comma binds before +)
    foreach ($p in $ports) { $lines += ('comport=' + $p.Port + "`t" + (& $clean $p.Name)) }
    try {
        $dir = Split-Path -Parent $StatusFile
        if ($dir) { New-Item -ItemType Directory -Force $dir | Out-Null }
        $tmp = $StatusFile + '.tmp'
        [IO.File]::WriteAllLines($tmp, [string[]]$lines, [Text.UTF8Encoding]::new($false))
        Move-Item -LiteralPath $tmp -Destination $StatusFile -Force
    } catch { }
}
$FailCode = if ($Managed) { 2 } else { 1 }

if ($List) {
    if (-not $ports) { Say 'No COM ports.' }
    $ports | ForEach-Object { Say ("  {0,-6} {1}{2}" -f $_.Port, $_.Name, $(if ($_.LooksGps) { '   (looks like a GPS)' } else { '' })) }
    if ($mem -and $mem.Port) { Say "  (last used: $($mem.Port) at $($mem.Baud) baud)" }
    # -List -StatusFile <file>: the ports for kraken_doa's port list (its Refresh), in the status
    # file's format - only listed, none opened
    if ($StatusFile) { Write-Status 'listed' }
    exit 0
}

# The gpsd port before the COM ports: when it is taken, a bridge (or another gpsd) already
# serves kraken_doa, and probing the COM ports would only fight it for the GPS
try {
    $listener = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, $ListenPort)
    $listener.Start()
} catch {
    Write-Status 'busy' '' 0 "127.0.0.1:$ListenPort is taken by another GPS program (or a gps.bat window)"
    if ($Auto) { exit 0 }
    Say "Error: can't listen on 127.0.0.1:$ListenPort - is the GPS bridge already running (its window), or another GPS program?"
    exit 1
}
Write-Status 'searching'

# --- the source: a GPS, or a recording ----------------------------------------
$src = $null; $srcName = ''; $replayLines = $null; $replayAt = 0
if ($Replay) {
    $replayLines = @(Get-Content -LiteralPath $Replay | Where-Object { $_ -match '^\$' })
    if (-not $replayLines) { Say "Error: no NMEA sentences in $Replay"; exit 1 }
    $srcName = 'replay'
    Say "==> Playing $Replay ($($replayLines.Count) sentences, one fix a second)"
    Write-Status 'running' 'replay' 0
} else {
    $bauds = if ($Baud -gt 0) { @($Baud) } else { @(9600, 4800, 38400, 115200) }
    # One pass over the ports (listed afresh: a GPS plugged in since). True with $srcName / $Baud
    # set, else $script:why says what each port did. $quiet: no 'searching' state (a retry - the
    # page keeps showing the failure and its picker)
    function Find-Gps([bool]$quiet) {
        $script:ports = @(Get-ComPorts)
        $try = if ($Port) { @($script:ports | Where-Object { $_.Port -eq $Port }) } else { @($script:ports | Sort-Object { -not $_.LooksGps }, Port) }
        if ($Port -and -not $try) { $try = @([pscustomobject]@{ Port = $Port; Name = $Port; LooksGps = $true }) }
        # last time's port first, at last time's speed first
        if (-not $Port -and $mem -and $mem.Port -and ($try | Where-Object { $_.Port -eq $mem.Port })) {
            $try = @($try | Where-Object { $_.Port -eq $mem.Port }) + @($try | Where-Object { $_.Port -ne $mem.Port })
        }
        if (-not $try) { $script:why = 'no COM port: is the GPS plugged in?'; return $false }
        $reasons = @()
        foreach ($c in $try) {
            $order = $bauds
            if ($Baud -le 0 -and $mem -and $c.Port -eq $mem.Port -and [int]$mem.Baud -gt 0) {
                $order = @([int]$mem.Baud) + @($bauds | Where-Object { $_ -ne [int]$mem.Baud })
            }
            $res = ''
            foreach ($b in $order) {
                Say "    $($c.Port) at $b ... ($($c.Name))"
                if (-not $quiet) { Write-Status 'searching' $c.Port $b }
                $res = Test-Nmea $c.Port $b
                Say "      -> $res"
                if ($res -eq 'nmea') { $script:srcName = $c.Port; $script:Baud = $b; return $true }
                if ($res -ne 'quiet') { break }   # in use / gone: another speed can't do better
            }
            $reasons += $(switch ($res) {
                'busy'  { "$($c.Port) is in use by another program" }
                'gone'  { "$($c.Port) could not be opened" }
                default { "$($c.Port) sends no NMEA at " + ($order -join ', ') + ' baud (in a binary mode?)' }
            })
        }
        $script:why = $reasons -join '; '
        return $false
    }
    # One attempt (the user's choice 2026-11-29: they press Connect again after fixing what the
    # failure names - no retrying behind their back)
    if (Find-Gps $false) {
        try { $src = Open-Port $srcName $Baud }
        catch { $script:why = "$srcName sent NMEA but could not be opened again (in use?)"; $script:srcName = '' }
    }
    if (-not $src) {
        Write-Status 'failed' $Port $(if ($Port) { $Baud } else { 0 }) $script:why
        Say "Error: no GPS found - $($script:why)"
        if (-not $Managed) { Say 'Check the GPS is plugged in and in NMEA mode (gps.bat -List), or name it: gps.bat -Port COM5' }
        exit $FailCode
    }
    Say "==> GPS on $srcName at $Baud baud"
    Write-Status 'running' $srcName $Baud
    try {
        New-Item -ItemType Directory -Force $MemDir | Out-Null
        (@{ Port = $srcName; Baud = $Baud } | ConvertTo-Json -Compress) | Set-Content -LiteralPath $MemFile -Encoding ascii
    } catch { }
}

# --- the gpsd stand-in (listening since the start) -----------------------------
Say "==> Serving it as gpsd on 127.0.0.1:$ListenPort - leave this window open (Ctrl+C stops)"

$clients = New-Object System.Collections.ArrayList
function Send-All([string]$json) {
    foreach ($cl in @($clients)) {
        try { $cl.W.Write($json + "`n") }
        catch { try { $cl.C.Close() } catch { }; [void]$clients.Remove($cl); Say '    kraken_doa disconnected' }
    }
}
function Device-Json { return '{"class":"DEVICE","path":"' + $srcName + '","driver":"NMEA0183","bps":' + $Baud + '}' }

# NMEA state, combined into one TPV per RMC (a fix a second)
$st = @{ Mode = 0; Lat = 0.0; Lon = 0.0; Alt = $null; Speed = 0.0; Track = $null; Time = '';
         Used = 0; Seen = @{}; GsaMode = 0; GgaQual = 0; Fixes = 0; LastSay = [DateTime]::MinValue }

function Test-Checksum([string]$s) {
    $star = $s.LastIndexOf('*')
    if ($s.Length -lt 4 -or $star -lt 1 -or $star + 3 -gt $s.Length) { return $false }
    $x = 0
    for ($i = 1; $i -lt $star; $i++) { $x = $x -bxor [int][char]$s[$i] }
    return ($x.ToString('X2') -eq $s.Substring($star + 1, 2).ToUpperInvariant())
}
function Get-Deg([string]$v, [string]$hemi, [int]$degDigits) {
    if (-not $v -or $v.Length -lt $degDigits + 2) { return $null }
    $d = [double]::Parse($v.Substring(0, $degDigits), $Inv)
    $m = [double]::Parse($v.Substring($degDigits), $Inv)
    $deg = $d + $m / 60.0
    if ($hemi -eq 'S' -or $hemi -eq 'W') { $deg = -$deg }
    return $deg
}
function Get-Dbl([string]$v) { if ($v) { return [double]::Parse($v, $Inv) } else { return $null } }

function Handle-Sentence([string]$s) {
    $s = $s.Trim()
    if (-not $s.StartsWith('$') -or -not (Test-Checksum $s)) { return }
    $f = $s.Substring(1, $s.LastIndexOf('*') - 1).Split(',')
    if ($f[0].Length -lt 5) { return }
    $talker = $f[0].Substring(0, 2); $type = $f[0].Substring(2)
    try {
        switch ($type) {
            'GGA' {
                $st.GgaQual = [int](Get-Dbl $f[6])
                if ($f[7]) { $st.Used = [int](Get-Dbl $f[7]) }
                $a = Get-Dbl $f[9]; if ($a -ne $null) { $st.Alt = $a }
            }
            'GSA' { if ($f[2]) { $st.GsaMode = [int]$f[2] } }
            'GSV' { if ($f[2] -eq '1' -and $f[3]) { $st.Seen[$talker] = [int]$f[3] } }
            'RMC' {
                $ok = ($f[2] -eq 'A')
                $t = $f[1]; $d = $f[9]
                if ($t.Length -ge 6) {
                    $date = if ($d.Length -eq 6) { '20' + $d.Substring(4, 2) + '-' + $d.Substring(2, 2) + '-' + $d.Substring(0, 2) }
                            else { [DateTime]::UtcNow.ToString('yyyy-MM-dd', $Inv) }
                    $frac = if ($t.Length -gt 7) { ('{0:000}' -f [int]([double]::Parse('0' + $t.Substring(6), $Inv) * 1000)) } else { '000' }
                    $st.Time = $date + 'T' + $t.Substring(0, 2) + ':' + $t.Substring(2, 2) + ':' + $t.Substring(4, 2) + '.' + $frac + 'Z'
                }
                if ($ok) {
                    $lat = Get-Deg $f[3] $f[4] 2; $lon = Get-Deg $f[5] $f[6] 3
                    if ($lat -ne $null -and $lon -ne $null) { $st.Lat = $lat; $st.Lon = $lon }
                    $kn = Get-Dbl $f[7]; $st.Speed = if ($kn -ne $null) { $kn * 0.514444 } else { 0.0 }
                    $st.Track = Get-Dbl $f[8]
                    $st.Mode = if ($st.GsaMode -ge 2) { $st.GsaMode } elseif ($st.Alt -ne $null) { 3 } else { 2 }
                } else { $st.Mode = 1 }
                Emit-Fix
            }
        }
    } catch { }   # a garbled field: skip the sentence
}

function Emit-Fix {
    $j = '{"class":"TPV","device":"' + $srcName + '","mode":' + $st.Mode
    if ($st.Time) { $j += ',"time":"' + $st.Time + '"' }
    if ($st.Mode -ge 2) {
        $j += ',"lat":' + (Num $st.Lat 'F7') + ',"lon":' + (Num $st.Lon 'F7')
        if ($st.Mode -ge 3 -and $st.Alt -ne $null) { $j += ',"altMSL":' + (Num $st.Alt 'F1') }
        $j += ',"speed":' + (Num $st.Speed 'F2')
        if ($st.Track -ne $null) { $j += ',"track":' + (Num $st.Track 'F1') }
    }
    Send-All ($j + '}')
    $seen = 0; foreach ($v in $st.Seen.Values) { $seen += $v }
    Send-All ('{"class":"SKY","device":"' + $srcName + '","uSat":' + $st.Used + ',"nSat":' + [Math]::Max($seen, $st.Used) + '}')
    $st.Fixes++
    if (([DateTime]::UtcNow - $st.LastSay).TotalSeconds -ge 10) {
        $st.LastSay = [DateTime]::UtcNow
        $what = switch ($st.Mode) { 3 { '3D fix' } 2 { '2D fix' } default { 'no fix yet' } }
        Say ("    {0}, {1} satellites used, kraken_doa connected: {2}" -f $what, $st.Used, $(if ($clients.Count) { 'yes' } else { 'not yet' }))
    }
}

# --- the loop -----------------------------------------------------------------
$pending = ''
$script:ri = 0
$retryAt = [DateTime]::UtcNow
try {
    while ($true) {
        while ($listener.Pending()) {
            $c = $listener.AcceptTcpClient(); $c.NoDelay = $true
            $w = [System.IO.StreamWriter]::new($c.GetStream(), [Text.UTF8Encoding]::new($false))
            $w.AutoFlush = $true; $w.NewLine = "`n"
            $cl = [pscustomobject]@{ C = $c; W = $w }
            [void]$clients.Add($cl)
            try {
                $w.Write('{"class":"VERSION","release":"3.25","rev":"gps_bridge.ps1","proto_major":3,"proto_minor":15}' + "`n")
                $w.Write('{"class":"DEVICES","devices":[' + (Device-Json) + ']}' + "`n")
                $w.Write('{"class":"WATCH","enable":true,"json":true}' + "`n")
            } catch { }
            Say '    kraken_doa connected'
        }
        foreach ($cl in @($clients)) {   # its ?WATCH and the like: read and dropped
            try { $ns = $cl.C.GetStream(); while ($ns.DataAvailable) { [void]$ns.ReadByte() } }
            catch { [void]$clients.Remove($cl) }
        }
        if ($replayLines) {
            # one fix a second: the sentences up to and including the next RMC
            if (([DateTime]::UtcNow - [DateTime]::FromBinary($replayAt)).TotalMilliseconds -ge 1000) {
                $replayAt = [DateTime]::UtcNow.ToBinary()
                do {
                    $s = $replayLines[$script:ri % $replayLines.Count]; $script:ri++
                    Handle-Sentence $s
                } until ($s -match '^\$G.RMC,')
            }
        } elseif ($src) {
            try {
                if ($src.BytesToRead -gt 0) {
                    $pending += $src.ReadExisting()
                    $parts = $pending -split "`n"
                    $pending = $parts[-1]
                    for ($i = 0; $i -lt $parts.Count - 1; $i++) { Handle-Sentence $parts[$i] }
                    if ($pending.Length -gt 4096) { $pending = '' }
                }
            } catch {
                # unplugged (a bumped cable): tell kraken_doa there is no fix, wait for the same port
                try { $src.Close() } catch { }
                $src = $null; $pending = ''
                $st.Mode = 1; $st.Used = 0; Emit-Fix
                Say "    GPS on $srcName lost - waiting for it to come back"
                Write-Status 'lost' $srcName $Baud "$srcName unplugged - waiting for it"
                $retryAt = [DateTime]::UtcNow
            }
        } elseif (([DateTime]::UtcNow - $retryAt).TotalSeconds -ge 2) {
            $retryAt = [DateTime]::UtcNow
            try { $src = Open-Port $srcName $Baud; Say "    GPS on $srcName back"; Write-Status 'running' $srcName $Baud } catch { $src = $null }
        }
        Start-Sleep -Milliseconds 50
    }
} finally {
    if ($src) { try { $src.Close() } catch { } }
    try { $listener.Stop() } catch { }
}
