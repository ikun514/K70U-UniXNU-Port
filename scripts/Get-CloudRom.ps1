# Optional administrator entry point for a temporary WLAN host route.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][System.Net.IPAddress]$InstanceIP,
    [Parameter(Mandatory)][string]$Login,
    [Parameter(Mandatory)][string]$RemoteFile,
    [Parameter(Mandatory)][string]$OutputFile,
    [Parameter(Mandatory)][string]$KeyFile,
    [Parameter(Mandatory)][string]$KnownHosts,
    [ValidateRange(1,16)][int]$Jobs = 8,
    [string]$InterfaceAlias = 'WLAN'
)
$ErrorActionPreference = 'Stop'
$ip = $InstanceIP.ToString()
$python = (Get-Command python.exe -CommandType Application | Select-Object -First 1).Source
& $python -c 'import ipaddress, sys; ip = ipaddress.IPv4Address(sys.argv[1]); sys.exit(0 if ip.is_global and not ip.is_multicast else 1)' $ip
if ($LASTEXITCODE -ne 0) { throw 'Expected a public unicast IPv4 address' }
$adapter = @(Get-NetAdapter -Physical | Where-Object {
    $_.Name -eq $InterfaceAlias -and $_.Status -eq 'Up' -and $_.MediaType -eq 'Native 802.11'
})
if ($adapter.Count -ne 1) { throw 'Expected one active WLAN adapter' }
$index = $adapter[0].ifIndex
$gateway = Get-NetRoute -InterfaceIndex $index -AddressFamily IPv4 -DestinationPrefix '0.0.0.0/0' |
    Where-Object { $_.NextHop -ne '0.0.0.0' } |
    Sort-Object RouteMetric | Select-Object -First 1 -ExpandProperty NextHop
if (-not $gateway) { throw 'WLAN gateway unavailable' }
$prefix = "$ip/32"
$created = $null
try {
    $existing = @(Get-NetRoute -AddressFamily IPv4 -PolicyStore ActiveStore |
        Where-Object { $_.DestinationPrefix -eq $prefix })
    if ($existing.Count -eq 0) {
        $created = New-NetRoute -DestinationPrefix $prefix -InterfaceIndex $index -NextHop $gateway -RouteMetric 1 -PolicyStore ActiveStore
    }
    $route = Find-NetRoute -RemoteIPAddress $ip | Where-Object { $_.DestinationPrefix -eq $prefix }
    if (-not $route -or $route.InterfaceIndex -ne $index) {
        throw 'WLAN host route not selected. Existing routes will be preserved.'
    }
    $scriptFile = Join-Path $PSScriptRoot 'download-cloud-rom.py'
    & $python $scriptFile $ip $Login $RemoteFile $OutputFile --key $KeyFile --known-hosts $KnownHosts --jobs $Jobs --interface $InterfaceAlias
    if ($LASTEXITCODE -ne 0) { throw "Download failed ($LASTEXITCODE)" }
}
finally {
    if ($null -ne $created) {
        $created | Remove-NetRoute -Confirm:$false
    }
}
