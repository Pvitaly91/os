# Independent, read-only verifier for the exFAT USB acceptance fixture.
param([Parameter(Mandatory=$true)][string]$Image,[string]$Name="HELLO.TXT",[string]$Reference)
$ErrorActionPreference='Stop'
$f=[IO.File]::Open($Image,'Open','Read','Read')
function Read-At([long]$offset,[int]$n){
    $b=New-Object byte[] $n
    [void]$f.Seek($offset,[IO.SeekOrigin]::Begin)
    if($f.Read($b,0,$n) -ne $n){throw 'Short image read'}
    return ,$b
}
try{
    $boot=Read-At 0 512
    if([Text.Encoding]::ASCII.GetString($boot,3,8) -ne 'EXFAT   ' -or $boot[108] -ne 9){throw 'Expected exFAT fixture'}
    $fat=[long][BitConverter]::ToUInt32($boot,80)*512
    $heap=[long][BitConverter]::ToUInt32($boot,88)*512
    $bytes=512 -shl $boot[109]
    $cluster=[BitConverter]::ToUInt32($boot,96)
    $entries=Read-At ($heap+([long]$cluster-2)*$bytes) $bytes
    $expected=[Text.Encoding]::ASCII.GetBytes("Hello from OS!`r`nThis file lives on C: (FAT32).`r`nTry F5 to copy it to D: (exFAT).`r`n")
    if($Reference){$expected=[IO.File]::ReadAllBytes($Reference)}
    for($i=0;$i+96 -le $entries.Length -and $entries[$i];$i+=32){
        if($entries[$i] -ne 0x85 -or $entries[$i+32] -ne 0xc0 -or $entries[$i+64] -ne 0xc1){continue}
        $actualName=[Text.Encoding]::Unicode.GetString($entries,$i+66,[int]$entries[$i+35]*2)
        if($actualName -ine $Name){continue}
        $length=[BitConverter]::ToUInt64($entries,$i+56)
        if($length -ne $expected.Length){throw 'Wrong copied file size'}
        $first=[BitConverter]::ToUInt32($entries,$i+52)
        $actual=New-Object byte[] $expected.Length
        $pos=0;$contiguous=($entries[$i+33] -band 2) -ne 0
        while($pos -lt $expected.Length){
            if($first -lt 2){throw 'Invalid cluster chain'}
            $n=[Math]::Min($bytes,$expected.Length-$pos)
            $chunk=Read-At ($heap+([long]$first-2)*$bytes) $n
            [Array]::Copy($chunk,0,$actual,$pos,$n);$pos+=$n
            if($pos -lt $expected.Length){
                if($contiguous){++$first}else{$first=[BitConverter]::ToUInt32((Read-At ($fat+[long]$first*4) 4),0)}
            }
        }
        if([Convert]::ToBase64String($actual) -cne [Convert]::ToBase64String($expected)){throw 'Copied bytes differ'}
        Write-Host "PASS independent USB exFAT image: $($expected.Length) bytes matched"
        return
    }
    throw "$Name missing in USB image"
}finally{$f.Dispose()}
