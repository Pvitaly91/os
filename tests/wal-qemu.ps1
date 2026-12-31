param([Parameter(Mandatory)][string]$SystemBuild,[Parameter(Mandatory)][string]$TextSeedC,[Parameter(Mandatory)][string]$Output,
      [ValidateRange(1,8)][int]$Cores=4,[ValidateRange(8,512)][int]$RamMiB=64,[switch]$Ide,[switch]$RequireExplicit,[switch]$TransactionScheduler,[switch]$RequireContention,[switch]$MutationPublication,[switch]$RequireBlockIo,[switch]$RequireParallelBlockIo)
$ErrorActionPreference='Stop'
$root=Split-Path -Parent $PSScriptRoot
$build=(Resolve-Path -LiteralPath $SystemBuild).Path
$sourceC=(Resolve-Path -LiteralPath $TextSeedC).Path
$sourceD=Join-Path $build 'disks\D.img'
# Confirm that this is an explicitly provisioned WAL image.
$f=[IO.File]::OpenRead($sourceD)
try{
    [void]$f.Seek(-512,[IO.SeekOrigin]::End);$b=New-Object byte[] 8
    if($f.Read($b,0,8) -ne 8){throw 'D image has no WAL footer'}
    $format=[Text.Encoding]::ASCII.GetString($b)
    if($format -notin @('OSWAL01F','OSWAL02F','OSWAL03F')){throw 'D image has no WAL footer'}
    $tailSectors=if($format -eq 'OSWAL03F'){4229}elseif($format -eq 'OSWAL02F'){1058}else{10}
}finally{$f.Dispose()}
if(Test-Path -LiteralPath $Output){throw 'Choose an unused test output'}
$dir=(New-Item -ItemType Directory -Path $Output).FullName
Copy-Item -LiteralPath $sourceC -Destination "$dir\C.img"
Copy-Item -LiteralPath $sourceD -Destination "$dir\D.img"
$qemu="$root\.tools\qemu\qemu-system-i386.exe"
$info=[Diagnostics.ProcessStartInfo]::new()
$info.FileName=$qemu;$info.WorkingDirectory=$dir
$info.UseShellExecute=$false;$info.CreateNoWindow=$true
$info.RedirectStandardInput=$true;$info.RedirectStandardOutput=$true;$info.RedirectStandardError=$true
$controller=if($Ide){'IDE'}else{'AHCI'}
$disks=if($Ide){'-drive file=C.img,format=raw,if=ide,index=0 -drive file=D.img,format=raw,if=ide,index=1'}else{'-device ich9-ahci,id=sata -drive file=C.img,format=raw,if=none,id=os-c -device ide-hd,drive=os-c,bus=sata.0 -drive file=D.img,format=raw,if=none,id=os-d -device ide-hd,drive=os-d,bus=sata.1'}
$info.Arguments="-machine pc,accel=tcg -cpu qemu32 -smp $Cores -m ${RamMiB}M -nic none -vga std -rtc base=localtime -no-reboot -boot order=c $disks -serial file:wal.log -display none -qmp stdio"
$p=[Diagnostics.Process]::Start($info)
$stderr=$p.StandardError.ReadToEndAsync();$offset=0
function Qmp([string]$command,[hashtable]$argsMap=@{}){
    $json=@{execute=$command;arguments=$argsMap}|ConvertTo-Json -Compress -Depth 8
    $p.StandardInput.WriteLine($json);$p.StandardInput.Flush()
    do{
        $task=$p.StandardOutput.ReadLineAsync()
        if(!$task.Wait(6000) -or !$task.Result){throw "QMP timeout: $command"}
        $r=$task.Result|ConvertFrom-Json
        if($r.error){throw "QMP error $command"}
    }until($r.PSObject.Properties.Name -contains 'return')
}
function WaitLine([string]$event,[int]$seconds=15){
    $end=[DateTime]::UtcNow.AddSeconds($seconds)
    do{
        if(Test-Path -LiteralPath "$dir\wal.log"){
            $stream=[IO.File]::Open("$dir\wal.log",'Open','Read','ReadWrite')
            try{$reader=[IO.StreamReader]::new($stream);$txt=$reader.ReadToEnd()}finally{$stream.Dispose()}
            if($txt -match 'PANIC|FS TX SCHEDULER ERROR|FS CACHE CHECK ERROR|RECYCLE FIXTURE ERROR|HISTORY FIXTURE ERROR'){throw "Guest failure while waiting: $event"}
            $i=$txt.IndexOf($event,$script:offset,[StringComparison]::Ordinal)
            if($i -ge 0){$script:offset=$i+$event.Length;Write-Host "PASS $event";return}
        }
        Start-Sleep -Milliseconds 40
    }while([DateTime]::UtcNow -lt $end -and !$p.HasExited)
    throw "Missing serial event: $event"
}
function Key([string]$key,[string]$event,[int]$seconds=15){
    Qmp 'send-key' @{keys=@(@{type='qcode';data=$key});'hold-time'=40}
    Start-Sleep -Milliseconds 100
    WaitLine $event $seconds
}
try{
    $g=$p.StandardOutput.ReadLineAsync();if(!$g.Wait(6000) -or !$g.Result){throw 'QMP greeting missing'}
    Qmp 'qmp_capabilities'
    WaitLine 'MOUNT D exFAT';WaitLine 'DESKTOP READY'
    Key 'f4' 'TOOLS READY';Key 'end' 'TOOL SELECT IPC.APP';Key 'up' 'TOOL SELECT SYSCALL.APP'
    Key 'ret' 'SYSCALL TEXT READY';Key 'e' 'FS CACHE CHECK PASS' 120
    if($TransactionScheduler){Key 'i' 'FS TX SCHEDULER PASS' 240}
    if($MutationPublication){
        Key 'g' 'RECYCLE FIXTURE PASS' 180
        Key 'h' 'HISTORY FIXTURE PASS' 180
    }
    Start-Sleep -Milliseconds 500
    Key 'esc' 'DESKTOP READY';Key 'f10' 'HALT clean' 30
    if(!$p.WaitForExit(10000) -or $p.ExitCode){throw 'QEMU did not stop cleanly'}
    $seen=Get-Content -LiteralPath "$dir\wal.log" -Raw
    if($seen -notmatch 'MEM EXIT blocks=0' -or $seen -notmatch 'WRITEBACK EXIT queued=\d+ flushes=\d+ failed=0 active=0' -or $seen -match 'PANIC|FS CACHE CHECK ERROR'){throw 'Lifetime checks failed'}
    if($RequireBlockIo -or $RequireParallelBlockIo){
        $io=[regex]::Match($seen,'BLOCK IO EXIT submitted=(\d+) completed=(\d+) failed=(\d+) cancelled=(\d+) queued=0 active=0 peakQueued=[1-9]\d* peakActive=([1-9]\d*) dispatched=(\d+) reads=[1-9]\d* writes=[1-9]\d* flushes=[1-9]\d* waits=\d+')
        if(!$io.Success -or [long]$io.Groups[1].Value -ne ([long]$io.Groups[2].Value+[long]$io.Groups[4].Value) -or [long]$io.Groups[3].Value -ne 0){throw 'Block I/O lifecycle/flush checks failed'}
        if($Cores -eq 1 -and [long]$io.Groups[6].Value -ne 0){throw 'Unexpected AP block dispatch on UP'}
        if($RequireParallelBlockIo -and ([long]$io.Groups[5].Value -lt 2 -or [long]$io.Groups[6].Value -eq 0)){throw 'No observed parallel block requests and AP dispatch'}
    }
    # These are disposable copies, not the release images. A nonzero redo
    # payload and cleared commit sector prove actual WAL use, not just mounting.
    $f=[IO.File]::OpenRead("$dir\D.img")
    try{
        [void]$f.Seek(-512*$tailSectors,[IO.SeekOrigin]::End);$tail=New-Object byte[] (512*($tailSectors-1))
        if($f.Read($tail,0,$tail.Length) -ne $tail.Length){throw 'Short WAL readback'}
        if(($tail[0..511]|Where-Object {$_ -ne 0}) -or !($tail[512..4607]|Where-Object {$_ -ne 0})){throw 'WAL was not committed and cleared'}
        if($format -eq 'OSWAL03F'){
            foreach($bank in 0..3){$first=$bank*1057*512;if($tail[$first..($first+511)]|Where-Object {$_ -ne 0}){throw 'WAL3 bank was not cleared'}}
            if(!($tail[(33*512)..(37*512-1)]|Where-Object {$_ -ne 0})){throw 'No WAL3 redo payload'}
        }
    }finally{$f.Dispose()}
    if($format -in @('OSWAL02F','OSWAL03F') -and $seen -notmatch 'WAL2 BACKGROUND completed=[1-9]\d* failed=0 active=0'){throw 'No successful background metadata apply'}
    if($format -eq 'OSWAL03F' -and $seen -notmatch 'WAL3 EXIT begun=[1-9]\d* committed=[1-9]\d* aborted=\d+ conflicts=\d+ full=\d+ peak=[1-9]\d* active=0 pending=0'){throw 'WAL3 lifetime checks failed'}
    if($RequireExplicit -and $seen -notmatch 'WAL3 EXIT [^\r\n]* explicit=[1-9]\d*'){throw 'No explicit FatFs transaction published by the guest'}
    if($TransactionScheduler -and ($seen -match 'FS TX SCHEDULER ERROR' -or $seen -notmatch 'FS TX SCHEDULER PASS')){throw 'Transaction scheduler check failed'}
    if($RequireContention -and $seen -notmatch 'WAL3 EXIT [^\r\n]*conflicts=[1-9]\d* full=\d+ peak=[2-9]\d* active=0 pending=0'){throw 'No observed concurrent WAL claims and conflict retry'}
    [IO.File]::WriteAllText("$dir\result.txt","PASS $format exFAT $controller $Cores CPU $RamMiB MiB, durable payload and cleared record")
    Write-Host "PASS $format exFAT $controller $Cores CPU $RamMiB MiB"
}finally{
    if(!$p.HasExited){$p.Kill();$p.WaitForExit()}
    [IO.File]::WriteAllText("$dir\qemu-stderr.txt",$stderr.Result)
    $p.Dispose()
}
