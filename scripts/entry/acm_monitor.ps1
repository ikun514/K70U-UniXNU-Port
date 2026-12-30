# SPDX-License-Identifier: BSD-2-Clause-Patent
# pid.codes 1209:0001 is shared, for private testing only. Never ship this ID.
# Start before reboot with only one test target. No data is written to the port.
param([ValidateRange(1, 600)][int]$Timeout = 300)
$ErrorActionPreference='Stop'
$watch=[Diagnostics.Stopwatch]::StartNew()
$before=[System.IO.Ports.SerialPort]::GetPortNames()
$id = '^USB\\VID_1209&PID_0001[&\\]'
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
    try {
        $port.Open()
        Write-Output "ACM open $($watch.Elapsed.TotalSeconds)"
        while($watch.Elapsed.TotalSeconds -lt $Timeout -and $port.IsOpen){
            try {
                $line=$port.ReadLine().Trim()
                if($line -match '^K70U (VROK OSPASS SYPASS ms=[0-9]{8}|(RELOAD|ACTIVE|CPUS|FTHID|FTSEND|FTSCAN|MREAD|MCOMMIT|WINDOW|SYSIO|VARPAGES)( [0-9]{10}){3})$'){
                    Write-Output "$($watch.Elapsed.TotalSeconds) $line"
                    if ($line.StartsWith('K70U WINDOW 0000000001 ')) {
                        $port.DtrEnable = $false
                        break
                    }
                }
            } catch [System.TimeoutException] {continue}
        }
    } catch { Write-Output "ACM disconnected or unavailable $($watch.Elapsed.TotalSeconds)" }
    finally {
        # Windows can remove the USB device while Close is clearing DTR.
        try { $port.Dispose() }
        catch [System.IO.IOException] {
            if ($name -in [System.IO.Ports.SerialPort]::GetPortNames()) { throw }
        }
    }
    break
}
Write-Output 'Listener ended'
