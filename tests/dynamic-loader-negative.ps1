# Corruption and E820 bounds regression for both BIOS loaders.
# All changes are made to disposable copies of the installed images.
param([Parameter(Mandatory=$true)][string]$Build)
$ErrorActionPreference='Stop'
$root=Split-Path -Parent $PSScriptRoot
. "$root/tools/system.ps1"
$build=(Resolve-Path -LiteralPath $Build).ProviderPath
if([IO.File]::ReadAllText("$build/modules.ok") -cnotin @('OS-MODULES-v36-dynamic1','OS-MODULES-v37-pnp1','OS-MODULES-v38-resources1')){throw 'Dynamic loader build required'}
Assert-Images "$build/disks"
$run=(New-Item -ItemType Directory (Join-Path $build "boot-rejection-$([Guid]::NewGuid().ToString('N').Substring(0,12))")).FullName
$qemu="$root/.tools/qemu/qemu-system-i386.exe"
if(!(Test-Path -LiteralPath $qemu)){$qemu=(Get-Command qemu-system-i386.exe -ErrorAction SilentlyContinue).Source}
if(!$qemu){$qemu="$env:ProgramFiles/qemu/qemu-system-i386.exe"}

function Read-At([IO.Stream]$s,[long]$offset,[int]$length){
    $s.Position=$offset;$bytes=[byte[]]::new($length);$n=0
    while($n -lt $length){$x=$s.Read($bytes,$n,$length-$n);if(!$x){throw 'Short image read'};$n+=$x}
    return ,$bytes
}
function Find-ShortEntry([IO.Stream]$s,[long]$first,[string]$name,[long]$data,[long]$fat){
    $cl=$first
    for($n=0;$n -lt 128;++$n){
        if($cl -lt 2 -or $cl -ge 0x0ffffff8){break}
        $offset=$data+($cl-2)*512
        $block=Read-At $s $offset 512
        for($i=0;$i -lt 512;$i+=32){
            if($block[$i] -eq 0){throw "Missing $name"}
            if([Text.Encoding]::ASCII.GetString($block,$i,11) -ceq $name){
                $hi=[BitConverter]::ToUInt16($block,$i+20)
                $lo=[BitConverter]::ToUInt16($block,$i+26)
                return @{Cluster=([long]$hi*65536+$lo);Offset=$offset+$i}
            }
        }
        $cl=[BitConverter]::ToUInt32((Read-At $s ($fat+$cl*4) 4),0) -band 0x0fffffff
    }
    throw "Missing $name"
}
function Get-FailureIp([byte[]]$bytes,[int]$base){
    $sites=@()
    for($i=$base;$i -lt $base+510;++$i){
        # CLI; HLT; JMP -3: QEMU reports IP just after HLT.
        if($bytes[$i] -eq 0xfa -and $bytes[$i+1] -eq 0xf4 -and $bytes[$i+2] -eq 0xeb -and $bytes[$i+3] -eq 0xfd){$sites+=0x7c00+$i-$base+2}
    }
    if($sites.Count -ne 1){throw 'Ambiguous boot rejection halt loop'}
    return $sites[0]
}
function Read-Qmp([Diagnostics.Process]$proc){
    $task=$proc.StandardOutput.ReadLineAsync()
    if(!$task.Wait(5000) -or !$task.Result){throw 'QMP response timeout'}
    return ($task.Result|ConvertFrom-Json)
}
function Qmp([Diagnostics.Process]$proc,[string]$command,$arguments=@{}){
    $proc.StandardInput.WriteLine((@{execute=$command;arguments=$arguments}|ConvertTo-Json -Compress))
    $proc.StandardInput.Flush()
    do{$reply=Read-Qmp $proc}while($reply.PSObject.Properties['event'])
    if($reply.PSObject.Properties['error']){throw ($reply|ConvertTo-Json -Compress)}
    return $reply.return
}
function Assert-Rejected([string]$name,[string]$image,[bool]$iso,[int]$haltIp){
    $info=[Diagnostics.ProcessStartInfo]::new()
    $info.FileName=$qemu;$info.WorkingDirectory=$run
    $info.UseShellExecute=$false;$info.CreateNoWindow=$true
    $info.RedirectStandardInput=$true;$info.RedirectStandardOutput=$true;$info.RedirectStandardError=$true
    $drive=if($iso){"-boot order=d -drive file=$image,format=raw,media=cdrom,if=ide,index=2,readonly=on"}else{"-boot order=c -drive file=$image,format=raw,if=ide,index=0"}
    # The fixture uses a 4 MiB guest; an 8 MiB image must fail range validation.
    $info.Arguments="-machine pc,accel=tcg -cpu pentium2 -smp 1 -m 4M -nic none -vga std -no-reboot -display none -snapshot -serial file:$name.log -qmp stdio $drive"
    $proc=[Diagnostics.Process]::Start($info)
    $stderr=$proc.StandardError.ReadToEndAsync()
    try{
        $null=Read-Qmp $proc
        $null=Qmp $proc 'qmp_capabilities'
        $timer=[Diagnostics.Stopwatch]::StartNew();$rejected=$false
        do{
            Start-Sleep -Milliseconds 100
            $reg=Qmp $proc 'human-monitor-command' @{'command-line'='info registers'}
            if($reg -match '\bHLT=1\b'){
                $ip=[regex]::Match($reg,'\bEIP=([0-9a-f]+)')
                $cs=[regex]::Match($reg,'(?m)^CS\s*=\s*[0-9a-f]+\s+([0-9a-f]+)')
                $flags=[regex]::Match($reg,'\bEFL=([0-9a-f]+)')
                $cr=[regex]::Match($reg,'\bCR0=([0-9a-f]+)')
                if($ip.Success -and $cs.Success -and $flags.Success -and $cr.Success -and
                   ([Convert]::ToUInt32($ip.Groups[1].Value,16)+[Convert]::ToUInt32($cs.Groups[1].Value,16)) -eq $haltIp -and
                   !([Convert]::ToUInt32($flags.Groups[1].Value,16) -band 512) -and
                   !([Convert]::ToUInt32($cr.Groups[1].Value,16) -band 1)){$rejected=$true;break}
            }
        }while($timer.Elapsed.TotalSeconds -lt 12)
        $reg|Set-Content -LiteralPath "$run/$name-registers.txt"
        if(!$rejected){throw "Did not stop in boot rejection loop: $name"}
        $serial=Get-Content -Raw -LiteralPath "$run/$name.log"
        if($serial -match 'BOOT x86 BIOS protected mode|KERNEL.BIN loaded'){throw "Invalid image entered kernel: $name"}
        if(!$iso -and $serial -notmatch 'HDD: invalid C:\\OS\\KERNEL.BIN'){throw "Missing HDD rejection: $name"}
        "PASS $name / BIOS rejection halt, IF=0, PE=0, no kernel handoff" | Tee-Object -FilePath "$run/results.txt" -Append
        $null=Qmp $proc 'quit'
        if(!$proc.WaitForExit(5000) -or $proc.ExitCode){throw 'Unexpected QEMU exit'}
    }finally{
        if(!$proc.HasExited){$proc.Kill();$proc.WaitForExit()}
        $stderr.Result|Set-Content -LiteralPath "$run/$name-stderr.txt"
        $proc.Dispose()
    }
}

$boot=[IO.File]::ReadAllBytes("$build/guest/diskboot.bin")
$originalIso=[IO.File]::ReadAllBytes("$build/guest/os.iso")
$catalog=[BitConverter]::ToUInt32($originalIso,17*2048+71)*2048
$isoBoot=[BitConverter]::ToUInt32($originalIso,$catalog+40)*2048
$isoKernel=[BitConverter]::ToUInt32($originalIso,$isoBoot+2036)*2048
$haltHdd=Get-FailureIp $boot 0
$haltIso=Get-FailureIp $originalIso $isoBoot

foreach($kind in 'signature','checksum','entry','range'){
    $name="hdd-$kind";$file="$run/$name.img"
    Copy-Item -LiteralPath "$build/disks/C.img" -Destination $file
    $s=[IO.File]::Open($file,'Open','ReadWrite','None')
    try{
        $bpb=Read-At $s 0 512
        $fat=[long][BitConverter]::ToUInt16($bpb,14)*512
        $data=$fat+[long]$bpb[16]*[BitConverter]::ToUInt32($bpb,36)*512
        $os=Find-ShortEntry $s ([BitConverter]::ToUInt32($bpb,44)) 'OS         ' $data $fat
        $k=Find-ShortEntry $s $os.Cluster 'KERNEL  BIN' $data $fat
        $offset=$data+($k.Cluster-2)*512
        switch($kind){
            'signature' {$s.Position=$offset;$s.WriteByte(0)}
            'checksum' {$s.Position=$offset+12;$x=$s.ReadByte();$s.Position=$offset+12;$s.WriteByte($x -bxor 1)}
            'entry' {$s.Position=$offset+8;$s.Write([BitConverter]::GetBytes([uint32]0x100000),0,4)}
            'range' {$s.Position=$k.Offset+28;$s.Write([BitConverter]::GetBytes([uint32]8MB),0,4)}
        }
    }finally{$s.Dispose()}
    try{Assert-Rejected $name "$name.img" $false $haltHdd}
    finally{Assert-PlainPath $file $false;Remove-Item -LiteralPath $file -Force}
}
foreach($kind in 'signature','checksum','entry','range'){
    $name="iso-$kind";$file="$run/$name.iso";$bytes=[byte[]]$originalIso.Clone()
    switch($kind){
        'signature' {$bytes[$isoKernel]=0}
        'checksum' {$bytes[$isoKernel+12]=$bytes[$isoKernel+12] -bxor 1}
        'entry' {[Array]::Copy([BitConverter]::GetBytes([uint32]0x100000),0,$bytes,$isoKernel+8,4)}
        'range' {[Array]::Copy([BitConverter]::GetBytes([uint32]8MB),0,$bytes,$isoBoot+2032,4)}
    }
    [IO.File]::WriteAllBytes($file,$bytes)
    Assert-Rejected $name "$name.iso" $true $haltIso
}
"PASS 8 malformed-boot fixtures / $run"
