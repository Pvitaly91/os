[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidateSet('Connect','Disconnect','Status')][string]$Action,
    [ValidateRange(1024,65535)][int]$QmpPort=4444
)
$ErrorActionPreference='Stop'
$client=[Net.Sockets.TcpClient]::new()
$reader=$null
$writer=$null
try {
    $pending=$client.ConnectAsync('127.0.0.1',$QmpPort)
    if(!$pending.Wait(3000)){throw "QEMU QMP connection timed out on port $QmpPort"}
    $null=$pending.GetAwaiter().GetResult()
    $stream=$client.GetStream()
    $stream.ReadTimeout=5000
    $stream.WriteTimeout=5000
    $reader=[IO.StreamReader]::new($stream,[Text.Encoding]::UTF8,$false,1024,$true)
    $writer=[IO.StreamWriter]::new($stream,[Text.UTF8Encoding]::new($false),1024,$true)
    $writer.NewLine="`n"
    $writer.AutoFlush=$true
    $greeting=$reader.ReadLine() | ConvertFrom-Json
    if(!$greeting.QMP){throw 'The local endpoint is not a QEMU QMP server'}
    function Invoke-UsbQmp([string]$Command,[hashtable]$Arguments=@{}){
        $id=[Guid]::NewGuid().ToString('N')
        $writer.WriteLine((@{execute=$Command;arguments=$Arguments;id=$id}|ConvertTo-Json -Compress -Depth 8))
        $deadline=[DateTime]::UtcNow.AddSeconds(10)
        do {
            $line=$reader.ReadLine()
            if($null -eq $line){throw 'QEMU closed the QMP connection'}
            $reply=$line|ConvertFrom-Json
            if($reply.id -eq $id){
                if($reply.error){throw "$Command failed: $($reply.error.desc)"}
                return $reply.return
            }
        } while([DateTime]::UtcNow -lt $deadline)
        throw "$Command timed out"
    }
    $null=Invoke-UsbQmp 'qmp_capabilities'
    function Get-UsbConnected {
        $devices=@(Invoke-UsbQmp 'qom-list' @{path='/machine/peripheral'})
        if('storagehost' -notin $devices.name){throw 'This QEMU instance has no managed USB controller. Start vm.ps1 with -UsbStorage or -UsbIso.'}
        return ('usb-storage' -in $devices.name)
    }
    $connected=Get-UsbConnected
    if($Action -eq 'Connect' -and !$connected){
        $null=Invoke-UsbQmp 'device_add' @{driver='usb-storage';id='usb-storage';drive='usb-disk';bus='storagehost.0';port='1'}
    } elseif($Action -eq 'Disconnect' -and $connected){
        $null=Invoke-UsbQmp 'device_del' @{id='usb-storage'}
    }
    if($Action -ne 'Status'){
        # device_del is asynchronous; don't report completion until QOM agrees.
        $expected=$Action -eq 'Connect'
        $deadline=[DateTime]::UtcNow.AddSeconds(10)
        do {
            $connected=Get-UsbConnected
            if($connected -eq $expected){break}
            Start-Sleep -Milliseconds 150
        } while([DateTime]::UtcNow -lt $deadline)
        if($connected -ne $expected){throw "USB $Action did not complete"}
    }
    if($connected){Write-Host 'USB storage: connected to QEMU'}else{Write-Host 'USB storage: disconnected from QEMU'}
} finally {
    if($writer){$writer.Dispose()}
    if($reader){$reader.Dispose()}
    $client.Dispose()
}
