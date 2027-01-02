# SPDX-License-Identifier: BSD-2-Clause-Patent
# pid.codes 1209:0001 and 1209:0002 are shared, for private testing only. Never ship this ID.
# Start before reboot with only one test target. No data is written to the port.
param([ValidateRange(1, 600)][int]$Timeout = 300)
$ErrorActionPreference='Stop'
$watch=[Diagnostics.Stopwatch]::StartNew()
$before=[System.IO.Ports.SerialPort]::GetPortNames()
$id = '^USB\\VID_1209&PID_000[12][&\\]'
if (Get-CimInstance Win32_PnPEntity -Filter "PNPClass='Ports'" | Where-Object PNPDeviceID -Match $id) {
    throw 'Existing test ID on host'
}
Write-Output 'Waiting for a new ACM device'
while($watch.Elapsed.TotalSeconds -lt $Timeout) {
    Start-Sleep -Milliseconds 150
    $added=@([System.IO.Ports.SerialPort]::GetPortNames() | Where-Object { $_ -notin $before })
    if(!$added.Count){continue}
    $target = @(Get-CimInstance Win32_PnPEntity -Filter "PNPClass='Ports'" |
        Where-Object PNPDeviceID -Match $id)
    if ($target.Count -gt 1) { throw 'Ambiguous test devices' }
    if (!$target.Count -or $target[0].Name -notmatch '\((COM[0-9]+)\)') { continue }
    $name = $Matches[1]
    if ($name -notin $added) { continue }
    $port=[System.IO.Ports.SerialPort]::new($name,115200)
    $port.DtrEnable=$true
    $port.ReadTimeout=700
    $windowEnded=$false
    try {
        $port.Open()
        Write-Output "ACM open $($watch.Elapsed.TotalSeconds)"
        while($watch.Elapsed.TotalSeconds -lt $Timeout -and $port.IsOpen){
            try {
                $line=$port.ReadLine().Trim()
                if($line -match '^K70U (VROK OSPASS SYPASS ms=[0-9]{8}|(RELOAD|ACTIVE|CPUS|FTHID|FTSEND|FTSCAN|MREAD|MCOMMIT|WINDOW|SYSIO|VARPAGES|APPLS|LSRENAME|AUTORET|SWIPE|MSCAN|MSCMP|RGFRAME|MCUSTEP|SSHLOAD|SSHSTART|SSHIMAGE|SSHEXIT|KEYHID|KEYSEND|DSILIGHT)( [0-9]{10}){3})$'){
                    Write-Output "$($watch.Elapsed.TotalSeconds) $line"
                    if ($line.StartsWith('K70U WINDOW 0000000001 ')) {
                        $windowEnded=$true
                        $port.DtrEnable = $false
                        break
                    }
                }
            } catch [System.TimeoutException] {continue}
        }
    } catch {
        if (!$windowEnded) { Write-Output "ACM disconnected or unavailable $($watch.Elapsed.TotalSeconds)" }
        else { Write-Output 'ACM closed after WINDOW end' }
    }
    finally {
        # Windows can remove the USB device while Close is clearing DTR.
        try { $port.Dispose() }
        catch {
            # Dispose may be wrapped in a PowerShell invocation exception.
            # The COM name can outlive its device handle during a reboot.
            $cause = $_.Exception.GetBaseException()
            if ($cause -isnot [System.IO.IOException] -and
                $cause -isnot [System.ComponentModel.Win32Exception]) { throw }
            for ($retry = 0; $retry -lt 10; $retry++) {
                if ($name -notin [System.IO.Ports.SerialPort]::GetPortNames()) { break }
                Start-Sleep -Milliseconds 100
            }
            if ($name -in [System.IO.Ports.SerialPort]::GetPortNames()) {
                # A stale COM registration can survive the confirmed end marker.
                $code = if ($cause -is [System.ComponentModel.Win32Exception]) {
                    $cause.NativeErrorCode
                } else { $cause.HResult -band 0xffff }
                if (!$windowEnded -or $code -notin @(433, 1167)) { throw }
                Write-Output "ACM removed after WINDOW end, code $code"
            }
        }
    }
    break
}
Write-Output 'Listener ended'
