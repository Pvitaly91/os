# Invoked by tools/vm.ps1 -Test in its private disks folder.
$ErrorActionPreference = 'Stop'
$serialEncoding = [Text.UTF8Encoding]::new($false)
function Record-Result([string]$message) {
    Write-Host $message
    [IO.File]::AppendAllText("$directory\acceptance.log", $message + [Environment]::NewLine, $serialEncoding)
}
function Read-Serial {
    $file = Join-Path $directory $log
    if (!(Test-Path -LiteralPath $file)) { return '' }
    $stream = [IO.File]::Open($file,'Open','Read','ReadWrite')
    try {
        $reader = [IO.StreamReader]::new($stream,$serialEncoding)
        return $reader.ReadToEnd()
    } finally { $stream.Dispose() }
}
function Wait-Serial([string]$needle, [int]$seconds=8, [switch]$Prefix) {
    $timer = [Diagnostics.Stopwatch]::StartNew()
    do {
        $text = Read-Serial
        # Existing filesystem scenarios address names case-insensitively.
        # Exact spelling is separately checked in the production case test.
        $flags=if($needle -match '^(OPEN |LOAD |SELECT |INFO |VIEW |EDIT |SAVED |COPY |CLIPBOARD |CONFIRM |INSPECT |MKDIR |REMOVE |REMOVED |SHORTCUT CREATED |EXEC BLOCKED |ITEM SELECT |ITEM OPEN |DESKTOP ITEM )'){'(?im)'}else{'(?m)'}
        $suffix=if($Prefix){'[^\r\n]*\r?\n'}else{'\r?\n'}
        $match=[regex]::new($flags+'^'+[regex]::Escape($needle)+$suffix).Match($text,$script:offset)
        if ($match.Success) {
            $script:offset = $match.Index+$match.Length
            $qmpLog.Add("$($clock.ElapsedMilliseconds) COM1 $needle")
            return
        }
        if ($proc.HasExited) { break }
        Start-Sleep -Milliseconds 40
    } while ($timer.Elapsed.TotalSeconds -lt $seconds)
    throw "Missing COM1 event '$needle'. Got: $text"
}
function Read-Qmp {
    $line = $proc.StandardOutput.ReadLineAsync()
    if (!$line.Wait(6000) -or !$line.Result) { throw 'QMP response missing' }
    $qmpLog.Add("$($clock.ElapsedMilliseconds) < $($line.Result)")
    return ($line.Result | ConvertFrom-Json)
}
function Invoke-Qmp([string]$command, [hashtable]$params=@{}, [switch]$passThru) {
    $json = @{execute=$command; arguments=$params} | ConvertTo-Json -Depth 8 -Compress
    $qmpLog.Add("$($clock.ElapsedMilliseconds) > $json")
    $proc.StandardInput.WriteLine($json)
    do { $r = Read-Qmp } while ($r.event)
    if ($r.error) { throw "QMP $command failed: $($r.error.desc)" }
    if ($passThru) { return $r.return }
}
function Check-Halt([bool]$enabled) {
    for ($i=0;$i -lt 25;++$i) {
        $registers=Invoke-Qmp 'human-monitor-command' @{'command-line'='info registers'} -passThru
        if ($registers -match '\bHLT=1\b' -and $registers -match '\bEFL=([a-f0-9]+)') {
            $interruptFlag=([Convert]::ToUInt32($Matches[1],16) -band 512) -ne 0
            if ($interruptFlag -eq $enabled) { return }
        }
        Start-Sleep -Milliseconds 30
    }
    throw "Expected HLT with IF=$enabled. Last CPU state $registers"
}
function Send-Keys([string]$keys, [string]$expected='') {
    foreach ($key in ($keys -split ' ')) {
        Invoke-Qmp 'send-key' @{keys=@(@{type='qcode';data=$key});'hold-time'=$(if($hidProfile){180}else{40})}
        Start-Sleep -Milliseconds $(if($hidProfile){300}else{95})
    }
    if ($expected) { Wait-Serial $expected }
}
function Screenshot([string]$name) {
    Invoke-Qmp 'screendump' @{filename="$name.png";format='png'}
    if ((Get-Item "$name.png").Length -lt 1000) { throw 'Empty screenshot' }
}
function Check-Desktop([string]$name,[int]$width,[int]$height) {
    Screenshot $name
    $b=[IO.File]::ReadAllBytes("$directory\$name.png")
    $w=256*[int]$b[18]+$b[19]
    $h=256*[int]$b[22]+$b[23]
    # QEMU can double the 320x200 scanlines / columns in its VGA console.
    $scaled=($width -eq 320 -and $w -in 320,640 -and $h -in 200,400)
    if ($b[16] -or $b[17] -or $b[20] -or $b[21] -or
        (!$scaled -and ($w -ne $width -or $h -ne $height))) {
        throw "Unexpected $name size $w x $h"
    }
    Record-Result "VGA $name $w x $h"
}
function Move-Pointer([int]$dx,[int]$dy) {
    Invoke-Qmp 'input-send-event' @{ events=@(
        @{ type='rel'; data=@{axis='x';value=$dx} }
        @{ type='rel'; data=@{axis='y';value=$dy} }
    ) }
}
function Click-Left {
    foreach ($down in $true,$false) {
        Invoke-Qmp 'input-send-event' @{events=@(@{type='btn';data=@{button='left';down=$down}})}
    }
}
function Double-Click-Left {
    Click-Left
    Start-Sleep -Milliseconds 75
    Click-Left
}
function Drag-Window([int]$dx,[int]$dy,[string]$event) {
    Invoke-Qmp 'input-send-event' @{events=@(@{type='btn';data=@{button='left';down=$true}})}
    Start-Sleep -Milliseconds 70
    Move-Pointer $dx $dy
    if ($event) { Wait-Serial $event }
    Invoke-Qmp 'input-send-event' @{events=@(@{type='btn';data=@{button='left';down=$false}})}
    Start-Sleep -Milliseconds 90
}
function Check-Bytes([string]$mode,[bool]$exported=$false) {
    $result = & "$build\x64\tests\Release\fs_checks.exe" $mode
    if ($LASTEXITCODE) { throw "FatFs verification failed: $mode" }
    Record-Result ($result -join [Environment]::NewLine)
    $result = & "$build\x64\tests\Release\exfat_check.exe" vm
    if ($LASTEXITCODE) { throw 'Raw exFAT check failed' }
    Record-Result ($result -join [Environment]::NewLine)
    $systemMode=if ($exported) { 'system-export' } else { 'system' }
    $result = & "$build\x64\tests\Release\fs_checks.exe" $systemMode $guest
    if ($LASTEXITCODE) { throw "FatFs verification failed: $systemMode" }
    Record-Result ($result -join [Environment]::NewLine)
    & "$root\tools\verify-system.ps1" -Directory $directory -Guest $guest |
        ForEach-Object { Record-Result $_ }
    Record-Result "C.img after exit SHA256 $((Get-FileHash -LiteralPath 'C.img').Hash)"
}
function Check-Memory([string]$name,[string]$seen,[int]$ramMiB) {
    $pool=[regex]::Match($seen,'(?m)^MEM E820 entries=(\d+) managedKiB=(\d+) largestKiB=(\d+)\r?$')
    $end=[regex]::Match($seen,'(?m)^MEM EXIT blocks=0 freeKiB=(\d+) peakKiB=(\d+)\r?$')
    # Only the explicit Stage 2 fault-injection fixtures intentionally leave a
    # user allocation behind. Assert exact object counts; all other guests
    # still reject any unexpected process-exit reclamation.
    $reclaims=@([regex]::Matches($seen,'(?m)^MEM RECLAIM ([A-Z0-9.]+)\r?$') | ForEach-Object {$_.Groups[1].Value})
    $expected=if($name -eq 'reg-dialog-init'){'DIALOG.APP'}elseif($name -eq 'reg-editor-init'){'EDITOR.APP'}else{$null}
    $unexpected=if($expected){$reclaims.Count -ne 3 -or @($reclaims | Where-Object {$_ -ne $expected}).Count -ne 0}else{$reclaims.Count -ne 0}
    if (!$pool.Success -or !$end.Success -or $seen -match 'MEM ERROR' -or $unexpected) {
        throw "Missing memory accounting or leaked allocation in $name"
    }
    $total=[int]$pool.Groups[2].Value
    $peak=[int]$end.Groups[2].Value
    $reserved=0
    if($seen -match '(?m)^MEM KERNEL base=1048576 bytes=(\d+)\r?$'){$reserved=[int]$Matches[1]/1024}
    if ($total -gt ($ramMiB-1)*1024-$reserved -or ($total -le ($ramMiB-2)*1024-$reserved -and !$Uefi) -or ($Uefi -and $total -lt ($ramMiB*512)) -or
        $total -ne [int]$end.Groups[1].Value -or $peak -le 0 -or $peak -gt $total) {
        throw "Wrong memory totals in $name with $ramMiB MiB"
    }
    if ($name -eq 'ram-cache' -and $peak -lt 1875) { throw 'Missing RAM backing for window' }
    Record-Result "PASS memory $name / $ramMiB MiB / managed=$total KiB / peak=$peak KiB / all blocks released"
}
function Check-Libraries([string]$name,[string]$seen) {
    $active=@{}; $loaded=@{}; $peak=@{0=0;1=0;2=0;3=0;4=0;5=0;6=0;7=0;8=0;9=0;10=0;11=0;12=0}; $opened=@{}
    foreach($event in ($seen -split '\r?\n')) {
        if($event -match '^LIB MAP pid=(\d+) slot=(\d+) code=(\d+) data=(\d+) ro=(\d+) rw=(\d+) users=(\d+)$') {
            $tid=[long]$Matches[1]; $slot=[int]$Matches[2];$code=[long]$Matches[3];$data=[long]$Matches[4]
            $ro=[long]$Matches[5];$rw=[long]$Matches[6];$users=[int]$Matches[7]
            $key="$slot/$tid"
            if($slot -notin 0,1,2,3,4,5,6,7,8,9,10,11,12 -or $active.ContainsKey($key) -or
               $code -lt 1MB -or ($rw -and $data -lt 1MB) -or $code%4096 -or $data%4096 -or $ro%4096 -or $rw%4096 -or
               !$ro -or (!$rw -and ($slot -lt 5 -or $data)) -or ($rw -and $data -ge $code -and $data -lt $code+$ro)) {throw "Bad library map / $event"}
            if($loaded.ContainsKey($slot)) {
                if($loaded[$slot].code -ne $code -or $loaded[$slot].ro -ne $ro) {throw "Library code is not shared / $event"}
            } else {$loaded[$slot]=@{code=$code;ro=$ro;users=0}}
            foreach($m in $active.Values) {
                if($rw -and $m.rw -and $data -lt $m.data+$m.rw -and $m.data -lt $data+$rw) {throw "Shared writable library data / $event"}
            }
            $loaded[$slot].users++
            if($users -ne $loaded[$slot].users) {throw "Wrong reference count / $event"}
            $peak[$slot]=[Math]::Max($peak[$slot],$users)
            $active[$key]=@{data=$data;rw=$rw};$opened[$key]=1
        } elseif($event -match '^LIB UNMAP pid=(\d+) slot=(\d+) users=(\d+)$') {
            $tid=[long]$Matches[1];$slot=[int]$Matches[2];$users=[int]$Matches[3];$key="$slot/$tid"
            if(!$active.ContainsKey($key) -or !$loaded.ContainsKey($slot)) {throw "Unexpected library unmap / $event"}
            $active.Remove($key);$loaded[$slot].users--
            if($users -ne $loaded[$slot].users) {throw "Wrong unmap reference count / $event"}
        } elseif($event -match '^LIB FREE slot=(\d+)$') {
            $slot=[int]$Matches[1]
            if(!$loaded.ContainsKey($slot) -or $loaded[$slot].users) {throw "Library freed while in use / $event"}
            $loaded.Remove($slot)
        }
    }
    if($active.Count -or $loaded.Count -or $seen -notmatch '(?m)^LIB EXIT images=0 mappings=0\r?$') {throw "Library leak in $name"}
    foreach($m in [regex]::Matches($seen,'(?m)^TASK START id=(\d+) (?:FILES|EDITOR|DESKTOP|SETTINGS|DISPCFG|MOUSE|KEYBOARD|SYSINFO|OTHER|TASKMGR|ASSOC|DEVICES|POWER)\.APP\r?$')) {
        $tid=$m.Groups[1].Value
        if($name -eq 'reg-editor-init' -and $m.Value -match 'EDITOR\.APP' -and
            $seen -match "(?ms)^TASK START id=$tid EDITOR\.APP\r?\n(?:(?!^TASK (?:START|EXIT) ).)*^FIXTURE EDITOR INIT FAILED\r?$"){
            # The test image exits before loading any library; mapping balance
            # above is still enforced for every library that was opened.
            continue
        }
        if(!$opened.ContainsKey("0/$tid") -or !$opened.ContainsKey("1/$tid")){throw "Text client $tid did not dynamically load both libraries"}
    }
    if($name -eq 'windows' -and ($peak[0] -lt 3 -or $peak[1] -lt 3 -or $peak[2] -lt 3 -or $peak[3] -lt 3)){throw 'No simultaneous shared document libraries'}
    if($name -eq 'libraries' -and ($peak[0] -lt 2 -or $peak[1] -lt 2 -or $peak[2] -lt 2 -or $peak[3] -lt 2)){throw 'No shared library probe'}
    if($name -eq 'clipboard-library' -and $peak[4] -lt 2){throw 'No simultaneous Clipboard library users'}
    if($seen -match '(?m)^LOAD C:\\OS\\LIBS\\(?:GDI|GUI|UIFX|CLIPBRD|SYSTEM|(?:FILETYPES\\)?(?:FORMAT|FMTTXT|FMTBMP|FMTPNG|FMTJPEG|FMTSVG))\.LIB\r?$'){throw 'User-only library loaded in Ring 0'}
    foreach($m in [regex]::Matches($seen,'(?m)^TASK START id=(\d+) (?:SHELL|WINDOW)\.APP\r?$')) {
        $tid=$m.Groups[1].Value
        if(!$opened.ContainsKey("2/$tid")){throw "Graphics client $tid did not load GDI"}
        if($m.Value -match "WINDOW" -and !$opened.ContainsKey("3/$tid")){throw "Window client $tid did not load GUI"}
    }
    if($name -in 'windows','libraries') {Record-Result "PASS library sharing $name / max users CONIO=$($peak[0]) TUI=$($peak[1]) GDI=$($peak[2]) GUI=$($peak[3]) / private writable pages / no leaks"}
}
function Check-Tasks([string]$name,[string]$seen) {
    Check-Libraries $name $seen
    if ($seen -notmatch '(?m)^APP MANAGER EXIT records=0 arguments=0\r?$' -or
        $seen -notmatch '(?m)^SYNC EXIT objects=0 waiters=0 held=0\r?$' -or
        $seen -notmatch '(?m)^SHM EXIT objects=0 mappings=0 pages=0\r?$' -or
        $seen -notmatch '(?m)^VMM READY cr3=([1-9]\d*) ramTables=([1-9]\d*) WP=1\r?$' -or
        $seen -notmatch '(?m)^VMM PROBE PASS address spaces, guard, null, readonly, unmap\r?$' -or
        $seen -notmatch '(?m)^VMM EXIT live=0\r?$') { throw "VMM startup, protection or teardown failed in $name" }
    $dirs=@{}
    $mapped=@{}
    foreach ($event in ($seen -split '\r?\n')) {
        if ($event -match '^VMM MAP id=(\d+) cr3=(\d+) imageVA=(\d+) stackVA=(\d+)$') {
            $tid=[long]$Matches[1]; $dir=[long]$Matches[2]
            if ($dirs.ContainsKey($tid) -or $mapped.ContainsKey($tid) -or $dirs.ContainsValue($dir) -or
                $dir -lt 1MB -or $dir%4096 -or [long]$Matches[3] -ne 3221225472 -or
                [long]$Matches[4] -ne $(if($hasFileClipboardUI){3221327872}else{3221295104})) { throw "Invalid or shared page directory / $event" }
            $dirs[$tid]=$dir; $mapped[$tid]=$dir
        } elseif ($event -match '^VMM FREE id=(\d+) cr3=(\d+)$') {
            $tid=[long]$Matches[1]; $dir=[long]$Matches[2]
            if (!$dirs.ContainsKey($tid) -or $dirs[$tid] -ne $dir) { throw "Unexpected directory release / $event" }
            $dirs.Remove($tid)
        }
    }
    if ($dirs.Count) { throw "Leaked page directories in $name" }
    $windowIds=@{}
    foreach($m in [regex]::Matches($seen,'(?m)^WINDOW TASK pid=(\d+) launcher=(\d+)\r?$')) {
        $id=[long]$m.Groups[1].Value; $launcher=[long]$m.Groups[2].Value
        if($windowIds.ContainsKey($id) -or $id -le $launcher) { throw 'Invalid independent window PID' }
        $windowIds[$id]=$launcher
    }
    if([regex]::Matches($seen,'(?m)^WM OPEN\r?$').Count -ne [regex]::Matches($seen,'(?m)^WM CLOSE\r?$').Count){throw 'Window registry leak'}
    $modalIds=@{}
    foreach($m in [regex]::Matches($seen,'(?m)^MODAL OPEN owner=(\d+) child=(\d+)\r?$')) {
        $child=[long]$m.Groups[2].Value; $owner=[long]$m.Groups[1].Value
        if($modalIds.ContainsKey($child) -or $child -le $owner){throw 'Invalid modal task link'}
        if($seen -notmatch "(?m)^USER CALL id=$child cpl=3\r?$"){throw 'Modal dialog did not enter Ring 3'}
        $modalIds[$child]=$owner
    }
    $appLaunchers=@{}
    foreach($m in [regex]::Matches($seen,'(?m)^APP LAUNCH pid=(\d+) launcher=(\d+) bytes=\d+ flags=\d+ \S+\r?$')){
        $appLaunchers[[long]$m.Groups[1].Value]=[long]$m.Groups[2].Value
    }
    $chain=[Collections.Generic.List[object]]::new()
    $live=@{}
    $last=0
    $pending=$null
    $resumes=0
    $editors=0
    $unwinds=0
    foreach ($event in ($seen -split '\r?\n')) {
        $top=if ($chain.Count) { $chain[$chain.Count-1] } else { $null }
        if ($event -match '^TASK CREATE id=(\d+) parent=(\d+) stack=(\d+) bytes=(\d+) (\S+)$') {
            $tid=[long]$Matches[1]
            $parent=[long]$Matches[2]
            $base=[long]$Matches[3]
            $bytes=[long]$Matches[4]
            $program=$Matches[5]
            $win=$windowIds.ContainsKey($tid)
            if($win -and ($program -notin 'EDITOR.APP','FILES.APP','SETTINGS.APP','SYSCALL.APP','DISPCFG.APP','MOUSE.APP','KEYBOARD.APP','SYSINFO.APP','OTHER.APP','TASKMGR.APP','ASSOC.APP','DEVICES.APP','POWER.APP','APPMGR.APP' -or
                ($windowIds[$tid] -ne 0 -and (!$live.ContainsKey($windowIds[$tid]) -or
                $live[$windowIds[$tid]].State -ne 'running')))) {throw 'Invalid window launcher'}
            $modal=$modalIds.ContainsKey($tid)
            if($modal -ne ($program -eq 'DIALOG.APP') -or ($modal -and (!$live.ContainsKey($modalIds[$tid]) -or $live[$modalIds[$tid]].State -ne 'running'))){throw 'Invalid modal owner'}
            $panel=$program -in 'TASKBAR.APP','DISPLAY.APP','WINMGR.APP'
            $bg=$panel -or $win -or $modal -or $program -in 'WORKER.APP','CPU.APP','PROBE.APP','IPC.APP','FILEINFO.APP','WINDOW.APP','USER.APP','CLIPBRD.APP','FILEOPS.APP','PREVIEW.APP','TRANSFER.APP','RECYCLE.APP','SEARCH.APP','APPMGR.APP'
            # Independent retained Files windows may outlive the foreground
            # shell/launcher and lazily start the clipboard service.
            $menuParent=if($appLaunchers.ContainsKey($tid)){$live[$appLaunchers[$tid]]}else{$null}
            $menuCaller=$program -in 'USER.APP','SEARCH.APP','APPMGR.APP' -and $menuParent -and $menuParent.State -eq 'running' -and ($menuParent.Program -eq 'APPMGR.APP' -or ($menuParent.Program -eq 'FILES.APP' -and $windowIds.ContainsKey($menuParent.Id)))
            $managedCaller=$program -in 'CLIPBRD.APP','FILEOPS.APP','PREVIEW.APP' -and @($live.Values | Where-Object {$_.Program -eq 'FILES.APP' -and $_.State -eq 'running' -and $windowIds.ContainsKey($_.Id)}).Count -gt 0
            if ($pending -or $tid -le $last -or ($bg -and ($parent -or (!$panel -and !$win -and !$modal -and !$managedCaller -and !$menuCaller -and (!$top -or $top.State -ne 'running')))) -or
                (!$bg -and ((!$top -and $parent) -or
                ($top -and ($parent -ne $top.Id -or $top.State -ne 'waiting'))))) {
                throw "Invalid task or parent in $name / $event"
            }
            if (!$bg -and $top -and $top.Program -eq 'FILES.APP' -and $program -eq 'EDITOR.APP') { ++$editors }
            $last=$tid
            $pending=@{Id=$tid; Program=$program; State='created'; Regions=@(); Background=$bg}
            $live[$tid]=$pending
            if (!$bg) { $chain.Add($pending) }
            $regionTask=$pending
        } elseif ($event -match '^MEM IMAGE (\S+) base=(\d+) bytes=(\d+)$') {
            if (!$pending -or $pending.State -ne 'created' -or $Matches[1] -ne $pending.Program) {
                throw "Mismatched task image in $name / $event"
            }
            $base=[long]$Matches[2]
            $bytes=[long]$Matches[3]
            $pending.State='ready'
            $regionTask=$pending
            $pending=$null
        } elseif ($event -match '^TASK (\w+) id=(\d+) (\S+)$') {
            $t=$live[[long]$Matches[2]]
            if (!$t -or $Matches[3] -ne $t.Program -or (!$t.Background -and (!$top -or $t.Id -ne $top.Id))) {
                throw "Wrong task in $name / $event"
            }
            switch ($Matches[1]) {
                'START'  { if ($t.State -ne 'ready') { throw "Repeated task entry / $event" }; $t.State='running' }
                'WAIT'   { if ($t.Background -or $t.State -ne 'running') { throw "Invalid wait / $event" }; $t.State='waiting' }
                'RESUME' { if ($t.State -ne 'waiting') { throw "Invalid resume / $event" }; $t.State='running'; ++$resumes }
                'UNWIND' { if ($t.State -ne 'waiting') { throw "Invalid unwind / $event" }; $t.State='running'; ++$unwinds }
                'TERMINATE' { if ($t.State -ne 'running' -or (!$t.Background -and ($chain.Count -ne 1 -or $t.Program -notin 'FILES.APP','EDITOR.APP','SETTINGS.APP','SYSCALL.APP'))) { throw "Invalid forced termination / $event" } }
                'EXIT'   {
                    if ($t.State -ne 'running') { throw "Invalid exit / $event" }
                    if (!$t.Background) { $chain.RemoveAt($chain.Count-1) }
                    $live.Remove($t.Id)
                }
                default  { throw "Unexpected task event / $event" }
            }
            continue
        } else { continue }
        if ($base -lt 1MB -or $base%4096 -or $bytes -le 0) { throw "Bad task range / $event" }
        $end=$base+$bytes
        foreach ($t in $live.Values) {
            foreach ($range in $t.Regions) {
                if ($base -lt $range.End -and $range.Base -lt $end) { throw "Overlapping stacks or images / $event" }
            }
        }
        $regionTask.Regions+=@{Base=$base;End=$end}
    }
    if (!$last -or $mapped.Count -ne $last -or $live.Count -or $chain.Count -or $pending -or $seen -notmatch '(?m)^TASKS EXIT live=0\r?$') {
        throw "Task leak in $name"
    }
    $sched=[regex]::Match($seen,'(?m)^SCHED EXIT dispatches=([1-9]\d*) idle=([1-9]\d*) preemptions=(\d+) deferred=(\d+)\r?$')
    if (!$sched.Success) { throw "Scheduler did not dispatch/idle in $name" }
    $preempt=@{}
    $sum=0
    foreach ($match in [regex]::Matches($seen,'(?m)^PREEMPT TASK id=(\d+) count=(\d+)\r?$')) {
        $id=[long]$match.Groups[1].Value
        $count=[long]$match.Groups[2].Value
        if ($preempt.ContainsKey($id)) { throw "Repeated preemption counter for $id" }
        $preempt[$id]=$count
        $sum+=$count
    }
    if ($preempt.Count -ne $last -or $sum -ne [long]$sched.Groups[3].Value) { throw "Invalid preemption accounting in $name" }
    if ($name -in 'pages','01-forward','ram-reserve' -and (!$editors -or !$resumes)) { throw "Missing Editor handoff in $name" }
    if ($name -eq 'ram-reserve' -and $unwinds -ne 1) { throw "Missing F10 unwind in $name" }
    if ($name -eq 'ram-iso' -and ($unwinds -ne 2 -or
        $seen -notmatch '(?m)^TASK UNWIND id=\d+ SETTINGS\.APP\r?$' -or
        $seen -notmatch '(?m)^TASK UNWIND id=\d+ FILES\.APP\r?$')) {
        throw 'F10 did not unwind both Settings aggregator and Files from Task Manager provider'
    }
    if ($name -eq 'ram-reserve' -and ($editors -ne 5 -or $resumes -ne 4)) { throw "Repeated child test failed" }
    if ($seen -notmatch '(?m)^USER READY GDT TSS INT80 IOPL=0\r?$') { throw 'Missing Ring 3 initialization' }
    $userStarts=[regex]::Matches($seen,'(?m)^TASK START id=(\d+) (?:WORKER|CPU|PROBE|SYSCALL|IPC|FILEINFO|WINDOW|USER|CLIPBRD|FILEOPS|PREVIEW|SEARCH|APPMGR)\.APP\r?$')
    $documentStarts=[regex]::Matches($seen,'(?m)^TASK START id=(\d+) (?:FILES|EDITOR)\.APP\r?$')
    foreach ($start in $documentStarts) {
        $uid=$start.Groups[1].Value
        if ($seen -notmatch "(?m)^USER CALL id=$uid cpl=3\r?$") { throw "Document task $uid did not enter Ring 3" }
    }
    $readyCount=$documentStarts.Count
    if($name -eq 'reg-editor-init'){
        if([regex]::Matches($seen,'(?m)^FIXTURE EDITOR INIT FAILED\r?$').Count -ne 3 -or
            @($documentStarts | Where-Object {$_.Value -match 'EDITOR\.APP'}).Count -ne 3){throw 'Unexpected editor fault fixture count'}
        $readyCount-=3
    }
    if ([regex]::Matches($seen,'(?m)^DOCUMENT USER API READY\r?$').Count -ne $readyCount) {
        throw 'Document syscall validation failed'
    }
    $systemStarts=[regex]::Matches($seen,'(?m)^TASK START id=(\d+) (?:DESKTOP|SHELL|SETTINGS|DISPCFG|MOUSE|KEYBOARD|SYSINFO|OTHER|TASKMGR|ASSOC|DEVICES|POWER)\.APP\r?$')
    foreach ($start in $systemStarts) {
        $uid=$start.Groups[1].Value
        if ($seen -notmatch "(?m)^USER CALL id=$uid cpl=3\r?$") { throw "System task $uid did not enter Ring 3" }
    }
    if ([regex]::Matches($seen,'(?m)^SYSTEM USER API READY\r?$').Count -ne $systemStarts.Count) {
        throw 'System UI syscall validation failed'
    }
    $panelStarts=[regex]::Matches($seen,'(?m)^TASK START id=(\d+) TASKBAR\.APP\r?$')
    $panelEnds=[regex]::Matches($seen,'(?m)^PANEL EXIT pid=(\d+) draw=(\d+) hit=(\d+)\r?$')
    if($name -eq 'panel-fault') {
        if($panelStarts.Count -ne 1 -or $panelEnds.Count -ne 1 -or $panelStarts[0].Groups[1].Value -ne $panelEnds[0].Groups[1].Value -or
           $panelEnds[0].Groups[2].Value -ne '0' -or $panelEnds[0].Groups[3].Value -ne '0' -or
           $seen -notmatch 'FIXTURE PANEL STAGED FAULT' -or $seen -notmatch 'PANEL RPC FALLBACK' -or
           $seen -notmatch 'SYSTEM SURFACE EXIT panel pid=\d+ alloc=1 submit=0 partial=0 pixels=0 legacy=0' -or $seen -notmatch 'GRAPHICS END') {throw 'Panel fault failed to discard staged commit and return to text'}
        Record-Result 'PASS Taskbar staged surface fault / no published commit, text desktop recovered'
    } else {
    if($panelStarts.Count -ne $panelEnds.Count -or
       [regex]::Matches($seen,'(?m)^TASKBAR USER API READY\r?$').Count -ne $panelStarts.Count -or
       [regex]::Matches($seen,'(?m)^TASKBAR IPC VALIDATION PASS\r?$').Count -ne $panelStarts.Count -or
       $seen -match 'PANEL TIMEOUT') { throw "Taskbar service lifecycle failed in $name" }
    $hits=0;$draws=0
    foreach($m in $panelEnds) {
        $uid=$m.Groups[1].Value;$draws+=[int]$m.Groups[2].Value;$hits+=[int]$m.Groups[3].Value
        if($seen -notmatch "(?m)^TASK START id=$uid TASKBAR\.APP\r?$" -or
           $seen -notmatch "(?m)^USER CALL id=$uid cpl=3\r?$" -or [int]$m.Groups[2].Value -lt 1) {
            throw "Taskbar did not enter Ring 3 and render in $name"
        }
    }
    if($name -eq 'pages' -and (!$hits -or $seen -notmatch '(?m)^WM MINIMIZE\r?$' -or $seen -notmatch '(?m)^WM RESTORE\r?$')){
        throw 'Missing idle panel hit or managed taskbar routing'
    }
    if($panelStarts.Count){Record-Result "PASS Taskbar Ring 3 $name / starts=$($panelStarts.Count) draw=$draws hit=$hits / no leaked services"}
    }
    $displayStarts=[regex]::Matches($seen,'(?m)^TASK START id=(\d+) DISPLAY\.APP\r?$')
    $displayEnds=[regex]::Matches($seen,'(?m)^DISPLAY EXIT pid=(\d+) jobs=(\d+) blits=(\d+) rejected=(\d+) code=(\d+)\r?$')
    if($name -eq 'display-timeout') {
        if($displayStarts.Count -ne 1 -or $displayEnds.Count -ne 1 -or $displayStarts[0].Groups[1].Value -ne $displayEnds[0].Groups[1].Value -or
           $displayEnds[0].Groups[2].Value -ne '0' -or $displayEnds[0].Groups[3].Value -ne '0' -or $displayEnds[0].Groups[5].Value -ne '4294967286' -or
           $seen -notmatch 'FIXTURE DISPLAY ACTIVE TIMEOUT' -or [regex]::Matches($seen,'(?m)^DISPLAY TIMEOUT\r?$').Count -ne 1 -or
           $seen -notmatch 'DISPLAY COMPOSE FALLBACK') {throw 'Display timeout failed to resume client'}
        Record-Result 'PASS Display active RPC deadline / timed out once, fallback resumed client'
    } else {
    if($displayStarts.Count -ne $displayEnds.Count -or
       [regex]::Matches($seen,'(?m)^DISPLAY SERVER USER READY\r?$').Count -ne $displayStarts.Count -or
       ($seen -match 'DISPLAY TIMEOUT|DISPLAY COMPOSE FALLBACK' -and $name -ne 'no-display')) {throw "Display server lifecycle failed in $name"}
    $jobs=0;$blits=0;$validations=0
    foreach($m in $displayEnds) {
        $uid=$m.Groups[1].Value;$j=[int]$m.Groups[2].Value;$b=[int]$m.Groups[3].Value
        $jobs+=$j;$blits+=$b
        if($j){++$validations}
        if($seen -notmatch "(?m)^TASK START id=$uid DISPLAY\.APP\r?$" -or
           $seen -notmatch "(?m)^USER CALL id=$uid cpl=3\r?$" -or
           $b -lt $j -or [int]$m.Groups[5].Value -ne 0 -or
           [int]$m.Groups[4].Value -ne $(if($j){2}else{0})){throw "Display server result invalid in $name"}
    }
    if([regex]::Matches($seen,'(?m)^DISPLAY SERVER IPC VALIDATION PASS\r?$').Count -ne $validations){throw 'Display protocol checks missing'}
    if($name -in 'windows','user-windows','pages','ram-cache' -and !$jobs){throw "No composition in Ring 3 / $name"}
    if($name -in 'ram-direct','ram-reserve' -and $displayStarts.Count){throw 'Display server allocated in direct mode'}
    if($displayStarts.Count){Record-Result "PASS Display Server Ring 3 $name / starts=$($displayStarts.Count) jobs=$jobs blits=$blits / validated, no leaks"}
    }
    $wmStarts=[regex]::Matches($seen,'(?m)^TASK START id=(\d+) WINMGR\.APP\r?$')
    $wmEnds=[regex]::Matches($seen,'(?m)^WINMGR EXIT pid=(\d+) place=(\d+) route=(\d+) geometry=(\d+) rejected=(\d+) code=(\d+)\r?$')
    if($name -eq 'wm-fault') {
        if($wmStarts.Count -ne 1 -or $wmEnds.Count -ne 1 -or $wmStarts[0].Groups[1].Value -ne $wmEnds[0].Groups[1].Value -or
           $wmEnds[0].Groups[2].Value -ne '0' -or $wmEnds[0].Groups[5].Value -ne '1' -or $wmEnds[0].Groups[6].Value -ne '6' -or
           $seen -notmatch 'FIXTURE WINMGR INVALID REPLY FAULT' -or $seen -notmatch 'WM POLICY FALLBACK') {throw 'Window Manager fault did not recover'}
        Record-Result 'PASS WINMGR invalid reply rejected / faulted, fallback resumed client'
    } else {
    if($wmStarts.Count -ne $wmEnds.Count -or
       [regex]::Matches($seen,'(?m)^WINDOW MANAGER USER READY\r?$').Count -ne $wmStarts.Count -or
       ($seen -match 'WINMGR TIMEOUT|WM POLICY FALLBACK' -and $name -ne 'no-wm')) {throw "Window Manager lifecycle failed in $name"}
    $places=0;$routes=0;$geometry=0;$wmValidations=0
    foreach($m in $wmEnds){
        $uid=$m.Groups[1].Value;$p=[int]$m.Groups[2].Value;$r=[int]$m.Groups[3].Value;$g=[int]$m.Groups[4].Value
        $places+=$p;$routes+=$r;$geometry+=$g;if($p+$r+$g){++$wmValidations}
        if($seen -notmatch "(?m)^TASK START id=$uid WINMGR\.APP\r?$" -or
           $seen -notmatch "(?m)^USER CALL id=$uid cpl=3\r?$" -or [int]$m.Groups[6].Value -ne 0 -or
           [int]$m.Groups[5].Value -ne $(if($p+$r+$g){2}else{0})){throw "Window Manager result invalid in $name"}
    }
    if([regex]::Matches($seen,'(?m)^WINDOW MANAGER IPC VALIDATION PASS\r?$').Count -ne $wmValidations){throw 'Window Manager protocol checks missing'}
    if($name -in 'windows','user-windows','pages','ram-cache' -and !$places){throw "No Ring 3 window placement in $name"}
    if($name -in 'windows','user-windows','pages' -and (!$routes -or !$geometry)){throw "No Ring 3 routing/geometry in $name"}
    if($name -in 'ram-direct','ram-reserve' -and $wmStarts.Count){throw 'Window Manager allocated in direct mode'}
    if($wmStarts.Count){Record-Result "PASS Window Manager Ring 3 $name / starts=$($wmStarts.Count) place=$places route=$routes geometry=$geometry / validated, no leaks"}
    }
    foreach ($start in $userStarts) {
        $uid=$start.Groups[1].Value
        if ($seen -notmatch "(?m)^USER CALL id=$uid cpl=3\r?$") { throw "Task $uid did not enter Ring 3" }
    }
    if($name -eq 'clipboard'){
        if([regex]::Matches($seen,'(?m)^CLIP SERVICE EXIT\r?$').Count -ne 1 -or
           [regex]::Matches($seen,'(?m)^CLIP WRITER PASS\r?$').Count -ne 3 -or
           [regex]::Matches($seen,'(?m)^CLIP LARGE TRANSFER PASS\r?$').Count -ne 2){
            throw 'Clipboard service teardown or large transfer regression'
        }
        Record-Result 'PASS Clipboard Ring 3 / two owner-exit snapshots, text/GUI transitions, 128 KiB transfers, retained data freed on shutdown'
    }
    if($name -eq 'clipboard-library'){
        if($hasClipboardHistory -and [regex]::Matches($seen,'(?m)^CLIP HISTORY FORMATS PASS\r?$').Count -ne 2){throw 'Clipboard typed data and history regression failed'}
        foreach($marker in 'CLIP LIB CHECK PASS','CLIP LIB NOTIFY PEER PASS','CLIP LIB FIFO ISOLATION PASS','CLIP LIB LATE REPLY PASS','CLIP LIB LARGE TRANSFER PASS'){
            if([regex]::Matches($seen,'(?m)^'+[regex]::Escape($marker)+'\r?$').Count -ne 2){throw "Missing $marker"}
        }
        if([regex]::Matches($seen,'(?m)^CLIP SERVICE READY\r?$').Count -ne 1 -or
           [regex]::Matches($seen,'(?m)^CLIP SERVICE EXIT\r?$').Count -ne 1 -or
           $seen -match 'CLIP LIB .*ERROR'){throw 'Clipboard library service lifecycle failed'}
        Record-Result 'PASS Clipboard.lib / isolated full IPC FIFO, concurrent Ring 3 clients, change notification, stale snapshots, timeout and late reply cleanup'
    }
    if($name -eq 'fileops'){
        foreach($marker in 'FILEOPS CHECK PASS','FILEOPS PARALLEL JOBS PASS','FILEOPS CANCEL PASS','FILEOPS CONFLICT PASS','FILEOPS CLIPBOARD PASTE PASS'){
            if([regex]::Matches($seen,'(?m)^'+[regex]::Escape($marker)+'\r?$').Count -ne 2){throw "Missing $marker"}
        }
        if([regex]::Matches($seen,'(?m)^FILEOPS SERVICE READY\r?$').Count -ne 1 -or [regex]::Matches($seen,'(?m)^FILEOPS SERVICE EXIT\r?$').Count -ne 1 -or $seen -match 'FILEOPS .*ERROR'){throw 'FileOps service lifecycle failed'}
        if($seen -notmatch '(?m)^FILEOPS DETACHED PASS\r?$'){throw 'Detached file job was not preserved'}
        if($hasContextMenu -and [regex]::Matches($seen,'(?m)^CONTEXT FILE CUT PASTE PASS\r?$').Count -ne 2){throw 'Context Menu Cut/Paste file adapter failed'}
        if($hasFileClipboardUI -and [regex]::Matches($seen,'(?m)^FILEOPS MANAGED PASTE PASS\r?$').Count -ne 2){throw 'Managed Paste regression failed'}
        Record-Result 'PASS FileOps / queued copy and move, pause/cancel, conflict policies, clipboard paste, singleton teardown'
    }
    if ($name -eq 'ring3') {
        if ($seen -match 'USER PROBE ERROR|PANIC' -or
            [regex]::Matches($seen,'(?m)^USER PROBE ABI PASS\r?$').Count -ne 4 -or
            [regex]::Matches($seen,'(?m)^USER RECLAIM PROBE\.APP\r?$').Count -ne 1 -or
            [regex]::Matches($seen,'(?m)^USER FAULT id=\d+ vector=\d+ error=\d+ address=\d+\r?$').Count -ne 4) {
            throw 'User privilege or syscall validation failure'
        }
        $expected=@('vector=14 error=5 address=65536','vector=14 error=7 address=3221225472','vector=13 error=0 address=0')
        foreach ($needle in $expected) {
            if (!$seen.Contains($needle)) { throw "Missing expected user fault $needle" }
        }
        if ([regex]::Matches($seen,'(?m)^USER FAULT id=\d+ vector=13 error=0 address=0\r?$').Count -ne 2) {
            throw 'CLI or OUT did not fault'
        }
        if ($userStarts.Count -ne 5 -or $seen -notmatch '(?m)^CPU END id=\d+ step=8\r?$') {
            throw 'Healthy user task did not survive deliberate faults'
        }
        Record-Result 'PASS Ring 3 / CPL, invalid and crossing pointers, read-only, supervisor access, CLI, I/O denial, fault-only termination and reclaim.'
    } elseif ($name -eq 'memory-fragmentation') {
        if($seen -match 'USER PROBE ERROR|MEM PRESSURE ERROR|PANIC' -or
           [regex]::Matches($seen,'(?m)^USER FAULT id=\d+ vector=14 error=5 address=3758096384\r?$').Count -ne 1 -or
           [regex]::Matches($seen,'(?m)^USER FAULT ').Count -ne 1 -or
           [regex]::Matches($seen,'(?m)^USER RECLAIM PROBE\.APP\r?$').Count -ne 1){
            throw 'Scattered heap fault reclamation or supervisor alias protection failed'
        }
        Record-Result 'PASS scattered process fault / supervisor alias #PF / all extents reclaimed'
    } elseif ($name -eq 'ipc') {
        $faults=[regex]::Matches($seen,'(?m)^USER FAULT id=(\d+) vector=(\d+) error=(\d+) address=(\d+)\r?$')
        if ($faults.Count -ne 1 -or $faults[0].Groups[2].Value -ne '14' -or
            $faults[0].Groups[3].Value -ne '5' -or $faults[0].Groups[4].Value -ne '65536' -or
            $seen -notmatch ("(?m)^TASK START id="+$faults[0].Groups[1].Value+" IPC\.APP\r?$")) {
            throw 'IPC fault isolation failed'
        }
        if ($seen -match 'IPC .*ERROR|SYSCALL .*ERROR|USER PROBE ERROR|PANIC' -or
            [regex]::Matches($seen,'(?m)^IPC CHECK PASS\r?$').Count -ne 3 -or
            [regex]::Matches($seen,'(?m)^IPC SERVER EXIT\r?$').Count -ne 3 -or
            [regex]::Matches($seen,'(?m)^IPC SERVER READY\r?$').Count -ne 5 -or
            $seen -notmatch '(?m)^IPC FAULT PASS\r?$' -or
            $seen -notmatch '(?m)^IPC WAITING SERVER PASS\r?$' -or
            $seen -notmatch '(?m)^IPC SERVER INTERRUPTED\r?$' -or
            $seen -notmatch '(?m)^IPC EXIT endpoints=0 queued=0\r?$') {
            throw 'IPC roundtrip, fault cleanup, or waiting shutdown failed'
        }
        Record-Result 'PASS IPC / named endpoints, FIFO, copy, invalid buffers, full queue, timed/blocking waits, Ring 3 reply, fault and shutdown cleanup'
    } elseif ($name -eq 'shared') {
        $faults=[regex]::Matches($seen,'(?m)^USER FAULT id=(\d+) vector=(\d+) error=(\d+) address=(\d+)\r?$')
        if ($faults.Count -ne 1 -or $faults[0].Groups[2].Value -ne '14' -or
            $faults[0].Groups[3].Value -ne '7' -or $faults[0].Groups[4].Value -notin @('3422552064','3556769792') -or
            $seen -notmatch ("(?m)^TASK START id="+$faults[0].Groups[1].Value+" IPC\.APP\r?$")) {
            throw 'Shared read-only PTE fault isolation failed'
        }
        if ($seen -match 'SHM .*ERROR|IPC .*ERROR|SYSCALL .*ERROR|USER PROBE ERROR|PANIC' -or
            [regex]::Matches($seen,'(?m)^SHM CHECK PASS\r?$').Count -ne 2 -or
            [regex]::Matches($seen,'(?m)^IPC SERVER READY\r?$').Count -ne 4 -or
            $seen -notmatch '(?m)^SHM FAULT PASS\r?$' -or
            $seen -notmatch '(?m)^SHM READONLY FAULT TEST\r?$' -or
            $seen -notmatch '(?m)^SHM OWNER EXIT ARMED\r?$' -or
            $seen -notmatch '(?m)^SHM OWNER EXIT PASS\r?$' -or
            $seen -notmatch '(?m)^IPC EXIT endpoints=0 queued=0\r?$') {
            throw 'Shared memory, owner retirement or reclamation failed'
        }
        Record-Result 'PASS shared memory / 65 pages, Ring 3 read/write alias, ACL, readonly #PF, unmap, deferred close, owner exit, stale handles and reclamation'
    } elseif ($name -eq 'sync') {
        $faults=[regex]::Matches($seen,'(?m)^USER FAULT id=(\d+) vector=14 error=5 address=65536\r?$')
        if ($faults.Count -ne 2 -or [regex]::Matches($seen,'(?m)^USER FAULT ').Count -ne 2 -or
            $seen -match 'SYNC .*ERROR|SHM .*ERROR|IPC .*ERROR|SYSCALL .*ERROR|PANIC') {
            throw 'Synchronization fault isolation or service failed'
        }
        foreach ($f in $faults) {
            if ($seen -notmatch ("(?m)^TASK START id="+$f.Groups[1].Value+" IPC\.APP\r?$")) { throw 'Unexpected mutex-holder fault task' }
        }
        foreach ($pass in 'SYNC CHECK PASS','SYNC PEER WORK PASS','SYNC BLOCKED NO DISPATCH PASS','SYNC CLOSE WAKE PASS','SYNC ABANDONED PASS') {
            if ([regex]::Matches($seen,'(?m)^'+$pass+'\r?$').Count -ne 2) { throw "Missing test $pass" }
        }
        if ($seen -notmatch '(?m)^SYNC WAITING SERVER PASS\r?$' -or $seen -notmatch '(?m)^SYNC SHUTDOWN WAKE PASS\r?$') {
            throw 'Waiting sync task did not unwind on shutdown'
        }
        Record-Result 'PASS synchronization / Ring 3 mutex, shared counter, semaphore, events, wait without dispatch, deadline, close, abandoned holder fault, shutdown and reclamation'
    } elseif ($name -eq 'applications') {
        $faults=[regex]::Matches($seen,'(?m)^USER FAULT id=(\d+) vector=(13|14) error=\d+ address=\d+\r?$')
        if ($faults.Count -ne 2 -or [regex]::Matches($seen,'(?m)^USER FAULT ').Count -ne 2 -or
            $seen -match 'APP .*ERROR|SYSCALL .*ERROR|FILEINFO ABI ERROR|WORKER ERROR|USER PROBE ERROR|PANIC') { throw 'Application lifecycle failure' }
        foreach ($f in $faults) {
            $pidText=$f.Groups[1].Value; $vector=$f.Groups[2].Value
            if ($seen -notmatch "(?m)^TASK START id=$pidText PROBE\.APP\r?$" -or
                $seen -notmatch "(?m)^APP EXIT pid=$pidText code=$vector kind=1\r?$") { throw 'Missing fault exit receipt' }
        }
        foreach ($pass in 'APP CHECK PASS','APP COPIED ARGUMENTS PASS','FILEINFO NOT AVAILABLE') {
            if ([regex]::Matches($seen,'(?m)^'+$pass+'\r?$').Count -ne 2) { throw "Missing $pass" }
        }
        if ([regex]::Matches($seen,'(?m)^FILEINFO OK\r?$').Count -ne 5) { throw 'Missing independent file utility executions' }
        foreach ($code in 41,42,43) {
            if ([regex]::Matches($seen,"(?m)^APP EXIT pid=\d+ code=$code kind=0\r?$").Count -ne 2) { throw "Wrong application exit code $code" }
        }
        $orphan=[regex]::Match($seen,'(?m)^APP ORPHAN ARMED\r?$')
        $done=[regex]::Match($seen,'(?m)^APP ORPHAN PASS\r?$')
        if (!$orphan.Success -or !$done.Success -or $done.Index -le $orphan.Index -or
            $seen.Substring($orphan.Index,$done.Index-$orphan.Index) -notmatch '(?m)^TASK EXIT id=\d+ SYSCALL\.APP\r?$' -or
            $seen -notmatch '(?m)^APP EXIT pid=\d+ code=44 kind=0\r?$') { throw 'Orphan did not survive launcher exit' }
        Record-Result 'PASS applications / standalone Ring 3 PIDs, copied arguments, wait/timeout, exit receipts, detach, orphan, capability checks and reclamation'
    } elseif ($name -eq 'libraries') {
        $faults=[regex]::Matches($seen,'(?m)^USER FAULT id=(\d+) vector=14 error=7 address=(\d+)\r?$')
        if($faults.Count -ne 6 -or [regex]::Matches($seen,'(?m)^USER FAULT ').Count -ne 6 -or
           [regex]::Matches($seen,'(?m)^LIB CHECK PASS\r?$').Count -ne 2 -or
           [regex]::Matches($seen,'(?m)^LIB PROBE PRIVATE PASS\r?$').Count -ne 2 -or
           $seen -match 'LIB .*ERROR|PANIC') {throw 'Library isolation or fault test failed'}
        # Stage 4 moved SharedBase and LibraryBase; accept either published
        # layout while checking all protection faults against the same base.
        $libBase=if([long]$faults[0].Groups[2].Value -lt 3500000000){[Convert]::ToInt64('CBC00000',16)}else{[Convert]::ToInt64('D3C00000',16)}
        foreach($f in $faults) {
            $addr=[long]$f.Groups[2].Value
            if(($addr -lt $libBase -or $addr -ge ($libBase+65536)) -and ($addr -lt ($libBase+131072) -or $addr -ge ($libBase+262144))){throw "Fault not in CONIO, GDI or GUI library: $addr"}
        }
        if([regex]::Matches($seen,'(?m)^GDI LIBRARY ISOLATION PASS\r?$').Count -ne 2 -or
           @($faults | Where-Object {[long]$_.Groups[2].Value -ge ($libBase+131072) -and [long]$_.Groups[2].Value -lt ($libBase+196608)}).Count -ne 2){throw 'GDI isolation or code protection not verified'}
        if([regex]::Matches($seen,'(?m)^GUI LIBRARY ISOLATION PASS\r?$').Count -ne 2 -or
           @($faults | Where-Object {[long]$_.Groups[2].Value -ge ($libBase+196608)}).Count -ne 2){throw 'GUI isolation or code protection not verified'}
        Record-Result 'PASS User Mode Library Manager / idempotent load, version/capability/pointer checks, private CONIO/TUI/GDI/GUI state, real code-page faults, cleanup'
    } elseif ($name -eq 'user-windows') {
        $windowStarts=[regex]::Matches($seen,'(?m)^TASK START id=(\d+) WINDOW\.APP\r?$')
        $fault=[regex]::Match($seen,'(?m)^USER FAULT id=(\d+) vector=6 error=0 address=0\r?$')
        $launcherExit=[regex]::Match($seen,'(?m)^TASK EXIT id=\d+ FILES\.APP\r?\nWM CLOSE\r?$')
        if (!$fault.Success -or !$launcherExit.Success -or $windowStarts.Count -ne 2 -or $fault.Groups[1].Value -ne $windowStarts[1].Groups[1].Value -or
            [regex]::Matches($seen,'(?m)^USER FAULT ').Count -ne 1 -or
            [regex]::Matches($seen,'(?m)^R3 WINDOW READY\r?$').Count -ne 2 -or
            $seen -match 'R3 WINDOW ERROR|PANIC' -or $seen -notmatch 'R3 WINDOW CLICK' -or
            $seen -notmatch 'R3 WINDOW RESIZED' -or $seen -notmatch 'R3 WINDOW CLOSED' -or
            $seen.IndexOf('R3 WINDOW KEY') -le $launcherExit.Index -or
            $preempt[[long]$windowStarts[0].Groups[1].Value] -lt 1 -or
            $seen.IndexOf('WM FOCUS') -ge $seen.IndexOf('R3 WINDOW RESUMED') -or
            $seen -notmatch '(?m)^IPC EXIT endpoints=0 queued=0\r?$') {throw 'Ring 3 window lifecycle failure'}
        Record-Result 'PASS User Mode Window API / CPL3 clients, shared pixels, input, resize, fault cleanup, launcher exit'
    } elseif ($name -eq 'preview-fault') {
        $worker=[regex]::Match($seen,'(?m)^TASK START id=(\d+) PREVIEW\.APP\r?$')
        $faults=[regex]::Matches($seen,'(?m)^USER FAULT id=(\d+) vector=6 error=0 address=0\r?$')
        if(!$worker.Success -or $faults.Count -ne 1 -or $faults[0].Groups[1].Value -ne $worker.Groups[1].Value -or
           [regex]::Matches($seen,'(?m)^USER FAULT ').Count -ne 1){throw 'Expected exactly one fault in PREVIEW.APP'}
    } elseif ($name -in 'panel-fault','wm-fault') {
        $faults=[regex]::Matches($seen,'(?m)^USER FAULT id=(\d+) vector=6 error=0 address=0\r?$')
        $expectedPid=if($name -eq 'panel-fault'){$panelStarts[0].Groups[1].Value}else{$wmStarts[0].Groups[1].Value}
        if($faults.Count -ne 1 -or $faults[0].Groups[1].Value -ne $expectedPid -or [regex]::Matches($seen,'(?m)^USER FAULT ').Count -ne 1){throw 'Unexpected service exception'}
    } elseif ($name -in 'smp-vmm-one','smp-vmm-two','smp-vmm-four','smp-vmm-eight') {
        $rounds=3
        $probeIds=@([regex]::Matches($seen,'(?m)^TASK START id=(\d+) PROBE\.APP\r?$') | ForEach-Object {[int]$_.Groups[1].Value})
        $faults=[regex]::Matches($seen,'(?m)^USER FAULT id=(\d+) vector=(\d+) error=(\d+) address=(\d+)\r?$')
        if($probeIds.Count -ne 8*$rounds -or $faults.Count -ne 4*$rounds -or $seen -match 'VMM (?:WORKER|CONCURRENT CHECK|ERROR) ERROR|VMM ERROR|CPU ERROR|PANIC' -or [regex]::Matches($seen,'(?m)^VMM WORKER PASS\r?$').Count -ne 4*$rounds -or [regex]::Matches($seen,'(?m)^VMM CONCURRENT CHECK PASS\r?$').Count -ne $rounds){throw "VMM workload failure: $name"}
        $stale=0;$retained=0
        foreach($f in $faults){
            $id=[int]$f.Groups[1].Value
            if($id -notin $probeIds -or [int]$f.Groups[2].Value -ne 14){throw "Unexpected VMM fault: $f"}
            $probeIds=@($probeIds | Where-Object {$_ -ne $id})
            $e=[int]$f.Groups[3].Value;$a=[long]$f.Groups[4].Value
            if($e -eq 4 -and $a -eq 3221487616){++$stale}
            elseif($e -eq 5 -and $a -eq 65536){++$retained}
            else{throw "Unexpected VMM fault address/error: $f"}
        }
        if($stale -ne 2*$rounds -or $retained -ne 2*$rounds -or [regex]::Matches($seen,'(?m)^USER RECLAIM PROBE\.APP\r?$').Count -ne $retained){throw "VMM fault cleanup mismatch: $name"}
        Record-Result "PASS VMM isolation, stale translations and fault reclamation $name"
    } elseif ($name -in 'smp-kernel-two','smp-kernel-four') {
        $expected=if($name -eq 'smp-kernel-two'){32}else{16}
        $probeIds=@([regex]::Matches($seen,'(?m)^TASK START id=(\d+) PROBE\.APP\r?$') | ForEach-Object {[int]$_.Groups[1].Value})
        $faults=[regex]::Matches($seen,'(?m)^USER FAULT id=(\d+) vector=(\d+) error=(\d+) address=(\d+)\r?$')
        if($probeIds.Count -ne $expected -or $faults.Count -ne $expected -or $seen -match 'USER PROBE ERROR|CPU ERROR' -or [regex]::Matches($seen,'(?m)^USER PROBE ABI PASS\r?$').Count -ne $expected){throw 'SMP deliberate fault count or probe validation mismatch'}
        foreach($fault in $faults){
            $id=[int]$fault.Groups[1].Value
            if($id -notin $probeIds){throw "Unexpected fault of non-probe PID $id"}
            $probeIds=@($probeIds | Where-Object {$_ -ne $id})
            $v=[int]$fault.Groups[2].Value;$e=[int]$fault.Groups[3].Value;$a=[long]$fault.Groups[4].Value
            if(!(($v -eq 13 -and $e -eq 0 -and $a -eq 0) -or ($v -eq 14 -and (($e -eq 5 -and $a -eq 65536) -or ($e -eq 7 -and $a -eq 3221225472))))){throw 'Unexpected fault vector/error/address'}
        }
        Record-Result "PASS deliberate SMP user faults $name / $expected independently reaped probes"
    } elseif ($seen -match 'USER FAULT|USER PROBE ERROR') { throw "Unexpected user exception in $name" }
    if($name -eq 'windows') {
        if($windowIds.Count -ne 2 -or [regex]::Matches($seen,'(?m)^WM OPEN\r?$').Count -ne 3 -or $seen -match 'PANIC|MEM RECLAIM') {throw 'Window task creation/reclamation failed'}
        foreach($marker in 'WM MINIMIZE','WM RESTORE','WM FOCUS','WM MOVED','WM RESIZED') {if($seen -notmatch ('(?m)^'+$marker+'\r?$')){throw "Missing $marker"}}
        foreach($id in $windowIds.Keys) {
            $launcher=$windowIds[$id]
            $rootExit=[regex]::Match($seen,"(?m)^TASK EXIT id=$launcher FILES\.APP\r?$")
            $editorExit=[regex]::Match($seen,"(?m)^TASK EXIT id=$id EDITOR\.APP\r?$")
            if(!$rootExit.Success -or !$editorExit.Success -or $editorExit.Index -le $rootExit.Index){throw 'Editor did not survive Files exit'}
        }
        Record-Result 'PASS Window Manager: distinct tasks/CR3, overlap, move, resize, focus, minimize/restore, Files exit and independent editor lifetime'
    }
    if ($name -eq 'syscalls') {
        if ($seen -match 'SYSCALL .*ERROR|USER FAULT|PANIC' -or
            [regex]::Matches($seen,'(?m)^SYSCALL CHECK PASS\r?$').Count -ne 2 -or
            [regex]::Matches($seen,'(?m)^SYSCALL WRITE PASS\r?$').Count -ne 2 -or
            [regex]::Matches($seen,'(?m)^TASK START id=\d+ SYSCALL\.APP\r?$').Count -ne 2 -or
            $seen -notmatch '(?m)^SYSCALL TASK START PASS\r?$' -or
            $seen -notmatch '(?m)^WORKER END id=\d+ step=\d+\r?$') {
            throw 'Syscall service, foreground isolation, or cleanup failed'
        }
        Record-Result 'PASS syscall manager / Ring 3 foreground, read/list/stat, create/save/copy/remove, protected paths, cross-page pointer, text and graphics, device, task launch.'
    }
    if ($name -eq 'scheduler') {
        $starts=[regex]::Matches($seen,'(?m)^TASK START id=(\d+) WORKER\.APP\r?$')
        if ($starts.Count -ne 3 -or $seen -match 'WORKER (ERROR|NO MEMORY)') { throw 'Worker startup failed' }
        $first=[long]$starts[0].Groups[1].Value; $second=[long]$starts[1].Groups[1].Value; $third=[long]$starts[2].Groups[1].Value
        if ($mapped[$first] -eq $mapped[$second]) { throw 'Worker spaces share CR3' }
        foreach ($id in $first,$second) {
            if ($seen -notmatch "(?m)^WORKER VA id=$id addr=3221487616\r?$") { throw "Wrong worker heap VA $id" }
            $steps=[regex]::Matches($seen,"(?m)^WORKER STEP id=$id step=(\d+)\r?$")
            if ($steps.Count -ne 12 -or $seen -notmatch "(?m)^WORKER END id=$id step=12\r?$") { throw "Worker $id incomplete" }
            for ($i=0;$i -lt 12;++$i) { if ([int]$steps[$i].Groups[1].Value -ne $i+1) { throw 'Worker continuation corrupted' } }
        }
        $a=$seen.IndexOf("WORKER STEP id=$first step=1")
        $b=$seen.IndexOf("WORKER STEP id=$second step=1")
        $c=$seen.IndexOf("WORKER END id=$first step=12")
        $d=$seen.IndexOf("WORKER END id=$second step=12")
        $editor=$seen.IndexOf("EDIT C:\HELLO.TXT")
        if ($a -lt 0 -or $b -lt $a -or $c -lt $b -or $editor -lt $b -or $editor -gt $c -or
            $seen -notmatch "(?m)^WORKER END id=$third step=([0-9]|1[01])\r?$") {
            throw 'No overlapping work, foreground progress, or cooperative stop'
        }
        if($seen -match 'SMP READY detected=\d+ online=([2-9]|\d{2,}) '){
            if($seen -notmatch 'SMP RING3 DISPATCH pid=\d+ apic=\d+' -or $seen -notmatch 'SMP CPU id=\d+ slices=[1-9]\d* timers=\d+ calls=[1-9]\d*'){throw 'No actual AP user execution / forwarded syscall'}
            Record-Result 'PASS remote Ring 3 slices and BSP syscall forwarding'
        }
        Record-Result 'PASS scheduler / 2 independent workers interleave, Editor responds, third worker stops on shutdown'
    }
    if ($name -in 'preempt','preempt-legacy','preempt-pit') {
        $mode=if ($name -in 'preempt-legacy','preempt-pit') { 1 } else { 2 }
        if ($seen -notmatch "(?m)^SCHED READY quantumTicks=2 fpMode=$mode\r?$" -or $seen -match 'CPU ERROR') {
            throw 'FPU mode or register context failed'
        }
        $starts=[regex]::Matches($seen,"(?m)^CPU START id=(\d+) fp=$mode\r?$")
        if ($starts.Count -ne 3) { throw 'CPU task startup failed' }
        $a=[long]$starts[0].Groups[1].Value; $b=[long]$starts[1].Groups[1].Value; $c=[long]$starts[2].Groups[1].Value
        foreach ($id in $a,$b) {
            $steps=[regex]::Matches($seen,"(?m)^CPU STEP id=$id step=(\d+)\r?$")
            if ($steps.Count -ne 8 -or $preempt[$id] -lt 20 -or $seen -notmatch "(?m)^CPU END id=$id step=8\r?$") {
                throw "CPU task $id did not receive sufficient timer preemptions"
            }
            for ($i=0;$i -lt 8;++$i) { if ([int]$steps[$i].Groups[1].Value -ne $i+1) { throw 'CPU task step corruption' } }
        }
        $startB=$starts[1].Index
        $endA=$seen.IndexOf("CPU END id=$a step=8")
        $endB=$seen.IndexOf("CPU END id=$b step=8")
        $editor=$seen.IndexOf('EDIT C:\HELLO.TXT')
        $discard=$seen.IndexOf('EDIT DISCARD?')
        if ($startB -gt $endA -or $editor -lt $startB -or $discard -lt $editor -or
            $discard -gt [Math]::Min($endA,$endB) -or $seen -notmatch "(?m)^CPU END id=$c step=[0-7]\r?$") {
            throw 'No independent progress of CPU tasks and foreground input, or shutdown failed'
        }
        if($seen -match 'SMP READY detected=\d+ online=([2-9]|\d{2,}) '){
            if($seen -notmatch 'SMP CPU id=\d+ slices=[1-9]\d* timers=[1-9]\d*'){throw 'AP timer did not preempt user mode'}
            Record-Result 'PASS local APIC user quantum, register and FPU preservation'
        }
        Record-Result "PASS preemption $name / CPU tasks $a,$b got $($preempt[$a]),$($preempt[$b]) involuntary switches / FP mode $mode / keyboard and Editor responsive"
    }
    Record-Result "PASS tasks $name / created=$last resumed=$resumes unwound=$unwinds live=0"
    Record-Result "PASS VMM $name / $last address spaces / hardware page faults and CR3 isolation / no directory leaks"
}
function Check-Interrupts([string]$name,[string]$seen) {
    $irq=[regex]::Match($seen,'(?m)^IRQ EXIT ticks=(\d+) keyboard=(\d+) mouse=(\d+) idle=(\d+) spurious=\d+ unhandled=0\r?$')
    if (!$irq.Success -or [long]$irq.Groups[1].Value -lt 3 -or ($name -ne 'hid-USBONLY' -and [long]$irq.Groups[2].Value -lt 1) -or
        [long]$irq.Groups[4].Value -lt 1 -or $seen -match 'IRQ ERROR|INPUT queue overflow') {
        throw "Timer, keyboard or interrupt wait failed in $name"
    }
    if ($name -eq 'pages' -and [long]$irq.Groups[3].Value -lt 3) { throw 'Missing mouse IRQs' }
    if ($name -eq 'ram-direct' -and ([long]$irq.Groups[1].Value -lt 12 -or [long]$irq.Groups[4].Value -lt 10)) {
        throw 'Timer does not continue waking the idle CPU'
    }
    Record-Result "PASS IRQ $name / timer, input, idle, no unhandled lines"
}
function Invoke-Guest([string]$name, [scriptblock]$actions, [bool]$single=$false,
                      [bool]$missing=$false, [bool]$noManager=$false, [bool]$noConio=$false,
                      [bool]$noTui=$false,[int]$ramMiB=64,[switch]$cdBoot,[switch]$smallVideo,[switch]$nmi,[switch]$legacyCpu,[switch]$temporary,[string]$rtcBase,[string]$autoGui,[switch]$rtl8139,[switch]$disabledDrivers,[switch]$usbControllers,[switch]$uhciDevices,[switch]$uhciHub,[switch]$ohciDevices,[switch]$ehciDevices,[switch]$ehciDiagnostics,[switch]$ehci64,[switch]$xhciDevices,[switch]$xhciDiagnostics,[string]$hubProfile,[string]$hidProfile,[string]$storageProfile,[switch]$powerTransition,[switch]$noAcpi,[switch]$noHpet,[switch]$noApicCpu,[int]$cpuCount=0) {
    $log = "$name.log"
    $script:offset = 0
    $info = [Diagnostics.ProcessStartInfo]::new()
    $info.FileName = $qemu
    $info.WorkingDirectory = $directory
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.RedirectStandardInput = $true
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    $options = (Get-VMOptions $single $log $ramMiB ([bool]$cdBoot)) + @('-display','none','-qmp','stdio')
    if (!$cdBoot -and ($options -notcontains 'order=c' -or ($options -join ' ') -match 'cdrom|\.iso|cache=' -or
        ($options -contains $(if($Ahci -or $Nvme){'file=D.img,format=raw,if=none,id=os-d'}else{'file=D.img,format=raw,if=ide,index=1'})) -eq $single)) {
        throw 'Expected a plain HDD boot with the requested disks'
    }
    if ($usbControllers) {$options+=@('-device','piix3-usb-uhci','-device','pci-ohci','-device','usb-ehci','-device','qemu-xhci')}
    if ($uhciDevices) {$options+=@('-device','piix3-usb-uhci,id=uhci','-device','usb-mouse,id=uhci-mouse,bus=uhci.0,port=1','-device','usb-tablet,id=uhci-dev2,bus=uhci.0,port=2')}
    if ($ehciDiagnostics) {$options+=@('-device','usb-ehci,id=ehci','-blockdev','driver=null-co,node-name=ehci-test,read-only=on,size=16777216','-device','usb-storage,drive=ehci-test,bus=ehci.0,port=1','-device','usb-tablet,id=ehci-tablet,usb_version=2,bus=ehci.0,port=2')}
    if ($xhciDiagnostics) {$options+=@('-device','qemu-xhci,id=xhci','-device','usb-tablet,id=xhci-tablet,usb_version=2,bus=xhci.0,port=1','-blockdev','driver=null-co,node-name=xhci-demo,read-only=on,size=16777216','-device','usb-storage,id=xhci-storage,drive=xhci-demo,bus=xhci.0,port=2')}
    if ($xhciDevices) {$options+=@('-device','qemu-xhci,id=xhci','-device','usb-mouse,id=xhci-mouse,usb_version=2,bus=xhci.0,port=1','-blockdev','driver=null-co,node-name=xhci-demo,read-only=on,size=16777216','-device','usb-storage,id=xhci-storage,drive=xhci-demo,bus=xhci.0,port=2')}
    if ($ehciDevices) {$model=if($ehci64){'usb-ehci,id=ehci,caps-64bit-addr=on'}else{'usb-ehci,id=ehci'};$options+=@('-device',$model,'-device','usb-mouse,id=ehci-mouse,usb_version=2,bus=ehci.0,port=1','-device','usb-tablet,id=ehci-tablet,usb_version=2,bus=ehci.0,port=2')}
    if ($ohciDevices) {$options+=@('-device','pci-ohci,id=ohci','-device','usb-mouse,id=ohci-mouse,bus=ohci.0,port=1','-device','usb-tablet,id=ohci-dev2,bus=ohci.0,port=2')}
    if($storageProfile){
        $model=switch($storageProfile){'UHCI'{'piix3-usb-uhci'}'OHCI'{'pci-ohci'}'EHCI'{'usb-ehci'}'XHCI'{'qemu-xhci'}'XHCI-HUB'{'qemu-xhci'}default{throw 'Unknown storage profile'}}
        $options+=@('-device',"$model,id=storagehost")
        $port='1'
        if($storageProfile -eq 'XHCI-HUB'){$options+=@('-device','usb-hub,id=storagehub,bus=storagehost.0,port=1');$port='1.1'}
        $options+=@('-blockdev',"driver=file,node-name=usb-file,filename=USB-$storageProfile.img",'-blockdev','driver=raw,node-name=usb-disk,file=usb-file','-device',"usb-storage,id=usb-storage,drive=usb-disk,bus=storagehost.0,port=$port")
    }
    if($hidProfile){
        $model=switch($hidProfile){'UHCI'{'piix3-usb-uhci'}'OHCI'{'pci-ohci'}'EHCI'{'usb-ehci'}'XHCI'{'qemu-xhci'}'XHCI-HUB'{'qemu-xhci'}'USBONLY'{'qemu-xhci'}default{throw 'Unknown HID profile'}}
        $options+=@('-device',"$model,id=hidhost")
        $kPort='1';$mPort='2';$version=if($hidProfile -eq 'EHCI'){2}else{1}
        if($hidProfile -eq 'USBONLY'){$options[[Array]::IndexOf($options,'-machine')+1]='pc,accel=tcg,i8042=off'}
        if($hidProfile -in 'XHCI-HUB','USBONLY'){$options+=@('-device','usb-hub,id=hidhub,bus=hidhost.0,port=1');$kPort='1.1';$mPort='1.2'}
        $options+=@('-device',"usb-kbd,id=hid-kbd,bus=hidhost.0,port=$kPort,usb_version=$version",'-device',"usb-mouse,id=hid-mouse,bus=hidhost.0,port=$mPort,usb_version=$version")
    }
    if($hubProfile){
        $model=switch($hubProfile){'UHCI'{'piix3-usb-uhci'}'OHCI'{'pci-ohci'}'XHCI'{'qemu-xhci'}default{throw 'Unknown hub profile'}}
        $options+=@('-device',"$model,id=hubhost",'-device','usb-hub,id=hub1,bus=hubhost.0,port=1','-device','usb-hub,id=hub2,bus=hubhost.0,port=1.1','-device','usb-mouse,id=child-mouse,bus=hubhost.0,port=1.1.2','-device','usb-tablet,id=child-tablet,bus=hubhost.0,port=1.2','-blockdev','driver=null-co,node-name=hub-storage,read-only=on,size=16777216','-device','usb-storage,id=child-storage,drive=hub-storage,bus=hubhost.0,port=1.3')
    }
    if ($uhciHub) {$options+=@('-device','piix3-usb-uhci,id=uhci','-device','usb-hub,bus=uhci.0,port=1')}
    if ($rtl8139) { $options+=@('-device','rtl8139') }
    if ($legacyCpu) {
        $cpuIndex=[Array]::IndexOf($options,'-cpu')
        $options[$cpuIndex+1]='pentium2'
    }
    if ($cpuCount) { $options[[Array]::IndexOf($options,'-smp')+1]="$cpuCount" }
    if ($noApicCpu) { $options[[Array]::IndexOf($options,'-cpu')+1]+=',-apic' }
    if ($cdBoot -or $smallVideo -or $nmi -or $temporary) { $options+=@('-snapshot') }
    if($rtcBase){$options[[Array]::IndexOf($options,'-rtc')+1]="base=$rtcBase"}
    if ($noAcpi) { $options[$options.IndexOf('-machine')+1]+=',acpi=off' }
    if ($noHpet) { $options[$options.IndexOf('-machine')+1]+=',hpet=off' }
    if ($smallVideo) { $options+=@('-global','VGA.vgamem_mb=4') }
    $info.Arguments = ($options | ForEach-Object { '"' + $_ + '"' }) -join ' '
    $qmpLog = [Collections.Generic.List[string]]::new()
    $qmpLog.Add("$(Get-Date -Format o) $qemu $($info.Arguments)")
    $clock = [Diagnostics.Stopwatch]::StartNew()
    $proc = [Diagnostics.Process]::Start($info)
    $errors = $proc.StandardError.ReadToEndAsync()
    try {
        if (!(Read-Qmp).QMP) { throw 'No QMP greeting' }
        Invoke-Qmp 'qmp_capabilities'
        if ($missing) {
            Wait-Serial 'HDD: missing C:\OS\KERNEL.BIN' 30
            Screenshot 'missing-kernel'
            Invoke-Qmp 'quit'
            if (!$proc.WaitForExit(6000) -or $proc.ExitCode -ne 0) { throw 'Negative VM exit' }
            $seen=Read-Serial
            Record-Result $seen
            if ($seen -match 'BOOT x86|READY|KERNEL.BIN loaded') { throw 'Unexpected kernel fallback' }
            Record-Result 'PASS missing kernel, no fallback'
            return
        }
        if ($Uefi) { Wait-Serial 'BOOT x86 UEFI protected mode' 60 } else { if (!$cdBoot) { Wait-Serial 'HDD FAT32 C:\OS\KERNEL.BIN loaded' 30 } }
        if(!$Uefi){Wait-Serial 'BOOT x86 BIOS protected mode' 30}
        if ($cdBoot -and ((Read-Serial) -match 'HDD FAT32' -or $options -notcontains 'order=d')) {
            throw 'Expected a CD boot, got an HDD fallback'
        }
        Wait-Serial 'IDT READY 256 IRET OK'
        Wait-Serial 'MEM READY'
        Wait-Serial 'IRQ READY PIT Hz=100'
        Wait-Serial 'MOUNT C FAT32'
        if ($single) { Wait-Serial 'MOUNT D Drive offline' } else { Wait-Serial 'MOUNT D exFAT' }
        Wait-Serial 'DRIVER VGA.DRV'
        if($hidProfile -eq 'USBONLY'){Wait-Serial 'DRIVER ERROR PS2.DRV'}else{Wait-Serial 'DRIVER PS2.DRV'}
        if($disabledDrivers){Wait-Serial 'DRIVER DISABLED SPEAKER.DRV';Wait-Serial 'DRIVER DISABLED RTL8139.DRV'}else{
            Wait-Serial 'DRIVER SPEAKER.DRV'
            if($rtl8139){Wait-Serial 'DRIVER RTL8139.DRV'}else{Wait-Serial 'ABSENT RTL8139.DRV'}
        }
        if ($noConio) {
            Wait-Serial 'MODULE ERROR C:\OS\LIBS\CONIO.LIB'
            Wait-Serial 'CONIO ERROR'
            Wait-Serial 'PANIC system startup'
            Screenshot 'missing-conio'
            Invoke-Qmp 'quit'
            if (!$proc.WaitForExit(6000) -or $proc.ExitCode -ne 0) { throw 'Negative VM exit' }
            $seen=Read-Serial
            Record-Result $seen
            if ($seen -match '(?m)^(CONIO READY|DESKTOP READY|LOAD C:\\OS\\LIBS\\CONIO\.LIB)\r?$') { throw 'Unexpected console fallback' }
            Record-Result 'PASS missing CONIO.LIB, no embedded console fallback'
            return
        }
        Wait-Serial 'LOAD C:\OS\LIBS\CONIO.LIB'
        Wait-Serial 'CONIO READY'
        if ($noTui) {
            Wait-Serial 'MODULE ERROR C:\OS\LIBS\TUI.LIB'
            Wait-Serial 'REASON File or directory not found'
            Wait-Serial 'TUI ERROR'
            Wait-Serial 'PANIC system startup'
            Screenshot 'missing-tui'
            Invoke-Qmp 'quit'
            if (!$proc.WaitForExit(6000) -or $proc.ExitCode -ne 0) { throw 'Negative VM exit' }
            $seen=Read-Serial
            Record-Result $seen
            if ($seen -match '(?m)^(TUI READY|DESKTOP READY|LOAD C:\\OS\\(?:LIBS\\TUI\.LIB|SYSTEM\\DESKTOP\.APP))\r?$') {
                throw 'Unexpected TUI fallback'
            }
            Record-Result 'PASS missing TUI.LIB, CONIO active, desktop never loaded'
            return
        }
        Wait-Serial 'LOAD C:\OS\LIBS\TUI.LIB'
        Wait-Serial 'TUI READY'
        if ($autoGui) {
            Wait-Serial "SHELL $autoGui TASKBAR"
            if ((Read-Serial) -notmatch 'SETTINGS LOAD OK' -or (Read-Serial) -match '(?m)^DESKTOP READY') { throw 'Expected automatic graphical startup' }
            & $actions
        } else {
        Wait-Serial 'LOAD C:\OS\SYSTEM\DESKTOP.APP'
        Wait-Serial 'DESKTOP READY'
        $expectedApps=@('FILES.APP','EDITOR.APP','SETTINGS.APP')
        if ($noManager) { $expectedApps=@('EDITOR.APP','SETTINGS.APP') }
        if ($name -eq 'negative-editor') { $expectedApps=@('FILES.APP','SETTINGS.APP') }
        if ($name -eq 'desktop-reopen') { $expectedApps+= 'SETTINGS.APP' }
        if ($name -eq 'app-registry-reboot') { $expectedApps+= 'USER.APP' }
        $listedApps=@([regex]::Matches((Read-Serial),'(?m)^APP ([A-Z0-9]{1,8}\.APP)\r?$') | ForEach-Object { $_.Groups[1].Value })
        if (($listedApps -join ',') -cne ($expectedApps -join ',')) { throw "Incorrect desktop catalog: $($listedApps -join ',')" }
        if ((Read-Serial) -match '(?m)^TOOL ') { throw 'Tools listed before opening developer catalog' }
        if($storageProfile){
        $model=switch($storageProfile){'UHCI'{'piix3-usb-uhci'}'OHCI'{'pci-ohci'}'EHCI'{'usb-ehci'}'XHCI'{'qemu-xhci'}'XHCI-HUB'{'qemu-xhci'}default{throw 'Unknown storage profile'}}
        $options+=@('-device',"$model,id=storagehost")
        $port='1'
        if($storageProfile -eq 'XHCI-HUB'){$options+=@('-device','usb-hub,id=storagehub,bus=storagehost.0,port=1');$port='1.1'}
        $options+=@('-blockdev',"driver=file,node-name=usb-file,filename=USB-$storageProfile.img",'-blockdev','driver=raw,node-name=usb-disk,file=usb-file','-device',"usb-storage,id=usb-storage,drive=usb-disk,bus=storagehost.0,port=$port")
    }
    if($hidProfile){$script:offset=0;Wait-Serial 'USB HID KEYBOARD READY' 25;$script:offset=0;Wait-Serial 'USB HID MOUSE READY' 25}
        Screenshot "$name-desktop"
        if ($nmi) {
            # Isolated snapshot. Test the actual CPU exception entry and
            # diagnostic path without touching the ordinary test images.
            Check-Halt $true
            Invoke-Qmp 'inject-nmi'
            $expected='(?m)^PANIC exception vector=2 error=00000000 EIP=[0-9A-F]{8} CS=00000008 EFLAGS=[0-9A-F]{8}\r?$'
            for ($i=0;$i -lt 100 -and (Read-Serial) -notmatch $expected;++$i) { Start-Sleep -Milliseconds 40 }
            if ((Read-Serial) -notmatch $expected) { throw "Missing NMI diagnostic: $(Read-Serial)" }
            Check-Halt $false
            Screenshot 'nmi-halted'
            Invoke-Qmp 'quit'
            if (!$proc.WaitForExit(6000) -or $proc.ExitCode -ne 0) { throw 'NMI test VM exit' }
            Record-Result 'PASS NMI / vector 2, saved CPU frame, stopped with IF clear'
            return
        }
        if ($name -eq '01-forward') { Check-Halt $true }
        if ($name -eq 'ram-direct') {
            Check-Halt $true
            Start-Sleep -Milliseconds 300
            Check-Halt $true
            # Both key presses and releases arrive in a single QMP request.
            $events=foreach ($key in 'down','up') {
                foreach ($down in $true,$false) {
                    @{type='key'; data=@{down=$down; key=@{type='qcode'; data=$key}}}
                }
            }
            Invoke-Qmp 'input-send-event' @{events=@($events)}
            Wait-Serial 'APP SELECT EDITOR.APP'
            Wait-Serial 'APP SELECT FILES.APP'
            Record-Result 'PASS HLT and queued keyboard burst'
        }
        if ($noManager) {
            Send-Keys 'down down' 'APP SELECT SETTINGS.APP'
            Send-Keys 'ret' 'SETTINGS READY'
            Screenshot 'no-manager-settings'
            Send-Keys 'esc' 'DESKTOP READY'
            if ((Read-Serial) -match '(?m)^LOAD C:\\OS\\APPS\\FILES\.APP\r?$') { throw 'Unexpected manager fallback' }
            Record-Result 'PASS manager absent, independent desktop and Settings available'
        } else {
            $listed=Read-Serial
            foreach ($app in @('FILES.APP','EDITOR.APP','SETTINGS.APP')) {
                if ($name -eq 'negative-editor' -and $app -eq 'EDITOR.APP') {
                    if ($listed -match '(?m)^APP EDITOR\.APP\r?$') { throw 'Absent Editor listed' }
                    continue
                }
                if ($listed -notmatch ('(?m)^APP '+[regex]::Escape($app)+'\r?$')) { throw "Missing actual application $app" }
            }
            if ($name -eq '01-forward') {
                Send-Keys 'end' 'APP SELECT SETTINGS.APP'
                Send-Keys 'f4' 'TOOLS READY'
                Send-Keys 'end' 'TOOL SELECT IPC.APP'
                Send-Keys 'up' 'TOOL SELECT SYSCALL.APP'
                $listedTools=@([regex]::Matches((Read-Serial),'(?m)^TOOL ([A-Z0-9]{1,8}\.APP)\r?$') | ForEach-Object { $_.Groups[1].Value })
                if (($listedTools -join ',') -cne 'WORKER.APP,CPU.APP,PROBE.APP,WINDOW.APP,FILEINFO.APP,SYSCALL.APP,IPC.APP') { throw "Incorrect tool catalog: $($listedTools -join ',')" }
                Screenshot 'developer-tools'
                Send-Keys 'f4' 'APPLICATIONS READY'
                Send-Keys 'home' 'APP SELECT FILES.APP'
                Send-Keys 'down' 'APP SELECT EDITOR.APP'
                Send-Keys 'ret' 'EDITOR TEXT READY'
                Wait-Serial 'EDITOR NEW'
                Screenshot 'editor-launch'
                Send-Keys 'f3' 'EDITOR OPEN'
                Send-Keys 'h e l l o dot t x t ret' 'EDIT C:\hello.txt'
                Screenshot 'editor-native'
                Send-Keys 'x esc' 'EDIT DISCARD?'
                Screenshot 'discard-changes'
                Send-Keys 'ret' 'EDIT RESUME'
                Send-Keys 'esc' 'EDIT DISCARD?'
                Send-Keys 'y' 'DESKTOP READY'
                Send-Keys 'down' 'APP SELECT SETTINGS.APP'
                Send-Keys 'ret' 'SETTINGS READY'
                Screenshot 'settings-native'
                Send-Keys 'down down down down ret' 'SETTINGS PROVIDER TEXT READY'
                Send-Keys '1' 'ACCENT CHANGED'
                Send-Keys '1 1'
                Send-Keys 'esc'; Wait-Serial 'TASK RESUME id=' -Prefix
                Send-Keys 'esc' 'DESKTOP READY'
                Send-Keys 'up up' 'APP SELECT FILES.APP'
            }
            Send-Keys 'ret' 'LOAD C:\OS\APPS\FILES.APP'
            Wait-Serial 'READY'
            & $actions
        }
        }
        if(!$powerTransition){Send-Keys 'f10' 'SYNC C OK'}else{Wait-Serial 'SYNC C OK'}
        if (!$single) { Wait-Serial 'SYNC D OK' }
        Wait-Serial 'HALT clean'
        if($noAcpi){Wait-Serial 'POWER ACPI S5 unavailable; halted';Invoke-Qmp 'quit'}
        if (!$proc.WaitForExit(6000) -or $proc.ExitCode -ne 0) { throw 'Unclean VM exit' }
        Record-Result "[$name]"
        $seen=Read-Serial
        Record-Result $seen
        Check-Memory $name $seen $ramMiB
        Check-Tasks $name $seen
        $surfaces=[regex]::Matches($seen,'(?m)^SURFACE EXIT pid=(\d+) alloc=(\d+) submit=(\d+) partial=(\d+) pixels=(\d+) legacy=(\d+)\r?$')
        $alloc=0;$submits=0;$partial=0;$pixels=0;$legacy=0
        foreach($surface in $surfaces) {
            $alloc += [long]$surface.Groups[2].Value
            $submits += [long]$surface.Groups[3].Value
            $partial += [long]$surface.Groups[4].Value
            $pixels += [long]$surface.Groups[5].Value
            $legacy += [long]$surface.Groups[6].Value
        }
        if($name -in 'ram-direct','ram-reserve','windows' -and ($alloc -or $submits -or !$legacy)){throw "Surface fallback failed / $name"}
        if($name -in 'pages','user-windows','ram-cache' -and (!$alloc -or !$submits)){throw "Missing shared surface / $name"}
        if($name -in 'pages','user-windows' -and !$partial){throw "Missing surface damage / $name"}
        if($surfaces.Count){Record-Result "PASS Unified Surface $name / alloc=$alloc submit=$submits partial=$partial pixels=$pixels legacy=$legacy"}
        $zero=[regex]::Matches($seen,'(?m)^ZERO COPY EXIT pid=(\d+) direct=(\d+) avoidedPixels=(\d+) uploadPixels=(\d+) materializedPixels=(\d+)\r?$')
        $direct=0;$avoided=0;$upload=0;$materialized=0
        foreach($z in $zero) {
            $direct += [long]$z.Groups[2].Value
            $avoided += [long]$z.Groups[3].Value
            $upload += [long]$z.Groups[4].Value
            $materialized += [long]$z.Groups[5].Value
        }
        if($zero.Count -ne $surfaces.Count -or $direct -ne $submits -or $avoided -ne $pixels -or $upload -ne 0 -or ($materialized -ne 0 -and $seen -notmatch '(?m)^SETTINGS EMBED host=')){
            throw "Unexpected intermediate surface copies / $name"
        }
        if($zero.Count){Record-Result "PASS Zero-Copy $name / direct=$direct avoidedPixels=$avoided uploadPixels=$upload materializedPixels=$materialized"}
        $system=[regex]::Matches($seen,'(?m)^SYSTEM SURFACE EXIT (shell|panel) pid=(\d+) alloc=(\d+) submit=(\d+) partial=(\d+) pixels=(\d+) legacy=(\d+)\r?$')
        $shellAlloc=0;$shellSubmit=0;$shellPixels=0;$shellLegacy=0;$panelAlloc=0;$panelSubmit=0;$panelPixels=0;$panelLegacy=0
        foreach($z in $system){
            if($z.Groups[1].Value -eq 'shell'){
                $shellAlloc += [long]$z.Groups[3].Value;$shellSubmit += [long]$z.Groups[4].Value
                $shellPixels += [long]$z.Groups[6].Value;$shellLegacy += [long]$z.Groups[7].Value
            }else{
                $panelAlloc += [long]$z.Groups[3].Value;$panelSubmit += [long]$z.Groups[4].Value
                $panelPixels += [long]$z.Groups[6].Value;$panelLegacy += [long]$z.Groups[7].Value
            }
        }
        $modes=[regex]::Matches($seen,'(?m)^PANEL SURFACE MODES pid=(\d+) shell=(\d+) managed=(\d+) projected=(\d+)\r?$')
        $shellBar=0;$managedBar=0;$projectedBar=0
        foreach($m in $modes){$shellBar += [long]$m.Groups[2].Value;$managedBar += [long]$m.Groups[3].Value;$projectedBar += [long]$m.Groups[4].Value}
        if($panelSubmit -ne ($shellBar+$managedBar+$projectedBar)){throw "Panel surface mode count mismatch / $name"}
        if($name -in 'taskbar','ram-direct','ram-reserve','windows' -and ($shellAlloc -or $panelAlloc -or $shellSubmit -or $panelSubmit -or !$shellLegacy -or !$panelLegacy)){
            throw "Low-RAM system surface fallback failed / $name"
        }
        if($name -in 'pages','user-windows','ram-cache' -and (!$shellSubmit -or !$shellBar -or !$managedBar -or $seen -notmatch 'TASKBAR SURFACE VALIDATION PASS')){
            throw "Missing system surfaces / $name"
        }
        if($name -eq 'pages' -and ($seen -notmatch '(?m)^SETTINGS GUI READY\r?$' -or
            $seen -notmatch '(?m)^SHELL 320x200x8 TASKBAR\r?$')){
            throw "Missing native Settings or compact fallback / $name"
        }
        if($system.Count){Record-Result "PASS System Surface $name / shell=$shellSubmit pixels=$shellPixels legacy=$shellLegacy / panel=$panelSubmit pixels=$panelPixels legacy=$panelLegacy / shellbar=$shellBar managed=$managedBar projected=$projectedBar"}
        Check-Interrupts $name $seen
        if ($name -eq 'negative-editor') {
            $expected='(?m)^MODULE ERROR C:\\OS\\APPS\\EDITOR\.APP\r?\nREASON File or directory not found\r?\n'
            if ([regex]::Matches($seen,$expected).Count -ne 1 -or
                [regex]::Matches($seen,'(?m)^TASK START id=\d+ FILES\.APP\r?$').Count -ne 1 -or
                [regex]::Matches($seen,'(?m)^TASK RESUME id=\d+ FILES\.APP\r?$').Count -ne 2) {
                throw 'Failed Editor load did not resume Files correctly'
            }
            $seen=$seen -replace $expected,''
        }
        if ($name -eq 'no-display') {
            $expected='(?m)^MODULE ERROR C:\\OS\\SYSTEM\\DISPLAY\.APP\r?\nREASON File or directory not found\r?\n'
            if ([regex]::Matches($seen,$expected).Count -ne 1 -or
                [regex]::Matches($seen,'(?m)^DISPLAY SERVER UNAVAILABLE - KERNEL FALLBACK\r?$').Count -ne 1 -or
                [regex]::Matches($seen,'(?m)^DISPLAY COMPOSE FALLBACK\r?$').Count -ne 1) {
                throw 'Missing Display Server fallback was not verified'
            }
            $seen=$seen -replace $expected,''
        }
        if ($name -eq 'no-wm') {
            $expected='(?m)^MODULE ERROR C:\\OS\\SYSTEM\\WINMGR\.APP\r?\nREASON File or directory not found\r?\n'
            if ([regex]::Matches($seen,$expected).Count -ne 1 -or
                [regex]::Matches($seen,'(?m)^WINDOW MANAGER UNAVAILABLE - KERNEL FALLBACK\r?$').Count -ne 1 -or
                [regex]::Matches($seen,'(?m)^WM POLICY FALLBACK\r?$').Count -ne 1) {throw 'Missing Window Manager fallback was not verified'}
            $seen=$seen -replace $expected,''
        }
        if($name -eq 'portable-photo') {
            $expected='(?m)^MODULE ERROR \r?\nREASON Invalid module\r?\nUSER APP FAILED D:\\files\.app\r?$'
            if([regex]::Matches($seen,$expected).Count -ne 1){throw 'Copied system executable was not rejected'}
            $seen=$seen -replace $expected,''
        }
        if($name -eq 'hid-USBONLY'){
            $expected='(?m)^DRIVER ERROR PS2\.DRV\r?$'
            if([regex]::Matches($seen,$expected).Count -ne 1){throw 'Expected exactly one absent PS2 initialization failure'}
            $seen=$seen -replace $expected,''
        }
        if ($seen -match 'IDE timeout|IDE clock stopped|HPET unavailable|Cleanup failed|PANIC|mismatch|MODULE ERROR|DRIVER ERROR' -or
            [regex]::Matches($seen,$(if($Uefi){'(?m)^BOOT x86 UEFI protected mode\r?$'}else{'(?m)^BOOT x86 BIOS protected mode\r?$'})).Count -ne 1 -or
            [regex]::Matches($seen,'(?m)^CONIO READY\r?$').Count -ne 1 -or
            [regex]::Matches($seen,'(?m)^TUI READY\r?$').Count -ne 1 -or
            [regex]::Matches($seen,'(?m)^HALT clean\r?$').Count -ne 1) { throw "Bad COM1: $name" }
        foreach ($event in ($seen -split '\r?\n')) {
            if ($event -match '^ERROR ' -and !($single -and $event -ceq 'ERROR Drive offline') -and !($name -eq 'storage-multi' -and $event -ceq 'ERROR Write protected')) {
                throw "Unexpected COM1: $event"
            }
        }
    } finally {
        if (!$proc.HasExited) { $proc.Kill(); $proc.WaitForExit() }
        $qmpLog.Add("$($clock.ElapsedMilliseconds) exit=$($proc.ExitCode) stderr=$($errors.Result)")
        [IO.File]::WriteAllLines("$directory\$name-qmp.log",$qmpLog,$serialEncoding)
        if ($errors.Result) { Write-Host $errors.Result }
        $proc.Dispose()
    }
}

Record-Result ((& $qemu --version) -join [Environment]::NewLine)
Record-Result ([Environment]::OSVersion.VersionString + ' / x86 BIOS pc TCG 1 CPU')
Record-Result "VM $run $(Get-Date -Format o)"
$preClipboard=Test-PreClipboardBuild $guest
$preClipboardLib=Test-PreClipboardLibBuild $guest
$preFileOps=Test-PreFileOpsBuild $guest
$hasClipboardHistory=(Get-Content -LiteralPath "$guest\version.txt") -contains 'Clipboard History: 1.0'
$hasContextMenu=(Get-Content -LiteralPath "$guest\version.txt") -contains 'Context Menu API: 1.0'
$hasFileClipboardUI=(Get-Content -LiteralPath "$guest\version.txt") -contains 'File Clipboard UI: 1.0'
if($env:OS_QEMU_STOCK_GROUP -in 'editor-clipboard','editor-clipboard-large' -and (Get-Content -LiteralPath "$guest\version.txt") -notcontains 'Editor Clipboard UI: 1.0'){throw 'Selected image predates Editor clipboard integration'}
if(!$hasContextMenu -and $env:OS_QEMU_STOCK_GROUP -eq 'context-menu'){throw 'Selected image predates Context Menu API'}
if($preFileOps -and $env:OS_QEMU_STOCK_GROUP -eq 'fileops'){throw 'Selected image predates file operations support'}
if($preClipboard -and $env:OS_QEMU_STOCK_GROUP -eq 'clipboard'){throw 'Selected image predates clipboard support'}
if($preClipboardLib -and $env:OS_QEMU_STOCK_GROUP -eq 'clipboard-library'){throw 'Selected image predates clipboard library support'}
foreach ($f in (@('kernel.bin','version.txt','diskboot.bin') + @((Get-ModuleSpecs).Name))) {
    if($preClipboard -and $f -ceq 'CLIPBRD.APP'){continue}
    if($f -ceq 'FMTSVG.LIB' -and (Test-PreSvgBuild $guest)){continue}
    if($f -ceq 'UIFX.LIB' -and (Test-PreUiFxBuild $guest)){continue}
    if($f -ceq 'SYSTEM.LIB' -and (Test-PreSystemLibBuild $guest)){continue}
    if($preClipboardLib -and $f -ceq 'CLIPBRD.LIB'){continue}
    if($preFileOps -and $f -ceq 'FILEOPS.APP'){continue}
    if($f -ceq 'DEVICES.APP' -and (Test-PreDeviceBuild $guest)){continue}
    if($f -ceq 'POWER.APP' -and (Test-PreModuleBuild $guest 'POWER.APP' 33)){continue}
    if($f -ceq 'UHCI.DRV' -and (Test-PreUhciBuild $guest)){continue}
    if($f -ceq 'OHCI.DRV' -and (Test-PreOhciBuild $guest)){continue}
    if($f -ceq 'EHCI.DRV' -and (Test-PreEhciBuild $guest)){continue}
    if($f -ceq 'XHCI.DRV' -and (Test-PreXhciBuild $guest)){continue}
    Record-Result "artifact $f SHA256 $((Get-FileHash -LiteralPath "$guest\$f").Hash)"
}
foreach ($d in 'C','D') {
    $hash=(Get-FileHash -LiteralPath "$run\seed\$d.img").Hash
    if ((Get-FileHash -LiteralPath "$directory\$d.img").Hash -ne $hash) { throw 'Seed copy mismatch' }
    Record-Result "seed $d SHA256 $hash"
}
function Test-ServiceFailure([string]$kind,[string]$module) {
    Push-Location -LiteralPath "$run\seed"
    try {
        $fixture=Join-Path $build "test-services\$module"
        & $maker service-failure $kind $fixture
        if($LASTEXITCODE){throw "Could not prepare $kind"}
        $directory="$run\seed\$kind"
        Set-Location -LiteralPath $directory
        & "$root\tools\verify-system.ps1" -Directory $directory -Guest $guest -ServiceFixture $fixture | ForEach-Object {Record-Result $_}
        if($kind -eq 'panel-fault') {
            Invoke-Guest $kind {
                Send-Keys 'f9' 'FIXTURE PANEL STAGED FAULT'
                Wait-Serial 'PANEL RPC FALLBACK'
                Wait-Serial 'GRAPHICS END'
                Wait-Serial 'DESKTOP READY'
                Send-Keys 'ret' 'READY'
                Send-Keys 'ret' 'OPEN C:\'
                Send-Keys 'ret' 'EDITOR TEXT READY'
                Send-Keys 'esc' 'READY'
            } -single $true
        } else {
            Invoke-Guest $kind {
                Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
                Send-Keys 'ret' 'FILES GUI CACHED'
                Wait-Serial 'READY'
                $marker=if($kind -eq 'display-timeout'){'DISPLAY COMPOSE FALLBACK'}else{'WM POLICY FALLBACK'}
                if((Read-Serial) -notmatch [regex]::Escape($marker)){throw "Missing $marker"}
                Send-Keys 'ret' 'OPEN C:\'
                Send-Keys 'ret' 'EDITOR GUI READY'
                Screenshot "$kind-recovered"
                Send-Keys 'esc' 'WM CLOSE'
                Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
                Send-Keys 'esc' 'DESKTOP READY'
            } -single $true
        }
        & "$root\tools\verify-system.ps1" -Directory $directory -Guest $guest -ServiceFixture $fixture | ForEach-Object {Record-Result $_}
    } finally {Pop-Location}
}
function Move-To([int]$x,[int]$y) {
    for($n=0;$n -lt 9;++$n){ Move-Pointer -120 -120; Start-Sleep -Milliseconds 25 }
    while($x -or $y) { $dx=[Math]::Min(120,$x); $dy=[Math]::Min(120,$y); Move-Pointer $dx $dy; $x-=$dx; $y-=$dy; Start-Sleep -Milliseconds 35 }
}
# Compare the actual composed desktop pixels, not just window/service logs.
function Assert-DesktopRegion([string]$before,[string]$after) {
    Add-Type -AssemblyName System.Drawing
    $a=[Drawing.Bitmap]::new("$directory\$before.png")
    $b=[Drawing.Bitmap]::new("$directory\$after.png")
    try {
        # All three icons are partially visible to the left of the initial 800x600 native window.
        for($y=16;$y -lt 238;$y++) {
            for($x=16;$x -lt 59;$x++) {
                if($a.GetPixel($x,$y).ToArgb() -ne $b.GetPixel($x,$y).ToArgb()){
                    throw "Desktop pixels lost at ${x},${y}: $before -> $after"
                }
            }
        }
    } finally {$a.Dispose();$b.Dispose()}
}
function Assert-TaskSlots([string]$name,[int]$expected) {
    Add-Type -AssemblyName System.Drawing
    $b=[Drawing.Bitmap]::new("$directory\$name.png")
    try {
        $count=0
        $inside=$false
        for($x=50;$x -lt $b.Width-164;$x++){
            $rgb=$b.GetPixel($x,$b.Height-29).ToArgb() -band 0xffffff
            $task=$rgb -in 0x84c2d7,0x122836
            if($task -and !$inside){$count++}
            if(!$task -and $rgb -notin 0x1f4054,0x1b3849){throw "Taskbar changed theme: $name x=$x / $rgb"}
            $inside=$task
        }
        if($count -ne $expected){throw "Taskbar $name shows $count tasks, expected $expected"}
    } finally {$b.Dispose()}
}
function Assert-TaskIcons([string]$name,[int[]]$colors) {
    Add-Type -AssemblyName System.Drawing
    $b=[Drawing.Bitmap]::new("$directory\$name.png")
    try {
        $count=$colors.Length
        $span=[Math]::Min($b.Width-214,220*$count)
        for($i=0;$i -lt $count;$i++) {
            $left=50+[int][Math]::Floor($i*$span/$count)
            $right=50+[int][Math]::Floor(($i+1)*$span/$count)-2
            $found=$false
            for($y=$b.Height-27;$y -lt $b.Height-3 -and !$found;$y++){
                for($x=$left+1;$x -lt $right;$x++){
                    if(($b.GetPixel($x,$y).ToArgb() -band 0xffffff) -eq $colors[$i]){$found=$true;break}
                }
            }
            if(!$found){throw "Missing application icon in $name / slot $i"}
        }
    } finally {$b.Dispose()}
}
function Assert-DesktopSelection([string]$name,[int]$row) {
    Add-Type -AssemblyName System.Drawing
    $b=[Drawing.Bitmap]::new("$directory\$name.png")
    try {
        for($i=0;$i -lt 3;$i++){
            $selected=($b.GetPixel(18,63+78*$i).ToArgb() -band 0xffffff) -eq 0x397691
            if($selected -ne ($i -eq $row)){
                throw "Wrong desktop selection in $name / row $i"
            }
        }
    } finally {$b.Dispose()}
}
# Real Ring 3 processes coexist with a retained console window.
# Exercise persistent settings on a dedicated real pair (no QEMU snapshot).

# The same distinctive provider colors must be rendered in all three surfaces.
function Assert-SettingsSidebarIcons([string]$name) {
    Add-Type -AssemblyName System.Drawing
    $b=[Drawing.Bitmap]::new("$directory\$name.png")
    try {
        $colors=@(0x216d91,0x397fa9,0x778ac2,0x3167ab,0xe1a34c,0x38a982)
        $navX=-1;$navY=-1
        for($y=0;$y -lt $b.Height-240 -and $navX -lt 0;$y++){
            for($x=0;$x -lt $b.Width-150;$x++){
                if(($b.GetPixel($x,$y).ToArgb() -band 0xffffff) -eq 0xdbe7ee){$navX=$x;$navY=$y;break}
            }
        }
        if($navX -lt 0){throw "Missing sidebar: $name"}
        for($i=0;$i -lt 6;$i++){
            $found=$false
            for($y=$navY+16+35*$i;$y -lt $navY+38+35*$i -and !$found;$y++){
                for($x=$navX+12;$x -lt $navX+34;$x++){
                    if(($b.GetPixel($x,$y).ToArgb() -band 0xffffff) -eq $colors[$i]){$found=$true;break}
                }
            }
            if(!$found){throw "Missing settings sidebar icon $i in $name"}
        }
    } finally {$b.Dispose()}
}
function Assert-SettingsFileIcons([string]$name) {
    Add-Type -AssemblyName System.Drawing
    $b=[Drawing.Bitmap]::new("$directory\$name.png")
    try {
        $colors=@(0x216d91,0x397fa9,0x778ac2,0x3167ab,0xe1a34c,0x38a982)
        foreach($color in $colors){
            $found=$false
            for($y=80;$y -lt $b.Height-45 -and !$found;$y++){
                for($x=140;$x -lt $b.Width-40;$x++){
                    if(($b.GetPixel($x,$y).ToArgb() -band 0xffffff) -eq $color){$found=$true;break}
                }
            }
            if(!$found){throw "Missing settings file icon color $color in $name"}
        }
    } finally {$b.Dispose()}
}
if($env:OS_QEMU_STABILIZATION -eq '1') {
    . "$root\tests\stabilization.ps1"
    return
}
if($env:OS_QEMU_ASSOC_ICONS -eq '1') {
    function Assert-IconColor([string]$name,[int]$x,[int]$y,[int]$w,[int]$h,[int]$color,[bool]$present) {
        Add-Type -AssemblyName System.Drawing
        $bmp=[Drawing.Bitmap]::new("$directory\$name.png")
        try {
            $hits=0
            for($j=$y;$j -lt $y+$h;++$j){for($i=$x;$i -lt $x+$w;++$i){if(($bmp.GetPixel($i,$j).ToArgb() -band 0xffffff) -eq $color){++$hits}}}
            if(($hits -gt 0) -ne $present){throw "Icon color $color unexpected in $name (hits=$hits)"}
        } finally {$bmp.Dispose()}
    }
    Invoke-Guest 'association-icons' {
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'home down ret' 'EDITOR GUI READY'
        Wait-Serial 'EDITOR NEW'
        Send-Keys 's a m p l e f2' 'EDITOR SAVE AS'
        Wait-Serial 'FILE DIALOG WINDOW READY'
        Send-Keys 'd e s k t o p backslash m y s t e r y dot x y z ret' 'SAVED C:\Desktop\mystery.xyz'
        Send-Keys 'esc' 'WM CLOSE'
        Wait-Serial 'SHELL 800x600x32 TASKBAR'
        Start-Sleep -Milliseconds 150
        Screenshot 'icon-desktop-unknown'
        Send-Keys 'home ret' 'FILES GUI READY'
        Wait-Serial 'READY'
        Send-Keys 'd' 'OPEN C:\Desktop'
        Send-Keys 'end' 'SELECT mystery.xyz'
        Screenshot 'icon-files-unknown'
        Send-Keys 'ret' 'OPEN WITH C:\Desktop\mystery.xyz'
        Wait-Serial 'OPEN WITH READY'
        Send-Keys 'f2' 'ASSOCIATION SAVE OK'
        Wait-Serial 'EDIT C:\Desktop\mystery.xyz'
        Send-Keys 'esc' 'WM CLOSE'
        Wait-Serial 'READY'
        Screenshot 'icon-files-editor'
        # Change the same file type through Settings while Files remains open.
        Send-Keys 'f8' 'SETTINGS GUI READY'
        Wait-Serial 'SETTINGS PROVIDER GUI READY'
        Send-Keys 'f1' 'LOAD C:\OS\APPS\SETTINGS\TASKMGR.APP'
        Wait-Serial 'TASK LIST READY'
        Send-Keys 'tab' 'ASSOCIATIONS READY'
        Send-Keys 'f6 f6 f6' 'ASSOCIATION FILTER OTHER'
        Send-Keys 'ret' 'APPLICATION CHOOSER READY'
        Start-Sleep -Milliseconds 500
        Screenshot 'icon-application-chooser'
        Send-Keys 'down'
        Start-Sleep -Milliseconds 200
        Screenshot 'icon-application-choice'
        Send-Keys 'ret' 'ASSOCIATION SAVE OK'
        Send-Keys 'esc'
        Wait-Serial 'READY'
        Start-Sleep -Milliseconds 150
        Screenshot 'icon-files-photo'
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
        Screenshot 'icon-desktop-photo'
    }
    # Palette signatures of the shared Editor pencil and Photo Viewer sun.
    # Use only the icon cell, not the selected row's background or labels.
    Assert-IconColor 'icon-files-unknown' 190 235 25 30 0xf6b64e $false
    Assert-IconColor 'icon-files-editor' 190 235 25 30 0xf6b64e $true
    Assert-IconColor 'icon-files-photo' 190 235 25 30 0xffd56b $true
    Assert-IconColor 'icon-desktop-unknown' 36 251 44 44 0xffd56b $false
    Assert-IconColor 'icon-desktop-photo' 36 251 44 44 0xffd56b $true
    Invoke-Guest 'association-icons-reboot' {
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
        Screenshot 'icon-desktop-reboot'
    }
    Assert-IconColor 'icon-desktop-reboot' 36 251 44 44 0xffd56b $true
    Record-Result 'PASS association icons / unknown -> Editor -> Photo Viewer, open Files refresh, desktop and reboot pixels'
    return
}
if($env:OS_QEMU_ASSOC -eq '1') {
    Invoke-Guest 'association-change' {
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'ret' 'FILES GUI READY'
        Wait-Serial 'READY'
        Send-Keys 'down ret' 'OPEN D:\'
        Start-Sleep -Milliseconds 500
        Send-Keys 'home ret' 'OPEN D:\Apps'
        Send-Keys 'f5' 'CLIPBOARD D:\Apps\Photo.app'
        Send-Keys 'backspace backspace home ret' 'OPEN C:\'
        Send-Keys 'f6' 'COPY D:\Apps\Photo.app -> C:\Photo.app'
        Send-Keys 'f8' 'SETTINGS GUI READY'
        Wait-Serial 'SETTINGS PROVIDER GUI READY'
        Send-Keys 'f1' 'LOAD C:\OS\APPS\SETTINGS\TASKMGR.APP'
        Wait-Serial 'TASK LIST READY'
        Send-Keys 'tab' 'ASSOCIATIONS READY'
        Screenshot 'association-settings'
        # Exercise the real mouse targets of the 800x600 Settings page.
        Move-To 556 173
        Click-Left
        Wait-Serial 'ASSOCIATION FILTER TEXT'
        Move-To 720 459
        Click-Left
        Start-Sleep -Milliseconds 150
        Screenshot 'association-text-next'
        Move-To 449 173
        Click-Left
        Wait-Serial 'ASSOCIATION FILTER IMAGES'
        Screenshot 'association-images'
        Move-To 458 207
        Click-Left
        Send-Keys 'j p g ret'
        Screenshot 'association-search'
        Move-To 715 252
        Click-Left
        Wait-Serial 'APPLICATION CHOOSER READY'
        Start-Sleep -Milliseconds 200
        Screenshot 'association-chooser'
        Send-Keys 'f3'
        Start-Sleep -Milliseconds 200
        Screenshot 'association-browse'
        Send-Keys 'p h o t o dot a p p ret'
        Send-Keys 'ret' 'ASSOCIATION SAVE OK'
        Screenshot 'association-saved'
        Send-Keys 'esc'
        Start-Sleep -Milliseconds 350
        Send-Keys 'backspace down ret' 'OPEN D:\'
        Send-Keys 'end ret' 'OPEN D:\Photos'
        Send-Keys 'end ret' 'LOAD C:\Photo.app'
        Wait-Serial 'PHOTO OPEN D:\Photos\Wildflowers.jpg'
        Wait-Serial 'PHOTO VIEWER READY'
        Screenshot 'association-relocated'
        Send-Keys 'esc' 'PHOTO VIEWER CLOSED'
    }
    $cfg=@(& "$root\tools\verify-system.ps1" -Directory $directory -Guest $guest)
    if(($cfg|Where-Object {$_ -like 'ASSOCIATION CONFIG *'}) -notmatch '\.JPG=C:\\Photo\.app'){throw 'Changed association missing on disk'}
    Invoke-Guest 'association-reboot' {
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'ret' 'FILES GUI READY'
        Wait-Serial 'READY'
        Send-Keys 'down ret' 'OPEN D:\'
        Send-Keys 'end ret' 'OPEN D:\Photos'
        Send-Keys 'end ret' 'LOAD C:\Photo.app'
        Wait-Serial 'PHOTO OPEN D:\Photos\Wildflowers.jpg'
        Wait-Serial 'PHOTO VIEWER READY'
        Send-Keys 'esc' 'PHOTO VIEWER CLOSED'
        Start-Sleep -Milliseconds 250
        Send-Keys 'f5' 'CLIPBOARD D:\Photos\Wildflowers.jpg'
        Send-Keys 'd' 'OPEN C:\Desktop'
        Send-Keys 'f6' 'COPY D:\Photos\Wildflowers.jpg -> C:\Desktop\Wildflowers.jpg'
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'end ret' 'LOAD C:\Photo.app'
        Wait-Serial 'PHOTO OPEN C:\Desktop\Wildflowers.jpg'
        Wait-Serial 'PHOTO VIEWER READY'
        Start-Sleep -Milliseconds 250
        Screenshot 'association-desktop'
        Assert-TaskSlots 'association-desktop' 1
        Send-Keys 'esc' 'PHOTO VIEWER CLOSED'
    }
    Invoke-Guest 'association-iso' {
        if((Read-Serial) -notmatch '(?m)^ASSOCIATION LOAD OK\r?$'){throw 'Association catalog not loaded from ISO session'}
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'ret' 'FILES GUI READY'
        Wait-Serial 'READY'
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
    } -cdBoot
    Record-Result 'PASS configurable file association, relocated executable, persistence after reboot, desktop dispatch and ISO boot'
    return
}
if($env:OS_QEMU_FILE_DIALOG -eq '1') {
    Invoke-Guest 'file-dialog' {
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'home down ret' 'EDITOR GUI READY'
        Wait-Serial 'EDITOR NEW'
        Send-Keys 's a m p l e f2' 'EDITOR SAVE AS'
        Wait-Serial 'FILE DIALOG WINDOW READY'
        Start-Sleep -Milliseconds 200
        Screenshot 'file-dialog-save'
        Assert-TaskSlots 'file-dialog-save' 2
        # Clicking exposed owner cannot activate it while its modal is open.
        Move-To 70 102
        Click-Left
        Send-Keys 'm y s t e r y dot x y z ret' 'SAVED C:\mystery.xyz'
        Send-Keys 'f4' 'EDITOR SAVE AS'
        Wait-Serial 'FILE DIALOG WINDOW READY'
        Start-Sleep -Milliseconds 150
        # All drives list: double-click the actual drive row, not the sidebar.
        Move-To 140 177
        Click-Left
        Screenshot 'file-dialog-all-drives'
        Move-To 300 222
        Double-Click-Left
        Screenshot 'file-dialog-drive-d'
        Send-Keys 'd e m o dot l o g ret' 'SAVED D:\demo.log'
        Send-Keys 'f4' 'EDITOR SAVE AS'
        Wait-Serial 'FILE DIALOG WINDOW READY'
        Send-Keys 'ret ret' 'SAVED D:\demo.log'
        Send-Keys 'f3' 'EDITOR OPEN'
        Wait-Serial 'FILE DIALOG WINDOW READY'
        Send-Keys 'd e m o dot l o g ret' 'EDIT D:\demo.log'
        Send-Keys 'f3' 'EDITOR OPEN'
        Wait-Serial 'FILE DIALOG WINDOW READY'
        Send-Keys 'esc'; Wait-Serial 'MODAL COMPLETE owner=' -Prefix
        Send-Keys 'esc' 'WM CLOSE'
        Wait-Serial 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'home ret' 'FILES GUI READY'
        Wait-Serial 'READY'
        Send-Keys 'ret' 'OPEN C:\'
        Send-Keys 'end ret' 'OPEN WITH C:\mystery.xyz'
        Wait-Serial 'OPEN WITH READY'
        Start-Sleep -Milliseconds 200
        Screenshot 'open-with-once'
        Send-Keys 'ret' 'OPEN WITH ONCE C:\OS\Apps\editor.app'
        Wait-Serial 'EDIT C:\mystery.xyz'
        Send-Keys 'esc' 'WM CLOSE'
        Wait-Serial 'READY'
        Send-Keys 'end ret' 'OPEN WITH C:\mystery.xyz'
        Wait-Serial 'OPEN WITH READY'
        Send-Keys 'f2' 'ASSOCIATION SAVE OK'
        Wait-Serial 'OPEN WITH ALWAYS C:\OS\Apps\editor.app'
        Wait-Serial 'EDIT C:\mystery.xyz'
        Send-Keys 'esc' 'WM CLOSE'
        Wait-Serial 'READY'
        Send-Keys 'end ret' 'EDIT C:\mystery.xyz'
        Send-Keys 'esc' 'WM CLOSE'
        Wait-Serial 'READY'
        Send-Keys 'backspace down ret' 'OPEN D:\'
        Send-Keys 'home ret' 'OPEN D:\Apps'
        Send-Keys 'ret' 'LOAD D:\Apps\Photo.app'
        Wait-Serial 'PHOTO OPEN D:\Photos\Lake.bmp'
        Wait-Serial 'PHOTO VIEWER READY'
        Send-Keys 'f3' 'PHOTO FILE DIALOG'
        Wait-Serial 'FILE DIALOG WINDOW READY'
        Start-Sleep -Milliseconds 200
        Screenshot 'photo-file-dialog'
        Send-Keys 'down down ret' 'PHOTO OPEN D:\Photos\Mountain-lake.png'
        Send-Keys 'f3' 'PHOTO FILE DIALOG'
        Wait-Serial 'FILE DIALOG WINDOW READY'
        Send-Keys 'esc'; Wait-Serial 'MODAL COMPLETE owner=' -Prefix
        Send-Keys 'right' 'PHOTO OPEN D:\Photos\Wildflowers.jpg'
        Send-Keys 'esc' 'PHOTO VIEWER CLOSED'
    }
    $cfg=@(& "$root\tools\verify-system.ps1" -Directory $directory -Guest $guest)
    if(($cfg|Where-Object {$_ -like 'ASSOCIATION CONFIG *'}) -notmatch '\.XYZ=C:\\OS\\Apps\\editor\.app'){throw 'Open With Always association missing on disk'}
    Invoke-Guest 'file-dialog-reboot' {
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'home ret' 'FILES GUI READY'
        Wait-Serial 'READY'
        Send-Keys 'ret' 'OPEN C:\'
        Send-Keys 'end ret' 'EDIT C:\mystery.xyz'
        Send-Keys 'esc' 'WM CLOSE'
    }
    Record-Result 'PASS independent modal Open/Save, owner focus, drive double click, exFAT save/open, Open With once/always, persistence after reboot and photo dialog'
    return
}
if($env:OS_QEMU_PHOTO -eq '1') {
    Invoke-Guest 'portable-photo' {
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'ret' 'FILES GUI READY'
        Wait-Serial 'READY'
        Send-Keys 'down ret' 'OPEN D:\'
        Start-Sleep -Milliseconds 500
        Send-Keys 'home ret' 'OPEN D:\Apps'
        Send-Keys 'ret' 'LOAD D:\Apps\Photo.app'
        Wait-Serial 'PHOTO OPEN D:\Photos\Lake.bmp' 15
        Wait-Serial 'PHOTO VIEWER READY'
        Screenshot 'photo-bmp'
        Assert-TaskSlots 'photo-bmp' 2
        Send-Keys 'right' 'PHOTO OPEN D:\Photos\Mountain-lake.png'
        Start-Sleep -Milliseconds 250
        Screenshot 'photo-png'
        Send-Keys 'right' 'PHOTO OPEN D:\Photos\Wildflowers.jpg'
        Start-Sleep -Milliseconds 250
        Screenshot 'photo-jpeg'
        Send-Keys 'f11' 'PHOTO RESIZED'
        Start-Sleep -Milliseconds 250
        Screenshot 'photo-maximized'
        Send-Keys 'esc' 'PHOTO VIEWER CLOSED'
        Start-Sleep -Milliseconds 250
        Send-Keys 'f5' 'CLIPBOARD D:\Apps\Photo.app'
        Send-Keys 'backspace backspace home ret' 'OPEN C:\'
        Send-Keys 'f6' 'COPY D:\Apps\Photo.app -> C:\Photo.app'
        Send-Keys 'ret' 'LOAD C:\Photo.app'
        Wait-Serial 'PHOTO VIEWER READY' 15
        Screenshot 'photo-from-c'
        Send-Keys 'esc' 'PHOTO VIEWER CLOSED'
        Start-Sleep -Milliseconds 250
        Send-Keys 'backspace down ret' 'OPEN D:\'
        Send-Keys 'end ret' 'OPEN D:\Photos'
        Send-Keys 'end' 'SELECT Wildflowers.jpg'
        Send-Keys 'f11' 'FILES GUI MAXIMIZED'
        Start-Sleep -Milliseconds 150
        Screenshot 'photo-files'
        Move-To 220 182
        Double-Click-Left
        Wait-Serial 'FILES DOUBLE CLICK'
        Wait-Serial 'LOAD D:\Apps\Photo.app'
        Wait-Serial 'PHOTO OPEN D:\Photos\Wildflowers.jpg'
        Wait-Serial 'PHOTO VIEWER READY'
        Screenshot 'photo-associated'
        Send-Keys 'esc' 'PHOTO VIEWER CLOSED'
        Start-Sleep -Milliseconds 250
        # A relocated system executable is NOT a portable user application.
        Send-Keys 'backspace backspace home ret' 'OPEN C:\'
        Send-Keys 'home down down down ret' 'OPEN C:\OS'
        Send-Keys 'home down down down ret' 'OPEN C:\OS\Apps'
        Send-Keys 'home f5' 'CLIPBOARD C:\OS\Apps\files.app'
        Send-Keys 'backspace backspace backspace down ret' 'OPEN D:\'
        Send-Keys 'f6' 'COPY C:\OS\Apps\files.app -> D:\files.app'
        Send-Keys 'ret' 'USER APP FAILED D:\files.app'
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'esc' 'DESKTOP READY'
        $serial=Read-Serial
        if($serial -match 'PHOTO WINDOW ERROR|PHOTO DECODE REJECTED|USER FAULT|PANIC' -or
           [regex]::Matches($serial,'(?m)^PHOTO VIEWER READY\r?$').Count -ne 3){throw 'Photo viewer lifecycle failed'}
    }
    Record-Result 'PASS portable user app / exFAT and FAT32 launch, copied executable, all three image formats, window resize and image association'
    return
}
if($env:OS_QEMU_SETTINGS_MODULAR -eq '1') {
    $initialConfigs=@(& "$root\tools\verify-system.ps1" -Directory $directory -Guest $guest)
    $before=($initialConfigs | Where-Object {$_ -like 'SETTINGS CONFIG *'})
    Invoke-Guest 'settings-modular-text' {
        Send-Keys 'f8' 'SETTINGS CATALOG READY'
        Wait-Serial 'SETTINGS READY'
        Send-Keys 'down ret' 'LOAD C:\OS\APPS\SETTINGS\MOUSE.APP'
        Wait-Serial 'SETTINGS PROVIDER TEXT READY'
        Send-Keys '2' 'SETTINGS SAVE OK'
        Send-Keys 'esc'
        Start-Sleep -Milliseconds 300
        Send-Keys 'home ret' 'LOAD C:\OS\APPS\SETTINGS\DISPCFG.APP'
        Wait-Serial 'SETTINGS PROVIDER TEXT READY'
        Send-Keys 'esc'
        Start-Sleep -Milliseconds 300
        Send-Keys 'f1' 'LOAD C:\OS\APPS\SETTINGS\TASKMGR.APP'
        Wait-Serial 'TASK LIST READY'
        Wait-Serial 'TASK STATS REFRESH' 5
        Screenshot 'settings-taskmgr-text'
        Send-Keys 'esc'
        Start-Sleep -Milliseconds 300
        Send-Keys 'esc' 'READY'
        Send-Keys 'ret' 'OPEN C:\'
        Send-Keys 'home down down ret' 'OPEN C:\OS'
        Send-Keys 'home down down down ret' 'OPEN C:\OS\Apps'
        if(Test-PreSearchBuild $guest){Send-Keys 'end ret' 'OPEN C:\OS\Apps\Settings'}else{Send-Keys 'end up ret' 'OPEN C:\OS\Apps\Settings'}
        Send-Keys 'home ret' 'LOAD C:\OS\APPS\SETTINGS\DISPCFG.APP'
        Wait-Serial 'SETTINGS PROVIDER TEXT READY'
        Send-Keys 'esc' 'READY'
    }
    $textConfigs=@(& "$root\tools\verify-system.ps1" -Directory $directory -Guest $guest)
    $after=($textConfigs | Where-Object {$_ -like 'SETTINGS CONFIG *'})
    $keep={$_ -like 'PROVIDER CONFIG *' -and $_ -notlike 'PROVIDER CONFIG MOUSE.CFG *' -or $_ -like 'SETTINGS CATALOG *'}
    if(Compare-Object ($initialConfigs | Where-Object $keep) ($textConfigs | Where-Object $keep)){throw 'Mouse save modified another config file'}
    if($after -notmatch 'MouseSpeed=2' -or $before.Substring($before.IndexOf('[Section.')) -cne $after.Substring($after.IndexOf('[Section.'))){
        throw 'Settings catalog or saved mouse preference changed incorrectly'
    }
    Invoke-Guest 'settings-modular-gui' {
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'f8' 'SETTINGS GUI READY'
        Wait-Serial 'LOAD C:\OS\APPS\SETTINGS\DISPCFG.APP'
        Wait-Serial 'SETTINGS PROVIDER GUI READY'
        Screenshot 'settings-host-display'
        Assert-TaskSlots 'settings-host-display' 1
        Assert-SettingsSidebarIcons 'settings-host-display'
        Send-Keys 'f11'
        Start-Sleep -Milliseconds 200
        Screenshot 'settings-host-maximized'
        Assert-TaskSlots 'settings-host-maximized' 1
        Send-Keys 'f11'
        Start-Sleep -Milliseconds 200
        Send-Keys 'tab' 'LOAD C:\OS\APPS\SETTINGS\MOUSE.APP'
        Wait-Serial 'SETTINGS PROVIDER GUI READY'
        Send-Keys '2' 'SETTINGS SAVE OK'
        Screenshot 'settings-host-mouse'
        Assert-TaskSlots 'settings-host-mouse' 1
        # Mouse speed is now 1x. Locate the sidebar on the actual composed image.
        Add-Type -AssemblyName System.Drawing
        $bmp=[Drawing.Bitmap]::new("$directory\settings-host-mouse.png")
        $navX=-1;$navY=-1
        try {
            for($y=0;$y -lt $bmp.Height-240 -and $navX -lt 0;$y++){
                for($x=0;$x -lt $bmp.Width-150;$x++){
                    if(($bmp.GetPixel($x,$y).ToArgb() -band 0xffffff) -eq 0xdbe7ee){$navX=$x;$navY=$y;break}
                }
            }
        } finally {$bmp.Dispose()}
        if($navX -lt 0){throw 'Missing Settings sidebar'}
        Move-To ($navX+25) ($navY+12+2*35+10)
        Click-Left
        Wait-Serial 'LOAD C:\OS\APPS\SETTINGS\KEYBOARD.APP'
        Wait-Serial 'SETTINGS PROVIDER GUI READY'
        Screenshot 'settings-host-keyboard'
        Assert-TaskSlots 'settings-host-keyboard' 1
        Send-Keys 'tab' 'LOAD C:\OS\APPS\SETTINGS\SYSINFO.APP'
        Wait-Serial 'SETTINGS PROVIDER GUI READY'
        Screenshot 'settings-host-info'
        Assert-TaskSlots 'settings-host-info' 1
        Send-Keys 'f1' 'LOAD C:\OS\APPS\SETTINGS\TASKMGR.APP'
        Wait-Serial 'TASK LIST READY'
        Wait-Serial 'TASK STATS REFRESH' 5
        Screenshot 'settings-host-tasks'
        Assert-TaskSlots 'settings-host-tasks' 1
        # Tab reaches File types, Devices (ABI 29+), then wraps to Display.
        Send-Keys 'tab' 'LOAD C:\OS\APPS\SETTINGS\ASSOC.APP'
        Wait-Serial 'ASSOCIATIONS READY'
        if(!(Test-PreDeviceBuild $guest)){Send-Keys 'tab' 'LOAD C:\OS\APPS\SETTINGS\DEVICES.APP';Wait-Serial 'DEVICES READY'}
        if(!(Test-PreModuleBuild $guest 'POWER.APP' 33)){Send-Keys 'tab' 'POWER SETTINGS READY'}
        Send-Keys 'tab' 'LOAD C:\OS\APPS\SETTINGS\DISPCFG.APP'
        Wait-Serial 'SETTINGS PROVIDER GUI READY'
        Move-To ($navX+25) ($navY+12+4*35+10)
        Click-Left
        Wait-Serial 'LOAD C:\OS\APPS\SETTINGS\OTHER.APP'
        Wait-Serial 'SETTINGS PROVIDER GUI READY'
        Send-Keys '1' 'ACCENT CHANGED'
        Screenshot 'settings-host-other'
        Assert-TaskSlots 'settings-host-other' 1
        # A single WM open across all pages; only now close the Settings window.
        if([regex]::Matches((Read-Serial),'(?m)^WM OPEN\r?$').Count -ne 1){throw 'Embedded pages created extra windows'}
        Send-Keys 'esc' 'WM CLOSE'
        Wait-Serial 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'home ret' 'FILES GUI READY'
        Send-Keys 'ret' 'OPEN C:\'
        Send-Keys 'home down down ret' 'OPEN C:\OS'
        Send-Keys 'home down down down ret' 'OPEN C:\OS\Apps'
        if(Test-PreSearchBuild $guest){Send-Keys 'end ret' 'OPEN C:\OS\Apps\Settings'}else{Send-Keys 'end up ret' 'OPEN C:\OS\Apps\Settings'}
        Screenshot 'settings-provider-files'
        Assert-SettingsFileIcons 'settings-provider-files'
        Send-Keys 'home ret' 'LOAD C:\OS\APPS\SETTINGS\DISPCFG.APP'
        Wait-Serial 'SETTINGS PROVIDER GUI READY'
        Screenshot 'settings-direct-display'
        Assert-TaskSlots 'settings-direct-display' 2
        Assert-TaskIcons 'settings-direct-display' @(0xffca67,0x216d91)
        Send-Keys 'esc' 'WM CLOSE'
        Send-Keys 'esc' 'WM CLOSE'
        Wait-Serial 'SHELL 800x600x32 TASKBAR'
    }
    $finalConfigs=@(& "$root\tools\verify-system.ps1" -Directory $directory -Guest $guest)
    $lastCfg=($finalConfigs | Where-Object {$_ -like 'SETTINGS CONFIG *'})
    $keep={$_ -like 'PROVIDER CONFIG *' -and $_ -notlike 'PROVIDER CONFIG OTHER.CFG *' -or $_ -like 'SETTINGS CATALOG *'}
    if(Compare-Object ($initialConfigs | Where-Object $keep) ($finalConfigs | Where-Object $keep)){throw 'An unrelated config file changed'}
    if($lastCfg -notmatch 'Accent=1 MouseSpeed=1' -or $before.Substring($before.IndexOf('[Section.')) -cne $lastCfg.Substring($lastCfg.IndexOf('[Section.'))){
        throw 'Independent settings providers overwrote preferences or section registry'
    }
    Record-Result 'PASS hosted Settings / seven Ring 3 pages, one taskbar slot, sidebar, direct separate window, independent configs'
    return
}



if($env:OS_QEMU_STOCK_GROUP -eq 'uifx'){
    . "$PSScriptRoot\uifx-qemu.ps1"
    return
}
if($env:OS_QEMU_STOCK_GROUP -eq 'window-edges'){
    . "$PSScriptRoot\window-edges-qemu.ps1"
    return
}
if($env:OS_QEMU_STOCK_GROUP -eq 'themes'){
    . "$PSScriptRoot\themes-qemu.ps1"
    return
}
if($env:OS_QEMU_STOCK_GROUP -eq 'formats'){
    . "$PSScriptRoot\formats-qemu.ps1"
    return
}

# A selected group runs on a new private fixture; no skipped group reports PASS.
if($env:OS_QEMU_STOCK_GROUP -and $env:OS_QEMU_STOCK_GROUP -notin @('preferences','defaults','desktop','many-windows','compact-windows','display','clock','icons','associations','services','window-api','low-ram','ram-reserve','scheduler','ring3','task-manager','syscalls','memory','ipc','clipboard','clipboard-library','fileops','recursive-fileops','transfer-manager','recycle-manager','recycle-desktop','history-manager','drag-drop','file-properties','file-search','app-registry','launcher-grid','device-manager','acpi-power','hal','apic','smp','smp-kernel','smp-subsystems','smp-shared','smp-shared-lifetime','smp-ipc','smp-sync','smp-sync-lifetime','smp-vmm','smp-files','smp-cache','system-api','smp-budget','uefi','ahci','nvme','driver-manager','dynamic-loader','plug-and-play','usb-controller','uhci-driver','ohci-driver','ehci-driver','ehci-transfers','xhci-driver','xhci-transfers','usb-hub','usb-hid','usb-storage','usb-iso','usb-storage-multi','usb-storage-gui','partitions','context-menu','files-context','multi-selection','desktop-selection','selection-pages','applications','editor','editor-clipboard','editor-clipboard-large','clipboard-history','double-click','windows','cache','storage','desktop-folder','negative','pages')){throw "Unknown stock acceptance group"}
function Test-StockGroup([string]$name){ return (!$env:OS_QEMU_STOCK_GROUP -or $env:OS_QEMU_STOCK_GROUP -eq $name) }

function Test-SettingsPersistence {
    $directory=(New-Item -ItemType Directory -Path "$run\settings-persistence").FullName
    foreach ($f in 'C.img','D.img','.os-pair') { [IO.File]::Copy("$run\seed\$f","$directory\$f",$false) }
    Push-Location $directory
    try {
        Invoke-Guest 'settings-persist-text' {
            Send-Keys 'f8' 'SETTINGS READY'
            Send-Keys 'down down down down ret' 'SETTINGS PROVIDER TEXT READY'
            Send-Keys '1' 'ACCENT CHANGED'
            Send-Keys '5' 'STARTUP GRAPHICS'
            Send-Keys 'esc'; Wait-Serial 'TASK RESUME id=' -Prefix
            Send-Keys 'home down ret' 'SETTINGS PROVIDER TEXT READY'
            Send-Keys '2' 'SETTINGS SAVE OK'
            Send-Keys 'esc'; Wait-Serial 'TASK RESUME id=' -Prefix
            Send-Keys 'home ret' 'SETTINGS PROVIDER TEXT READY'
            Send-Keys '4' 'DISPLAY CHANGED'
            Screenshot 'settings-text-saved'
            Send-Keys 'esc'; Wait-Serial 'TASK RESUME id=' -Prefix
            Send-Keys 'esc' 'READY'
        }
        $saved=@(& "$root\tools\verify-system.ps1" -Directory $directory -Guest $guest)
        if (($saved -join "`n") -notmatch 'SETTINGS CONFIG Version=1 Accent=1 MouseSpeed=2 StartGraphics=1 Width=1024 Height=768 Format=1') { throw "Unexpected config: $saved" }
        if (([regex]::Matches((Get-Content 'settings-persist-text.log' -Raw),'SETTINGS SAVE OK')).Count -ne 4) { throw 'Wrong save count' }
        Invoke-Guest 'settings-persist-graphic' {
            Check-Desktop 'auto-graphic' 1024 768
            Send-Keys 'f8' 'SETTINGS GUI READY'
            Wait-Serial 'SETTINGS PROVIDER GUI READY'
            Send-Keys '4' 'DISPLAY CHANGED'
            Send-Keys 'tab' 'SETTINGS PROVIDER GUI READY'
            Screenshot 'restored-mouse'
            Send-Keys '2' 'SETTINGS SAVE OK'
            foreach($i in 1..3){Send-Keys 'tab' 'SETTINGS PROVIDER GUI READY'}
            Screenshot 'restored-other'
            Send-Keys '5' 'STARTUP TEXT'
            Send-Keys '1' 'ACCENT CHANGED'
            Send-Keys 'esc' 'SHELL 640x480x32 TASKBAR'
            Check-Desktop 'updated-mode' 640 480
        } -autoGui '1024x768x32'
        $saved=@(& "$root\tools\verify-system.ps1" -Directory $directory -Guest $guest)
        if (($saved -join "`n") -notmatch 'SETTINGS CONFIG Version=1 Accent=2 MouseSpeed=1 StartGraphics=0 Width=640 Height=480 Format=1') { throw "Unexpected config: $saved" }
        Invoke-Guest 'settings-persist-return-text' {
            if ((Read-Serial) -notmatch 'SETTINGS LOAD OK') { throw 'Settings not loaded' }
            Send-Keys 'f9' 'SHELL 640x480x32 TASKBAR'
            Check-Desktop 'restored-mode' 640 480
        }
        if ((Get-Content 'settings-persist-return-text.log' -Raw) -match 'SETTINGS SAVE OK') { throw 'Unnecessary config rewrite' }
        Record-Result 'PASS persistent preferences, automatic GUI boot and text boot restored across three boots'
    } finally { Pop-Location }
}
if(Test-StockGroup 'preferences'){
Test-SettingsPersistence
}
# Test the actual release default on a separately prepared production disk.
function Test-ReleaseDefaults {
    $leaf='fresh-'+[Guid]::NewGuid().ToString('N').Substring(0,12)
    New-SystemPair $build $run $leaf
    $directory=Join-Path $run $leaf
    Push-Location $directory
    try {
        $config=@(& "$root\tools\verify-system.ps1" -Directory $directory -Guest $guest)
        $expected='SETTINGS CATALOG '+((Get-Content -LiteralPath "$guest\SETTINGS.CFG" -Raw).Trim() -replace '\r?\n',' ')
        if($config -cnotcontains $expected){throw 'Release catalog differs from template'}
        foreach($name in 'display','mouse','keyboard','sysinfo','other','taskmgr'){
            $part='PROVIDER CONFIG '+$name.ToUpperInvariant()+'.CFG '+((Get-Content -LiteralPath "$guest\$name.cfg" -Raw).Trim() -replace '\r?\n',' ')
            if($config -cnotcontains $part){throw "Release $name config differs from template"}
        }
        $expected=($config | Where-Object {$_ -like 'SETTINGS CONFIG *'})
        if ($expected -notmatch 'StartGraphics=([01]) Width=(\d+) Height=(\d+) Format=([12])') { throw 'Invalid release profile' }
        $auto=[int]$Matches[1];$width=[int]$Matches[2];$height=[int]$Matches[3]
        $depth=if($Matches[4] -eq '1') {32} else {8}
        $mode="${width}x${height}x$depth"
        Invoke-Guest 'release-default-settings' {
            if (!$auto) { Send-Keys 'f9' "SHELL $mode TASKBAR" }
            Check-Desktop 'release-default-graphics' $width $height
            Send-Keys 'f8' 'SETTINGS GUI READY'
            Wait-Serial 'SETTINGS PROVIDER GUI READY'
            foreach($i in 1..4){Send-Keys 'tab' 'SETTINGS PROVIDER GUI READY'}
            Screenshot 'release-default-other'
            Send-Keys 'esc' "SHELL $mode TASKBAR"
        } -autoGui $(if($auto){$mode}else{''})
        if ((Get-Content 'release-default-settings.log' -Raw) -match 'SETTINGS SAVE OK') { throw 'Release configuration rewritten without changes' }
        Record-Result 'PASS release config template, selected boot mode, no unchanged settings writes'
    } finally { Pop-Location }
}
if(Test-StockGroup 'defaults'){
Test-ReleaseDefaults
}
if(Test-StockGroup 'desktop'){
Invoke-Guest 'desktop-multi' {
    Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
    Move-To 40 205
    Click-Left
    Start-Sleep -Milliseconds 650
    Screenshot 'desktop-single-click'
    Assert-TaskSlots 'desktop-single-click' 0
    Assert-DesktopSelection 'desktop-single-click' 2
    Click-Left
    Start-Sleep -Milliseconds 650
    Screenshot 'desktop-slow-click'
    Assert-TaskSlots 'desktop-slow-click' 0
    Double-Click-Left
    Wait-Serial 'DESKTOP DOUBLE CLICK'
    Wait-Serial 'SETTINGS GUI READY'
    Wait-Serial 'SETTINGS READY'
    Wait-Serial 'SETTINGS PROVIDER GUI READY'
    Start-Sleep -Milliseconds 300
    Screenshot 'projected-original'
    Assert-TaskSlots 'projected-original' 1
    $console=[Drawing.Bitmap]::new("$directory\projected-original.png")
    try {
        foreach($point in @(@(65,110,0xdbe7ee),@(85,90,0xdbe7ee),@(735,110,0xf4f7fa),@(85,505,0xdbe7ee))){
            if(($console.GetPixel($point[0],$point[1]).ToArgb() -band 0xffffff) -ne $point[2]){
                throw "Native Settings client has a mismatched background at $point"
            }
        }
    } finally {$console.Dispose()}
    Move-To 220 65
    Drag-Window 30 35 'WM MOVED'
    Screenshot 'projected-moved'
    Assert-TaskSlots 'projected-moved' 1
    Move-To 690 100
    Click-Left
    Wait-Serial 'WM MINIMIZE'
    Screenshot 'projected-minimized'
    Assert-TaskSlots 'projected-minimized' 1
    Move-To 150 581
    Click-Left
    Wait-Serial 'WM RESTORE'
    Screenshot 'projected-restored'
    # Verify the retained Settings client itself, not merely the title bar.
    $before=[Drawing.Bitmap]::new("$directory\projected-original.png")
    $moved=[Drawing.Bitmap]::new("$directory\projected-moved.png")
    $restored=[Drawing.Bitmap]::new("$directory\projected-restored.png")
    try {
        for($y=100;$y -lt 496;$y+=4) {
            for($x=81;$x -lt 719;$x+=4) {
                $rgb=$before.GetPixel($x,$y).ToArgb()
                if($rgb -ne $moved.GetPixel($x+30,$y+35).ToArgb() -or
                   $rgb -ne $restored.GetPixel($x+30,$y+35).ToArgb()) {
                    throw "Settings client changed during move/restore at ${x},${y}"
                }
            }
        }
    } finally {$before.Dispose();$moved.Dispose();$restored.Dispose()}
    Move-To 40 55
    Click-Left
    Start-Sleep -Milliseconds 650
    Screenshot 'desktop-single-click-files'
    Assert-TaskSlots 'desktop-single-click-files' 1
    Assert-DesktopSelection 'desktop-single-click-files' 0
    Double-Click-Left
    Wait-Serial 'DESKTOP DOUBLE CLICK'
    Wait-Serial 'FILES GUI READY'
    Wait-Serial 'READY'
    Screenshot 'desktop-files-open'
    Assert-TaskSlots 'desktop-files-open' 2
    Move-To 40 130
    Click-Left
    Start-Sleep -Milliseconds 650
    Screenshot 'desktop-single-click-editor'
    Assert-TaskSlots 'desktop-single-click-editor' 2
    Assert-DesktopSelection 'desktop-single-click-editor' 1
    Double-Click-Left
    Wait-Serial 'DESKTOP DOUBLE CLICK'
    Wait-Serial 'EDITOR GUI READY'
    Wait-Serial 'EDITOR NEW'
    Screenshot 'desktop-editor-open'
    Assert-TaskSlots 'desktop-editor-open' 3
    Assert-TaskIcons 'desktop-editor-open' @(0x41b7c1,0xffca67,0xf5faff)
    Move-To 150 581
    Click-Left
    Wait-Serial 'WM FOCUS'
    Send-Keys 'esc' 'WM CLOSE'
    Screenshot 'desktop-root-closed'
    Assert-TaskSlots 'desktop-root-closed' 2
    Send-Keys 'esc' 'WM CLOSE'
    Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'esc' 'DESKTOP READY'
}
Record-Result 'PASS independent desktop launch, native Settings move/minimize/restore and root exit'
}
if(Test-StockGroup 'many-windows'){
Invoke-Guest 'desktop-many-windows' {
    Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
    Move-To 40 55
    for($i=1;$i -le 16;++$i){
        Double-Click-Left
        Wait-Serial 'FILES GUI READY'
        Wait-Serial 'READY'
        Start-Sleep -Milliseconds 350
        Screenshot "desktop-many-$i"
        Assert-TaskSlots "desktop-many-$i" $i
        Assert-TaskIcons "desktop-many-$i" (@(0xffca67)*$i)
    }
    Move-To 80 580
    Click-Left
    Wait-Serial 'WM FOCUS'
    Send-Keys 'esc' 'WM CLOSE'
    Screenshot 'desktop-many-fifteen'
    Assert-TaskSlots 'desktop-many-fifteen' 15
    for($i=0; $i -lt 15;++$i){Send-Keys 'esc' 'WM CLOSE'}
    Wait-Serial 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'esc' 'DESKTOP READY'
}
Record-Result 'PASS sixteen simultaneously open Ring 3 apps, adaptive taskbar, focus and cleanup'
}
if(Test-StockGroup 'compact-windows'){
    $previousDirectory=$directory
    foreach($case in @(@{ram=64;n=16},@{ram=128;n=32})){
        $leaf='compact-'+$case.ram
        $pair="fresh-"+[Guid]::NewGuid().ToString("N").Substring(0,12)
        New-SystemPair $build $run $pair
        $directory=Join-Path $run $pair
        Push-Location -LiteralPath $directory
        try {
            Invoke-Guest $leaf {
                Send-Keys 'esc' 'DESKTOP READY'
                Send-Keys 'f9' 'SHELL 1600x900x32 TASKBAR'
                Check-Desktop 'compact-desktop' 1600 900
                Send-Keys 'home ret' 'FILES GUI READY'; Wait-Serial 'READY'
                Move-To 40 55
                for($i=2;$i -le $case.n;++$i){
                    Double-Click-Left
                    Wait-Serial 'FILES GUI READY' 15
                    Wait-Serial 'READY'
                    Start-Sleep -Milliseconds 180
                }
                Screenshot "compact-$($case.n)-open"
                Assert-TaskSlots "compact-$($case.n)-open" $case.n
                Assert-TaskIcons "compact-$($case.n)-open" (@(0xffca67)*$case.n)
                Move-To 65 880; Click-Left; Wait-Serial 'WM FOCUS'
                Send-Keys 'esc' 'WM CLOSE'
                for($i=1;$i -lt $case.n;++$i){Send-Keys 'esc' 'WM CLOSE'}
                Wait-Serial 'SHELL 1600x900x32 TASKBAR'
                Send-Keys 'home ret' 'FILES GUI READY'
                Send-Keys 'esc' 'SHELL 1600x900x32 TASKBAR'
            } -ramMiB $case.ram -temporary
            $serial=Get-Content "$leaf.log" -Raw
            $live=0;$peak=0
            foreach($line in $serial -split '\r?\n'){
                if($line -match '^TASK CREATE '){++$live;$peak=[Math]::Max($peak,$live)}
                if($line -match '^TASK EXIT '){--$live}
            }
            if($peak -lt ($case.n+3)){throw 'Expected concurrent application and service tasks'}
            Record-Result "PASS compact surfaces: $($case.n) simultaneous Files windows at 1600x900, $($case.ram) MiB, peak live tasks=$peak"
        } finally {Pop-Location}
    }
    $directory=$previousDirectory
}
if(Test-StockGroup 'display'){
Invoke-Guest 'settings-native-modes' {
    Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'f8' 'SETTINGS GUI READY'
    Wait-Serial 'SETTINGS PROVIDER GUI READY'
    Check-Desktop 'settings-display' 800 600
    Send-Keys 'tab' 'SETTINGS PROVIDER GUI READY'
    Screenshot 'settings-mouse'
    Send-Keys 'ret ret tab' 'SETTINGS PROVIDER GUI READY'
    Screenshot 'settings-keyboard'
    Send-Keys 'tab' 'SETTINGS PROVIDER GUI READY'
    Screenshot 'settings-system-info'
    Send-Keys 'tab' 'SETTINGS PROVIDER GUI READY'
    Screenshot 'settings-other'
    Send-Keys 'f1' 'TASK LIST READY'
    Screenshot 'settings-tasks'
    Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
    # With a second window alive, the requested mode is deferred, not destructive.
    Send-Keys 'ret' 'FILES GUI READY'
    Wait-Serial 'READY'
    Move-To 40 205
    Double-Click-Left
    Wait-Serial 'SETTINGS GUI READY'
    Wait-Serial 'SETTINGS PROVIDER GUI READY'
    Send-Keys 'right right right down'
    Screenshot 'settings-16-9'
    Send-Keys 'ret' 'DISPLAY CHANGED'
    Wait-Serial 'WM CLOSE'
    Check-Desktop 'settings-deferred-files' 800 600
    Assert-TaskSlots 'settings-deferred-files' 1
    Send-Keys 'esc' 'SHELL 1280x720x32 TASKBAR'
    Check-Desktop 'settings-1280x720' 1280 720
    Send-Keys 'f8' 'SETTINGS GUI READY'
    Wait-Serial 'SETTINGS PROVIDER GUI READY'
    Send-Keys 'right right right end ret' 'DISPLAY CHANGED'
    Wait-Serial 'SHELL 1920x1080x32 TASKBAR' 20
    Check-Desktop 'settings-fullhd' 1920 1080
    Send-Keys 'f8' 'SETTINGS GUI READY'
    Wait-Serial 'SETTINGS PROVIDER GUI READY'
    Send-Keys 'f1' 'TASK LIST READY'
    Screenshot 'settings-tasks-fullhd'
    Send-Keys 'esc' 'SHELL 1920x1080x32 TASKBAR'
    Send-Keys 'f8' 'SETTINGS GUI READY'
    Wait-Serial 'SETTINGS PROVIDER GUI READY'
    Send-Keys 'right right right right end ret' 'DISPLAY CHANGED'
    Wait-Serial 'SHELL 1680x1050x32 TASKBAR' 20
    Check-Desktop 'settings-16-10' 1680 1050
    Send-Keys 'f8' 'SETTINGS GUI READY'
    Wait-Serial 'SETTINGS READY'
    Send-Keys 'right right ret' 'DISPLAY CHANGED'
    Wait-Serial 'SHELL 1280x1024x32 TASKBAR' 20
    Check-Desktop 'settings-5-4' 1280 1024
    Send-Keys 'f6' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'esc' 'DESKTOP READY'
} -temporary
Record-Result 'PASS native Settings sections, aspect filters, deferred multiwindow switch, 16:9, 16:10, 5:4 and F6 fallback cycle'
}
if(Test-StockGroup 'clock'){
Invoke-Guest 'taskbar-clock' {
    Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
    if((Read-Serial) -notmatch '(?m)^TASKBAR CLOCK 12:34 27\.12\.2026\r?$'){throw 'RTC date/time missing'}
    Screenshot 'taskbar-clock-before'
    Assert-TaskSlots 'taskbar-clock-before' 0
    Wait-Serial 'TASKBAR CLOCK 12:35 27.12.2026' 25
    Screenshot 'taskbar-clock-after'
    Add-Type -AssemblyName System.Drawing
    $a=[Drawing.Bitmap]::new("$directory\taskbar-clock-before.png")
    $b=[Drawing.Bitmap]::new("$directory\taskbar-clock-after.png")
    try {
        $changed=0
        for($y=573;$y -lt 596;$y++){for($x=684;$x -lt 796;$x++){
            if($a.GetPixel($x,$y).ToArgb() -ne $b.GetPixel($x,$y).ToArgb()){$changed++}
        }}
        if(!$changed){throw 'Clock pixels did not update while idle'}
        if($b.GetPixel(17,576).ToArgb() -eq $b.GetPixel(1,576).ToArgb()){throw 'Start icon missing'}
    } finally {$a.Dispose();$b.Dispose()}
    Send-Keys 'esc' 'DESKTOP READY'
} -rtcBase '2026-12-27T12:34:50' -temporary
Record-Result 'PASS RTC clock changes autonomously while desktop is idle'
}
function Assert-Pixel([string]$name,[int]$x,[int]$y,[int]$rgb,[bool]$equal=$true) {
    Add-Type -AssemblyName System.Drawing
    $b=[Drawing.Bitmap]::new("$directory\$name.png")
    try {
        $actual=$b.GetPixel($x,$y).ToArgb() -band 0xffffff
        if(($actual -eq $rgb) -ne $equal){throw "Unexpected pixel in $name at ${x},${y}: $actual, expected $rgb (equal=$equal)"}
    } finally {$b.Dispose()}
}
# Filesystem events and compositor publication are asynchronous. Wait for the
# actual icon pixel, then take the named screenshot; retain the same assertion.
function Wait-IconPixel([string]$name,[int]$x,[int]$y,[int]$rgb,[bool]$equal=$true) {
    Add-Type -AssemblyName System.Drawing
    $end=[DateTime]::UtcNow.AddSeconds(6)
    do {
        Screenshot $name
        $b=[Drawing.Bitmap]::new("$directory\$name.png")
        try { $actual=$b.GetPixel($x,$y).ToArgb() -band 0xffffff } finally {$b.Dispose()}
        if(($actual -eq $rgb) -eq $equal){return}
        Start-Sleep -Milliseconds 100
    } while([DateTime]::UtcNow -lt $end)
    throw "Desktop icon did not refresh: $name at ${x},${y}, actual=$actual expected=$rgb equal=$equal"
}
function Assert-FileIconColors([string]$name,[int[]]$colors) {
    Add-Type -AssemblyName System.Drawing
    $b=[Drawing.Bitmap]::new("$directory\$name.png")
    try {
        $found=@{}
        # The maximized Files list starts at x=139, with 22-pixel icons at x=146.
        for($y=119;$y -lt 532;++$y){for($x=146;$x -lt 168;++$x){$found[($b.GetPixel($x,$y).ToArgb() -band 0xffffff)]=$true}}
        foreach($rgb in $colors){if(!$found.ContainsKey($rgb)){throw "Missing file icon color $rgb in $name"}}
    } finally {$b.Dispose()}
}
function Assert-ShortcutPair([string]$program,[int]$programRow,[string]$shortcut,[int]$shortcutRow) {
    Add-Type -AssemblyName System.Drawing
    $a=[Drawing.Bitmap]::new("$directory\$program.png")
    $b=[Drawing.Bitmap]::new("$directory\$shortcut.png")
    try {
        # Maximized 800x600 Files: 26px list rows and a centered 22px icon.
        $ay=121+26*$programRow;$by=121+26*$shortcutRow;$matched=0
        for($y=0;$y -lt 22;++$y){for($x=0;$x -lt 22;++$x){
            if($x -lt 9 -and $y -ge 12){continue} # arrow overlay
            $rgb=$a.GetPixel(146+$x,$ay+$y).ToArgb() -band 0xffffff
            if($rgb -in 0xc5e1ec,0xe9f1f6,0xf4f8fb,0xffffff){continue}
            if(($b.GetPixel(146+$x,$by+$y).ToArgb() -band 0xffffff) -ne $rgb){throw "Shortcut target icon differs: $shortcut row $shortcutRow"}
            ++$matched
        }}
        if($matched -lt 10){throw "Missing target art on $shortcut row $shortcutRow"}
        if(($a.GetPixel(146,$ay+12).ToArgb() -band 0xffffff) -eq 0x274d76 -or
           ($b.GetPixel(146,$by+12).ToArgb() -band 0xffffff) -ne 0x274d76 -or
           ($b.GetPixel(147,$by+13).ToArgb() -band 0xffffff) -ne 0xe5f3ff){throw "Missing or unexpected shortcut arrow: $shortcut row $shortcutRow"}
    } finally {$a.Dispose();$b.Dispose()}
}
if(Test-StockGroup 'icons'){
Invoke-Guest 'desktop-live-icons' {
    Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'f7' 'OPEN C:\DESKTOP'
    Wait-Serial 'READY'
    Move-To 780 545
    Screenshot 'desktop-live-before'
    Assert-TaskSlots 'desktop-live-before' 1
    for($i=0;$i -lt 3;++$i){
        Assert-Pixel 'desktop-live-before' 36 (42+78*$i) 0x274d76
        Assert-Pixel 'desktop-live-before' 38 (44+78*$i) 0xe5f3ff
    }
    Assert-Pixel 'desktop-live-before' 42 272 0xffe39a $false
    Send-Keys 'f7' 'F7 input'
    Send-Keys 'l i v e ret' 'MKDIR C:\DESKTOP\live'
    Start-Sleep -Milliseconds 300
    Wait-IconPixel 'desktop-live-folder' 42 272 0xffe39a
    Assert-TaskSlots 'desktop-live-folder' 1
    # The new icon is interactive before the originating Files is closed.
    Move-To 45 276
    Double-Click-Left
    Wait-Serial 'DESKTOP DOUBLE CLICK'
    Wait-Serial 'OPEN C:\DESKTOP\live'
    Wait-Serial 'READY'
    Screenshot 'desktop-live-open-folder'
    Assert-TaskSlots 'desktop-live-open-folder' 2
    Send-Keys 'esc' 'WM CLOSE'
    Wait-Serial 'READY'
    Move-To 780 545
    if(Test-Path -LiteralPath "$guest\RECYCLE.APP"){
        Send-Keys 'end delete' 'DELETE CONFIRM'
        Send-Keys 'y' 'FILEOPS DELETE COMPLETE'
    } else {
        Send-Keys 'end delete' 'REMOVE CONFIRM C:\DESKTOP\live'
        Send-Keys 'y' 'REMOVED C:\DESKTOP\live'
    }
    Start-Sleep -Milliseconds 300
    Wait-IconPixel 'desktop-live-deleted' 42 272 0xffe39a $false
    Assert-TaskSlots 'desktop-live-deleted' 1
    Send-Keys 'backspace' 'OPEN C:\'
    Send-Keys 'home f5' 'CLIPBOARD C:\HELLO.TXT'
    Send-Keys 'd' 'OPEN C:\DESKTOP'
    Send-Keys 'f6' 'COPY C:\HELLO.TXT -> C:\DESKTOP\HELLO.TXT'
    Start-Sleep -Milliseconds 300
    Wait-IconPixel 'desktop-live-copied' 45 265 0xf5faff
    Assert-TaskSlots 'desktop-live-copied' 1
    if(Test-Path -LiteralPath "$guest\RECYCLE.APP"){
        Send-Keys 'delete' 'DELETE CONFIRM'
        Send-Keys 'y' 'FILEOPS DELETE COMPLETE'
    } else {
        Send-Keys 'delete' 'REMOVE CONFIRM C:\DESKTOP\HELLO.TXT'
        Send-Keys 'y' 'REMOVED C:\DESKTOP\HELLO.TXT'
    }
    Start-Sleep -Milliseconds 300
    Wait-IconPixel 'desktop-live-copy-removed' 45 265 0xf5faff $false
    Send-Keys 'f11' 'FILES GUI MAXIMIZED'
    Screenshot 'file-icons-shortcuts'
    Assert-FileIconColors 'file-icons-shortcuts' @(0x274d76,0xffe39a,0xf6b64e,0x2791a3)
    Send-Keys 'backspace' 'OPEN C:\'
    Send-Keys 'home down down'
    $selected=[regex]::Matches((Read-Serial),'(?im)^SELECT ([^\r\n]+)') | Select-Object -Last 1
    if(!$selected -or $selected.Groups[1].Value -ine 'OS'){Send-Keys 'down' 'SELECT OS'}
    Send-Keys 'ret' 'OPEN C:\OS'
    Start-Sleep -Milliseconds 250
    Screenshot 'file-icons-system'
    Assert-FileIconColors 'file-icons-system' @(0x2e4658,0xf5faff,0xffce6a)
    Send-Keys 'home down down ret' 'OPEN C:\OS\DRIVERS'
    Start-Sleep -Milliseconds 250
    Screenshot 'file-icons-drivers'
    Assert-FileIconColors 'file-icons-drivers' @(0x245a55)
    Send-Keys 'backspace' 'OPEN C:\OS'
    Send-Keys 'home down down down ret' 'OPEN C:\OS\APPS'
    Start-Sleep -Milliseconds 250
    Screenshot 'file-icons-applications'
    Assert-FileIconColors 'file-icons-applications' @(0xffe39a,0xf6b64e,0x2791a3)
    for($i=0;$i -lt 3;++$i){Assert-ShortcutPair 'file-icons-applications' $i 'file-icons-shortcuts' $i}
    # A differently named shortcut must still use its target's icon.
    Send-Keys 'home l' 'SHORTCUT INPUT'
    Send-Keys 'backspace backspace backspace backspace backspace a l i a s ret' 'SHORTCUT CREATED C:\DESKTOP\alias.LNK'
    Send-Keys 'd' 'OPEN C:\DESKTOP'
    foreach($event in 'OPEN C:\OS\Drivers','OPEN C:\OS\Apps','SHORTCUT CREATED C:\Desktop\alias.lnk','OPEN C:\Desktop') {
        if(![regex]::IsMatch((Read-Serial),'(?m)^'+[regex]::Escape($event)+'\r?$')) {throw "Stored filename case not preserved: $event"}
    }
    Start-Sleep -Milliseconds 250
    Screenshot 'file-icons-alias'
    Assert-ShortcutPair 'file-icons-applications' 0 'file-icons-alias' 3
    Send-Keys 'end ret' 'SHORTCUT OPEN FILES.APP'
    Wait-Serial 'FILES GUI READY'
    Wait-Serial 'READY'
    Screenshot 'file-icons-alias-open'
    Assert-TaskSlots 'file-icons-alias-open' 2
    Send-Keys 'esc' 'WM CLOSE'
    Wait-Serial 'READY'
    Send-Keys 'backspace' 'OPEN C:\'
    Send-Keys 'home down down'
    $selected=[regex]::Matches((Read-Serial),'(?im)^SELECT ([^\r\n]+)') | Select-Object -Last 1
    if(!$selected -or $selected.Groups[1].Value -ine 'OS'){Send-Keys 'down' 'SELECT OS'}
    Send-Keys 'ret' 'OPEN C:\OS'
    Send-Keys 'end up ret' 'OPEN C:\OS\LIBS'
    Start-Sleep -Milliseconds 250
    Screenshot 'file-icons-libraries'
    Assert-FileIconColors 'file-icons-libraries' @(0x7857a8)
    Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'esc' 'DESKTOP READY'
} -temporary
Record-Result 'PASS desktop live refresh / create, open, delete and copy without closing Files, distinct file-type and target shortcut icons'
}
if(Test-StockGroup 'associations'){
Invoke-Guest 'file-associations' {
    # The text file manager uses the same open policy as the graphical one.
    Send-Keys 'ret' 'OPEN C:\'
    Send-Keys 'down down ret' 'OPEN C:\OS'
    Send-Keys 'ret' 'OPEN UNSUPPORTED C:\OS\KERNEL.BIN'
    Send-Keys 'f3' 'OPEN UNSUPPORTED C:\OS\KERNEL.BIN'
    Send-Keys 'down f3' 'VIEW C:\OS\VERSION.TXT'
    Send-Keys 'esc' 'READY'
    Send-Keys 'down down down ret' 'OPEN C:\OS\SYSTEM'
    Send-Keys 'ret' 'EXEC BLOCKED C:\OS\SYSTEM\SHELL.APP'
    Send-Keys 'backspace down ret' 'OPEN C:\OS\TOOLS'
    Send-Keys 'ret' 'APP OPEN WORKER.APP'
    Wait-Serial 'READY'
    Send-Keys 'down down down' 'SELECT WINDOW.APP'
    Send-Keys 'ret' 'EXEC BLOCKED C:\OS\TOOLS\WINDOW.APP'
    Send-Keys 'down down ret' 'SYSCALL TEXT READY'
    Send-Keys 'esc' 'READY'
    Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'ret' 'FILES GUI READY'
    Wait-Serial 'READY'
    Send-Keys 'home down down down' 'SELECT WINDOW.APP'
    Send-Keys 'f3'; Screenshot 'protected-view'; Assert-TaskSlots 'protected-view' 1
    Send-Keys 'f4'; Screenshot 'protected-edit'; Assert-TaskSlots 'protected-edit' 1
    Send-Keys 'f11' 'FILES GUI MAXIMIZED'
    Move-To 220 210
    Double-Click-Left
    Wait-Serial 'FILES DOUBLE CLICK'
    Wait-Serial 'APP OPEN WINDOW.APP'
    Wait-Serial 'R3 WINDOW READY'
    Screenshot 'file-associations-window'
    Assert-TaskSlots 'file-associations-window' 2
    Send-Keys 'esc' 'R3 WINDOW CLOSED'
    Wait-Serial 'READY'
    Send-Keys 'down down ret' 'PROJECTED WINDOW OPEN'
    Wait-Serial 'SYSCALL TEXT READY'
    Screenshot 'file-associations-syscall'
    Assert-TaskSlots 'file-associations-syscall' 2
    Send-Keys 'esc' 'WM CLOSE'
    Wait-Serial 'READY'
    Send-Keys 'backspace up up ret' 'OPEN C:\OS\APPS'
    Send-Keys 'down ret' 'EDITOR NEW'
    Wait-Serial 'EDIT Untitled'
    Screenshot 'file-associations-editor'
    Assert-TaskSlots 'file-associations-editor' 2
    Send-Keys 'esc' 'WM CLOSE'
    Wait-Serial 'READY'
    Send-Keys 'up ret' 'FILES GUI READY'
    Wait-Serial 'READY'
    Screenshot 'file-associations-files'
    Assert-TaskSlots 'file-associations-files' 2
    Send-Keys 'esc' 'WM CLOSE'
    Wait-Serial 'READY'
    Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'esc' 'DESKTOP READY'
    if((Read-Serial) -match '(?m)^(VIEW|EDIT) .*\.(APP|BIN)\r?$'){throw 'Executable or binary was opened in Editor'}
} -temporary
Record-Result 'PASS file associations / text, native executable Windows, tool console, new Files and Editor, blocked components and binary files'
}
if($env:OS_QEMU_DESKTOP_SMOKE -eq '1'){return}
if(Test-StockGroup 'services'){
Test-ServiceFailure 'panel-fault' 'TASKBAR.APP'
Test-ServiceFailure 'display-timeout' 'DISPLAY.APP'
Test-ServiceFailure 'wm-fault' 'WINMGR.APP'
}
if(Test-StockGroup 'window-api'){
Invoke-Guest 'taskbar' {
    if((Read-Serial) -match '(?m)^TASK CREATE .* (?:TASKBAR|DISPLAY|WINMGR)\.APP\r?$|^LIB MAP .* slot=[23] '){throw 'Taskbar, GDI or GUI allocated in text mode'}
    Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
    Check-Halt $true
    $first=[regex]::Match((Read-Serial),'(?m)^TASK START id=(\d+) TASKBAR\.APP\r?$').Groups[1].Value
    if(!$first){throw 'Taskbar service did not start'}
    Send-Keys 'f8' 'SETTINGS READY'
    Send-Keys 'f1' 'TASK LIST READY'
    Screenshot 'taskbar-waiting'
    Check-Halt $true
    Start-Sleep -Milliseconds 300
    Check-Halt $true
    Send-Keys 'f5' 'TASK LIST READY'
    Screenshot 'taskbar-waiting-refresh'
    Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'f6' 'SHELL 1024x768x32 TASKBAR'
    Check-Halt $true
    if([regex]::Matches((Read-Serial),'(?m)^TASK START id=\d+ TASKBAR\.APP\r?$').Count -ne 1){
        throw 'Taskbar restarted on application handoff or display change'
    }
    Send-Keys 'esc' 'DESKTOP READY'
    if((Read-Serial) -notmatch "(?m)^PANEL EXIT pid=$first draw=\d+ hit=\d+\r?$"){
        throw 'Taskbar remained live after graphics exit'
    }
    Send-Keys 'f9' 'SHELL 1024x768x32 TASKBAR'
    Check-Halt $true
    $starts=[regex]::Matches((Read-Serial),'(?m)^TASK START id=(\d+) TASKBAR\.APP\r?$')
    if($starts.Count -ne 2 -or [int]$starts[1].Groups[1].Value -le [int]$first){throw 'Taskbar PID reused or missing'}
    Send-Keys 'esc' 'DESKTOP READY'
    Record-Result 'PASS Taskbar lifecycle / no text-mode task, HLT while waiting, same PID across modes, released on text, new PID on reentry'
} -ramMiB 3 -temporary
Invoke-Guest 'user-windows' {
    Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'ret' 'FILES GUI READY'
    Wait-Serial 'READY'
    Send-Keys 'f1' 'R3 WINDOW READY'
    Move-Pointer -100 -90
    Start-Sleep -Milliseconds 90
    Click-Left
    Wait-Serial 'R3 WINDOW CLICK'
    Screenshot 'user-window-sketch'
    Send-Keys 'f11' 'R3 WINDOW RESIZED'
    Send-Keys 'f11' 'R3 WINDOW RESIZED'
    Send-Keys 'b' 'R3 WINDOW BUSY'
    Send-Keys 'f12' 'WM FOCUS'
    Wait-Serial 'R3 WINDOW RESUMED'
    Send-Keys 'f1' 'R3 WINDOW READY'
    Screenshot 'user-window-pair'
    Send-Keys 'f3 f4' 'R3 WINDOW FAULT TEST'
    Wait-Serial 'WM CLOSE'
    Send-Keys 'esc' 'WM CLOSE'
    Send-Keys 'c' 'R3 WINDOW KEY'
    Send-Keys 'esc' 'R3 WINDOW CLOSED'
    Wait-Serial 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'esc' 'DESKTOP READY'
} -ramMiB 8
}
if(Test-StockGroup 'low-ram'){
Invoke-Guest 'irq-nmi' {} -nmi
Invoke-Guest 'ram-direct' {
    Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'ret' 'FILES GUI DIRECT'
    Wait-Serial 'READY'
    if((Read-Serial) -match '(?im)^(?:LOAD|MODULE ERROR) C:\\OS\\SYSTEM\\CLIPBRD\.APP'){throw 'Passive Files refresh launched Clipboard'}
} -ramMiB 2 -smallVideo
}
if((Test-StockGroup 'low-ram') -or (Test-StockGroup 'ram-reserve')){
Invoke-Guest 'ram-reserve' {
    # 3 MiB leaves just enough for an 800x600 window cache, but that would
    # starve Editor. Prefer direct drawing and test a real editable document.
    Send-Keys 'ret' 'OPEN C:\'
    Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'ret' 'FILES GUI DIRECT'
    Wait-Serial 'READY'
    Send-Keys 'ret' 'EDITOR GUI READY'
    Wait-Serial 'EDIT C:\HELLO.TXT'
    Send-Keys 'esc' 'MEM REUSE FILES.APP'
    Wait-Serial 'READY'
    for ($i=0;$i -lt 3;++$i) {
        Send-Keys 'ret' 'EDIT C:\HELLO.TXT'
        Send-Keys 'esc' 'READY'
    }
    # F10 inside a running child must release both stacks on the kernel stack.
    Send-Keys 'ret' 'EDIT C:\HELLO.TXT'
} -ramMiB 3 -smallVideo
}
if(Test-StockGroup 'scheduler'){
Invoke-Guest 'scheduler' {
    Send-Keys 'esc' 'DESKTOP READY'
    Send-Keys 'f4' 'TOOLS READY'
    Send-Keys 'ret' 'TOOL START WORKER.APP'
    Check-Halt $true
    Send-Keys 'ret' 'TOOL START WORKER.APP'
    Send-Keys 'esc' 'APPLICATIONS READY'
    Send-Keys 'ret ret' 'OPEN C:\'
    Send-Keys 'f8' 'SETTINGS READY'
    Send-Keys 'f1' 'TASK LIST READY'
    Send-Keys 'f5' 'TASK LIST READY'
    Screenshot 'scheduler-workers'
    Send-Keys 'esc'; Wait-Serial 'TASK RESUME id=' -Prefix
    Send-Keys 'esc' 'READY'
    Send-Keys 'ret' 'EDIT C:\HELLO.TXT'
    $timer=[Diagnostics.Stopwatch]::StartNew()
    do {
        if ([regex]::Matches((Read-Serial),'(?m)^WORKER END id=\d+ step=12\r?$').Count -eq 2) { break }
        Start-Sleep -Milliseconds 50
    } while ($timer.Elapsed.TotalSeconds -lt 15)
    if ([regex]::Matches((Read-Serial),'(?m)^WORKER END id=\d+ step=12\r?$').Count -ne 2) { throw 'Background tasks did not finish while Editor waited' }
    Send-Keys 'esc' 'READY'
    Send-Keys 'esc' 'DESKTOP READY'
    Send-Keys 'f4' 'TOOLS READY'
    Send-Keys 'ret' 'TOOL START WORKER.APP'
} -ramMiB 3
function Exercise-Preemption([int]$mode) {
    Send-Keys 'esc' 'DESKTOP READY'
    Send-Keys 'f4' 'TOOLS READY'
    Send-Keys 'down' 'TOOL SELECT CPU.APP'
    Send-Keys 'ret' 'TOOL START CPU.APP'
    Send-Keys 'ret' 'TOOL START CPU.APP'
    Send-Keys 'esc' 'APPLICATIONS READY'
    Send-Keys 'ret ret' 'OPEN C:\'
    Send-Keys 'f8' 'SETTINGS READY'
    Send-Keys 'f1' 'TASK LIST READY'
    Screenshot 'preempt-workers'
    Send-Keys 'esc'; Wait-Serial 'TASK RESUME id=' -Prefix
    Send-Keys 'esc' 'READY'
    Send-Keys 'ret' 'EDIT C:\HELLO.TXT'
    Send-Keys 'x esc' 'EDIT DISCARD?'
    Send-Keys 'y' 'READY'
    $timer=[Diagnostics.Stopwatch]::StartNew()
    do {
        if ([regex]::Matches((Read-Serial),'(?m)^CPU END id=\d+ step=8\r?$').Count -eq 2) { break }
        Start-Sleep -Milliseconds 40
    } while ($timer.Elapsed.TotalSeconds -lt 15)
    if ([regex]::Matches((Read-Serial),'(?m)^CPU END id=\d+ step=8\r?$').Count -ne 2) { throw 'CPU tasks failed to complete' }
    Send-Keys 'esc' 'DESKTOP READY'
    Send-Keys 'f4' 'TOOLS READY'
    Send-Keys 'down' 'TOOL SELECT CPU.APP'
    Send-Keys 'ret' 'TOOL START CPU.APP'
} 
Invoke-Guest 'preempt' { Exercise-Preemption 2 } -ramMiB 3
Invoke-Guest 'preempt-legacy' { Exercise-Preemption 1 } -ramMiB 3 -legacyCpu
if(Select-String -LiteralPath "$guest\version.txt" -Pattern 'Hardware Abstraction Layer: 1.0' -Quiet){
    Invoke-Guest 'preempt-pit' { Exercise-Preemption 1 } -ramMiB 3 -legacyCpu -noHpet -temporary
}
}
if(Test-StockGroup 'ring3'){
Invoke-Guest 'ring3' {
    Send-Keys 'esc' 'DESKTOP READY'
    Send-Keys 'f4' 'TOOLS READY'
    Send-Keys 'down' 'TOOL SELECT CPU.APP'
    Send-Keys 'ret' 'TOOL START CPU.APP'
    $cpu=[regex]::Match((Read-Serial),'(?m)^TASK CREATE id=(\d+) .* CPU\.APP\r?$').Groups[1].Value
    Send-Keys 'down' 'TOOL SELECT PROBE.APP'
    for ($i=0;$i -lt 4;++$i) {
        Send-Keys 'ret' 'TOOL START PROBE.APP'
        $uid=[int]$cpu+1+$i
        $timer=[Diagnostics.Stopwatch]::StartNew()
        do {
            if ((Read-Serial) -match "(?m)^TASK EXIT id=$uid PROBE\.APP\r?$") { break }
            Start-Sleep -Milliseconds 25
        } while ($timer.Elapsed.TotalSeconds -lt 8)
        if ((Read-Serial) -notmatch "(?m)^TASK EXIT id=$uid PROBE\.APP\r?$") { throw "User fault did not terminate task $uid" }
    }
    Send-Keys 'esc' 'APPLICATIONS READY'
    Send-Keys 'ret ret' 'OPEN C:\'
    Send-Keys 'ret' 'EDIT C:\HELLO.TXT'
    if ((Read-Serial) -notmatch "(?m)^CPU END id=$cpu step=8\r?$"){Wait-Serial "CPU END id=$cpu step=8" 12}
    Send-Keys 'esc' 'READY'
} -ramMiB 3
}
if(Test-StockGroup 'task-manager'){
Invoke-Guest 'task-manager' {
    Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'ret' 'FILES GUI READY'
    Wait-Serial 'READY'
    $pidText=[regex]::Matches((Read-Serial),'(?m)^TASK CREATE id=(\d+) .* FILES\.APP\r?$') | Select-Object -Last 1
    $target=$pidText.Groups[1].Value
    Move-To 40 205
    Double-Click-Left
    Wait-Serial 'SETTINGS GUI READY'
    Wait-Serial 'SETTINGS READY'
    Send-Keys 'f1' 'TASK LIST READY'
    Wait-Serial 'TASK STATS REFRESH'
    Screenshot 'task-manager-live'
    Send-Keys 'home delete' 'TASK LIST READY'
    Screenshot 'task-manager-confirm'
    Send-Keys 'ret'
    Wait-Serial "TASK TERMINATE id=$target FILES.APP"
    Wait-Serial "TASK EXIT id=$target FILES.APP"
    Wait-Serial 'TASK STATS REFRESH'
    Screenshot 'task-manager-after-end'
    Assert-TaskSlots 'task-manager-after-end' 1
    # The actual resident graphical services are visible but cannot be killed.
    Move-To 500 200
    Click-Left
    Wait-Serial 'TASK LIST READY'
    Send-Keys 'delete ret'
    Screenshot 'task-manager-graphical-system'
    if([regex]::Matches((Read-Serial),'(?m)^TASK TERMINATE id=\d+ \S+\r?$').Count -ne 1){throw 'System task was terminated'}
    Move-To 670 200
    Click-Left
    Wait-Serial 'TASK LIST READY'
    Screenshot 'task-manager-graphical-all'
    Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'esc' 'DESKTOP READY'
}
Record-Result 'PASS task manager / automatic refresh, confirmation, forced window termination and taskbar cleanup'
Invoke-Guest 'task-manager-text' {
    Send-Keys 'esc' 'DESKTOP READY'
    Send-Keys 'f4' 'TOOLS READY'
    Send-Keys 'down' 'TOOL SELECT CPU.APP'
    Send-Keys 'ret' 'TOOL START CPU.APP'
    $target=[regex]::Match((Read-Serial),'(?m)^TASK CREATE id=(\d+) .* CPU\.APP\r?$').Groups[1].Value
    Send-Keys 'esc' 'APPLICATIONS READY'
    Send-Keys 'end ret' 'SETTINGS READY'
    Send-Keys 'f1' 'TASK LIST READY'
    # CPU.APP is intentionally finite (four seconds). Do not spend a second
    # waiting for a periodic refresh before selecting the termination target.
    Screenshot 'task-manager-cpu-live'
    Send-Keys 'home delete'
    Screenshot 'task-manager-cpu-confirm'
    Send-Keys 'ret'
    Wait-Serial "TASK TERMINATE id=$target CPU.APP"
    Wait-Serial "TASK EXIT id=$target CPU.APP"
    Wait-Serial 'TASK STATS REFRESH'
    Start-Sleep -Milliseconds 100
    Screenshot 'task-manager-cpu-ended'
    Send-Keys 'tab delete'
    Screenshot 'task-manager-system-protected'
    Send-Keys 'tab'
    Screenshot 'task-manager-all'
    Send-Keys 'esc'; Wait-Serial 'TASK RESUME id=' -Prefix
    Send-Keys 'esc' 'DESKTOP READY'
}
Record-Result 'PASS Task Manager text / live CPU load, independent process termination, and protected system filter'
}
# Stage 3 standalone regression (not applicable to the frozen baseline).
if($env:OS_QEMU_STOCK_GROUP -eq 'memory'){
Invoke-Guest 'memory-fragmentation' {
    Send-Keys 'esc' 'DESKTOP READY'
    Send-Keys 'f4' 'TOOLS READY'
    Send-Keys 'end' 'TOOL SELECT IPC.APP'
    Send-Keys 'up' 'TOOL SELECT SYSCALL.APP'
    Send-Keys 'ret' 'SYSCALL TEXT READY'
    Send-Keys 'm' 'MEM PRESSURE PASS'
    $seen=Read-Serial
    foreach($marker in 'MEM META pages=','VMM ALIAS PASS','MEM 300 BLOCKS PASS','MEM SCATTER HEAP PASS','MEM SCATTER SHARED PASS','MEM SCATTER FAULT ARMED','MEM SCATTER FAULT RECLAIM PASS'){
        if(!$seen.Contains($marker)){throw "Missing Stage 3 memory evidence: $marker"}
    }
    Send-Keys 'esc' 'DESKTOP READY'
} -ramMiB 8
}

if((Test-StockGroup 'device-manager') -and !(Test-PreDeviceBuild $guest)){
    Invoke-Guest 'devices-text' {
        Send-Keys 'f8' 'SETTINGS CATALOG READY'
        Wait-Serial 'SETTINGS READY'
        Send-Keys $(if(Test-PreModuleBuild $guest 'POWER.APP' 33){'end ret'}else{'end up ret'}) 'LOAD C:\OS\APPS\SETTINGS\DEVICES.APP'
        Wait-Serial 'DEVICES READY'
        Screenshot 'devices-text-list'
        Send-Keys 'ret' 'DEVICE DETAILS READY'
        Screenshot 'devices-text-details'
        Send-Keys 'f5' 'DEVICES REFRESH'
        Send-Keys 'esc esc'
        Wait-Serial 'TASK RESUME id=' -Prefix
        Send-Keys 'esc' 'READY'
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f4' 'TOOLS READY'
        Send-Keys 'end' 'TOOL SELECT IPC.APP'
        Send-Keys 'up' 'TOOL SELECT SYSCALL.APP'
        Send-Keys 'ret' 'SYSCALL TEXT READY'
        Send-Keys 'd' 'DEVICE API PASS'
        if((Read-Serial) -notmatch 'DEVICE API ATA SLAVE READY' -or (Read-Serial) -match 'DEVICE API RTL8139 READY'){throw 'Incorrect dual-disk/no-NIC inventory'}
        if((Test-Path -LiteralPath "$guest\drivers.cfg") -and ((Read-Serial) -match '(?im)^LOAD C:\\OS\\DRIVERS\\RTL8139\.DRV' -or (Read-Serial) -notmatch 'DRIVER API PASS')){throw 'Unmatched NIC driver loaded or API probe missing'}
        Send-Keys 'esc' 'DESKTOP READY'
        if((Read-Serial) -notmatch '(?m)^DEVICE INVENTORY count=\d+' -or (Read-Serial) -match 'DEVICE INVENTORY INCOMPLETE'){throw 'Missing complete boot inventory'}
    }
    Invoke-Guest 'devices-gui-nic' {
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'f8' 'SETTINGS GUI READY'
        Wait-Serial 'LOAD C:\OS\APPS\SETTINGS\DISPCFG.APP'
        Wait-Serial 'SETTINGS PROVIDER GUI READY'
        Send-Keys 'f1' 'LOAD C:\OS\APPS\SETTINGS\TASKMGR.APP'
        Wait-Serial 'TASK LIST READY'
        Send-Keys 'tab' 'LOAD C:\OS\APPS\SETTINGS\ASSOC.APP'
        Wait-Serial 'ASSOCIATIONS READY'
        Send-Keys 'tab' 'LOAD C:\OS\APPS\SETTINGS\DEVICES.APP'
        Wait-Serial 'DEVICES READY'
        Screenshot 'devices-gui-list'
        Assert-TaskSlots 'devices-gui-list' 1
        Send-Keys 'pgdn'
        Screenshot 'devices-gui-next-page'
        Send-Keys 'end ret' 'DEVICE DETAILS READY'
        Screenshot 'devices-gui-details'
        Send-Keys 'f5' 'DEVICES REFRESH'
        if(!(Test-PreModuleBuild $guest 'POWER.APP' 33)){Send-Keys 'tab' 'POWER SETTINGS READY'}
        Send-Keys 'tab' 'LOAD C:\OS\APPS\SETTINGS\DISPCFG.APP'
        Wait-Serial 'SETTINGS PROVIDER GUI READY'
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'home ret' 'FILES GUI READY'
        Send-Keys 'ret' 'OPEN C:\'
        Send-Keys 'home down down'
        $selected=[regex]::Matches((Read-Serial),'(?im)^SELECT ([^\r\n]+)') | Select-Object -Last 1
        if(!$selected -or $selected.Groups[1].Value -ine 'OS'){Send-Keys 'down' 'SELECT OS'}
        Send-Keys 'ret' 'OPEN C:\OS'
        Send-Keys 'home down down down ret' 'OPEN C:\OS\Apps'
        if(Test-PreSearchBuild $guest){Send-Keys 'end ret' 'OPEN C:\OS\Apps\Settings'}else{Send-Keys 'end up ret' 'OPEN C:\OS\Apps\Settings'}
        Send-Keys $(if(Test-PreModuleBuild $guest 'POWER.APP' 33){'end ret'}else{'end up ret'}) 'LOAD C:\OS\APPS\SETTINGS\DEVICES.APP'
        Wait-Serial 'DEVICES READY'
        Screenshot 'devices-direct-gui'
        Assert-TaskSlots 'devices-direct-gui' 2
        Send-Keys 'esc' 'WM CLOSE'
        Send-Keys 'esc' 'WM CLOSE'
        Wait-Serial 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f4' 'TOOLS READY'
        Send-Keys 'end' 'TOOL SELECT IPC.APP'
        Send-Keys 'up' 'TOOL SELECT SYSCALL.APP'
        Send-Keys 'ret' 'SYSCALL TEXT READY'
        Send-Keys 'd' 'DEVICE API PASS'
        if((Read-Serial) -notmatch 'DEVICE API RTL8139 READY' -or (Read-Serial) -match 'DEVICE API ATA SLAVE READY'){throw 'Incorrect single-disk/NIC inventory'}
        Send-Keys 'esc' 'DESKTOP READY'
    } -single $true -rtl8139
    Record-Result 'PASS Device Manager: text and hosted Ring 3 UI, PCI NIC, ATA configurations, live inventory refresh and clean shutdown'
}
if($env:OS_QEMU_STOCK_GROUP -eq 'driver-manager' -and !(Test-Path -LiteralPath "$guest\drivers.cfg")){throw 'Selected image predates Driver Manager'}
if($env:OS_QEMU_STOCK_GROUP -eq 'dynamic-loader'){
    function Check-ResidentPlacement {
        $serial=Read-Serial
        $k=[regex]::Match($serial,'(?m)^MEM KERNEL base=(\d+) bytes=(\d+)\r?$')
        if(!$k.Success -or [long]$k.Groups[1].Value -ne 1MB){throw 'Missing high kernel reservation'}
        $kernelBytes=[long]$k.Groups[2].Value
        if($env:OS_QEMU_LARGE_KERNEL -eq '1' -and $kernelBytes -le 224KB){throw 'Expected oversized kernel fixture'}
        $ranges=@()
        foreach($m in [regex]::Matches($serial,'(?m)^MEM RESIDENT (\S+) base=(\d+) bytes=(\d+)\r?$')){
            $name=$m.Groups[1].Value;$base=[long]$m.Groups[2].Value;$bytes=[long]$m.Groups[3].Value
            if($base -lt 1MB+$kernelBytes -or $base%4096 -or $bytes%4096 -or !$bytes){throw "Invalid resident placement $name"}
            foreach($r in $ranges){if($r.Name -eq $name -or ($base -lt $r.End -and $base+$bytes -gt $r.Base)){throw "Overlapping resident $name"}}
            $ranges+=@{Name=$name;Base=$base;End=$base+$bytes}
        }
        foreach($name in 'VGA.DRV','PS2.DRV','SPEAKER.DRV','RTL8139.DRV','CONIO.LIB','TUI.LIB'){
            if($name -notin $ranges.Name){throw "Missing resident $name"}
        }
        Record-Result "PASS kernel/resident placement: kernel=$kernelBytes bytes, $($ranges.Count) distinct allocated images"
    }
    Invoke-Guest 'dynamic-hdd' { Check-ResidentPlacement } -ramMiB 8 -legacyCpu -rtl8139 -temporary
    Invoke-Guest 'dynamic-iso' { Check-ResidentPlacement } -ramMiB 64 -cdBoot -rtl8139
    Record-Result 'PASS Dynamic Loader: BIOS HDD and ISO, Pentium II profile, relocated resident modules and clean shutdown'
}
if($env:OS_QEMU_STOCK_GROUP -eq 'ehci-transfers'){
    Invoke-Guest 'ehci-transfers' {
        $script:offset=0
        Wait-Serial 'EHCI DIAG BULK INQUIRY OK' 20
        Wait-Serial 'EHCI DIAG INTERRUPT WAIT' 10
        Invoke-Qmp 'input-send-event' @{events=@(@{type='abs';data=@{axis='x';value=10000}},@{type='abs';data=@{axis='y';value=12000}},@{type='btn';data=@{button='left';down=$true}})}
        Wait-Serial 'EHCI DIAG INTERRUPT REPORT OK' 10 -Prefix
        Wait-Serial 'EHCI DIAG INTERRUPT CANCEL OK' 10
        Invoke-Qmp 'input-send-event' @{events=@(@{type='btn';data=@{button='left';down=$false}})}
        if((Read-Serial) -match 'EHCI DIAG FAILED|USB ROOT PROBE FAILED'){throw 'EHCI data transfer test failed'}
        Record-Result 'PASS EHCI live high-speed bulk OUT/IN, short IN, BOT CSW, interrupt cancellation and periodic report'
    } -ehciDiagnostics -temporary
}
if($env:OS_QEMU_STOCK_GROUP -eq 'usb-iso'){
    & "$root\tools\usb-iso.ps1" -IsoPath "$guest\os.iso" -OutputImage "$directory\USB-XHCI.img"
    Invoke-Guest 'usb-iso-import' {
        $script:offset=0;Wait-Serial 'USB STORAGE MOUNT E' 45 -Prefix
        Send-Keys 'end ret' 'OPEN E:\'
        Send-Keys 'home f5' 'CLIPBOARD E:\BOOT.BIN'
        Send-Keys 'backspace home down ret' 'OPEN D:\'
        Send-Keys 'f6' 'COPY E:\BOOT.BIN -> D:\BOOT.BIN'
    } -storageProfile XHCI
    Record-Result 'PASS ISO import through emulated xHCI USB storage and guest Files copy'
}
if($env:OS_QEMU_STOCK_GROUP -eq 'partitions'){
    $fixtureTool="$build\x64\tests\Release\partition_checks.exe"
    $originalDirectory=$directory
    foreach($scheme in 'mbr','gpt'){
        $directory=(New-Item -ItemType Directory -Path "$run\partition-$scheme").FullName
        [IO.File]::Copy("$run\seed\C.img","$directory\C.img",$false)
        [IO.File]::Copy("$run\seed\D.img","$directory\D.img",$false)
        & $fixtureTool --image $scheme "$run\seed\D.img" "$directory\USB-XHCI.img"
        if($LASTEXITCODE){throw 'Partition fixture creation failed'}
        Push-Location -LiteralPath $directory
        try{
            Invoke-Guest "usb-$scheme" {
                $script:offset=0;Wait-Serial "USB PARTITION $($scheme.ToUpperInvariant()) OK" 45
                Wait-Serial 'USB STORAGE MOUNT E' 45 -Prefix
                Wait-Serial 'USB STORAGE MOUNT F' 45 -Prefix
                Send-Keys 'esc' 'DESKTOP READY'
                Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
                Send-Keys 'ret' 'FILES GUI READY'
                Wait-Serial 'DRIVE E: exFAT';Wait-Serial 'DRIVE F: exFAT'
                Screenshot "usb-$scheme-mounted"
                $script:offset=(Read-Serial).Length
                Invoke-Qmp 'device_del' @{id='usb-storage'}
                Wait-Serial 'USB STORAGE DETACH E' 30;Wait-Serial 'USB STORAGE DETACH F' 30
                Wait-Serial 'OPEN Drives' 15;Wait-Serial 'DRIVE D: exFAT'
                Screenshot "usb-$scheme-detached"
                $script:offset=(Read-Serial).Length
                Invoke-Qmp 'device_add' @{driver='usb-storage';id='usb-storage2';drive='usb-disk';bus='storagehost.0';port='1'}
                Wait-Serial 'USB STORAGE MOUNT E' 45 -Prefix;Wait-Serial 'USB STORAGE MOUNT F' 45 -Prefix
                Wait-Serial 'DRIVE F: exFAT' 20
                Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR';Send-Keys 'esc' 'DESKTOP READY'
            } -storageProfile XHCI -temporary
            Record-Result "PASS $scheme USB two independent volumes, hot unplug and remount"
        } finally{Pop-Location}
        $directory=(New-Item -ItemType Directory -Path "$run\partition-ide-$scheme").FullName
        [IO.File]::Copy("$run\seed\C.img","$directory\C.img",$false)
        & $fixtureTool --image $scheme "$run\seed\D.img" "$directory\D.img"
        if($LASTEXITCODE){throw 'IDE partition fixture creation failed'}
        Push-Location -LiteralPath $directory
        try{
            Invoke-Guest "ide-$scheme" {
                $script:offset=0;Wait-Serial "IDE PARTITION $($scheme.ToUpperInvariant()) OK" 30
                Wait-Serial 'MOUNT D exFAT';Wait-Serial 'MOUNT E exFAT'
                Wait-Serial 'DRIVE E: exFAT'
                Send-Keys 'end ret' 'OPEN E:\'
                Send-Keys 'backspace home ret' 'OPEN C:\'
                Send-Keys 'home f5' 'CLIPBOARD C:\HELLO.TXT'
                Send-Keys 'backspace end ret' 'OPEN E:\'
                Send-Keys 'f6' 'COPY C:\HELLO.TXT -> E:\HELLO.TXT'
                Send-Keys 'backspace home down ret' 'OPEN D:\'
                # D is the other partition of the same physical disk; the
                # copy must succeed without a replace prompt there too.
                Send-Keys 'f6' 'COPY C:\HELLO.TXT -> D:\HELLO.TXT'
                Send-Keys 'backspace' 'OPEN Drives'
            } -temporary
            Record-Result "PASS $scheme IDE two independent volumes"
        } finally{Pop-Location}
    }
    $directory=$originalDirectory
}
if($env:OS_QEMU_STOCK_GROUP -eq 'usb-storage-gui'){
    [IO.File]::Copy("$run\seed\D.img","$directory\USB-XHCI.img",$false)
    Invoke-Guest 'storage-gui' {
        $script:offset=0;Wait-Serial 'USB STORAGE MOUNT E' 45 -Prefix
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'ret' 'FILES GUI READY'
        Wait-Serial 'DRIVE E: exFAT'
        Wait-Serial 'READY'
        Screenshot 'usb-gui-mounted'
        $script:offset=(Read-Serial).Length
        Invoke-Qmp 'device_del' @{id='usb-storage'}
        Wait-Serial 'USB STORAGE DETACH E' 30
        Wait-Serial 'OPEN Drives' 15
        Wait-Serial 'DRIVE D: exFAT'
        Screenshot 'usb-gui-detached'
        $script:offset=(Read-Serial).Length
        Invoke-Qmp 'device_add' @{driver='usb-storage';id='usb-storage2';drive='usb-disk';bus='storagehost.0';port='1'}
        Wait-Serial 'USB STORAGE MOUNT E' 45 -Prefix
        Wait-Serial 'DRIVE E: exFAT' 15
        Screenshot 'usb-gui-remounted'
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'esc' 'DESKTOP READY'
        Record-Result 'PASS GUI Files live mount/unmount/remount without reopening Files'
    } -storageProfile 'XHCI' -temporary
}
if($env:OS_QEMU_STOCK_GROUP -eq 'usb-storage-multi'){
    [IO.File]::Copy("$run\seed\D.img","$directory\USB-XHCI.img",$false)
    [IO.File]::Copy("$run\seed\C.img","$directory\USB-RO.img",$false)
    $before=(Get-FileHash "$directory\USB-RO.img" -Algorithm SHA256).Hash
    Invoke-Guest 'storage-multi' {
        $script:offset=0;Wait-Serial 'USB STORAGE MOUNT E' 45 -Prefix
        Invoke-Qmp 'blockdev-add' @{driver='file';'node-name'='usb-ro-file';filename='USB-RO.img';'read-only'=$true}
        Invoke-Qmp 'blockdev-add' @{driver='raw';'node-name'='usb-ro';file='usb-ro-file';'read-only'=$true}
        Invoke-Qmp 'device_add' @{driver='usb-storage';id='usb-ro-device';drive='usb-ro';bus='storagehost.0';port='2'}
        Wait-Serial 'USB STORAGE MOUNT F' 45 -Prefix
        Send-Keys 'end ret' 'OPEN F:\'
        Send-Keys 'f7' 'F7 input'
        Send-Keys 't e s t ret' 'ERROR Write protected'
        Send-Keys 'home f5' 'CLIPBOARD F:\HELLO.TXT'
        Send-Keys 'backspace home down down ret' 'OPEN E:\'
        Send-Keys 'f6' 'COPY F:\HELLO.TXT -> E:\HELLO.TXT'
        Send-Keys 'backspace end ret' 'OPEN F:\'
        Send-Keys 'home down down ret' 'OPEN F:\OS'
        Send-Keys 'home down down down ret' 'OPEN F:\OS\Apps'
        Send-Keys 'home f5' 'CLIPBOARD F:\OS\Apps\files.app'
        Send-Keys 'backspace backspace backspace home down down ret' 'OPEN E:\'
        Send-Keys 'f6' 'COPY F:\OS\Apps\files.app -> E:\files.app'
        Send-Keys 'backspace' 'OPEN Drives'
        Screenshot 'storage-multi-drives'
        Record-Result 'PASS simultaneous E: exFAT writable and F: FAT32 read-only, read and rejected write'
    } -storageProfile 'XHCI' -temporary
    if((Get-FileHash "$directory\USB-RO.img" -Algorithm SHA256).Hash -ne $before){throw 'Read-only USB image changed'}
    & "$root\tests\verify-usb-image.ps1" "$directory\USB-XHCI.img"
    & "$root\tests\verify-usb-image.ps1" "$directory\USB-XHCI.img" -Name "files.app" -Reference "$guest\FILES.APP"
}
if($env:OS_QEMU_STOCK_GROUP -eq 'ahci'){
    if(!$Ahci){throw 'AHCI test requires vm.ps1 -Ahci'}
    Invoke-Guest 'ahci-copy' {
        $seen=Read-Serial
        if($seen -notmatch 'AHCI CONTROLLER READY' -or ([regex]::Matches($seen,'AHCI SATA DISK port=')).Count -ne 2 -or $seen -notmatch 'DRIVER AHCI.BOOT'){throw 'AHCI controller or disk missing'}
        if($gptBoot -and $seen -notmatch 'UEFI GPT SYSTEM PARTITION MATCH C'){throw 'GPT boot target was not selected by GUID'}
        Send-Keys 'home ret' 'OPEN C:\'
        Send-Keys 'home f5' 'CLIPBOARD C:\HELLO.TXT'
        Send-Keys 'backspace down ret' 'OPEN D:\'
        Send-Keys 'f6' 'COPY C:\HELLO.TXT -> D:\HELLO.TXT'
        Send-Keys 'backspace up ret' 'OPEN C:\'
        Send-Keys 'home down down'
        $selected=[regex]::Matches((Read-Serial),'(?im)^SELECT ([^\r\n]+)') | Select-Object -Last 1
        if(!$selected -or $selected.Groups[1].Value -ine 'OS'){Send-Keys 'down' 'SELECT OS'}
        Send-Keys 'ret' 'OPEN C:\OS'
        Send-Keys 'home down down down ret' 'OPEN C:\OS\APPS'
        Send-Keys 'home f5' 'CLIPBOARD C:\OS\APPS\FILES.APP'
        Send-Keys 'backspace backspace backspace down ret' 'OPEN D:\'
        Send-Keys 'f6' 'COPY C:\OS\APPS\FILES.APP -> D:\FILES.APP'
        Send-Keys 'esc' 'DESKTOP READY'
    } -ramMiB $(if($Uefi){128}else{64})
    $seen=[IO.File]::ReadAllText("$directory\ahci-copy.log")
    if($seen -notmatch 'AHCI SHUTDOWN OK' -or $seen -notmatch 'HAL EXIT clean' -or $seen -match 'AHCI COMMAND FAILED'){throw 'AHCI transfer or cleanup failure'}
    & "$root\tests\verify-usb-image.ps1" "$directory\D.img" | ForEach-Object {Record-Result $_}
    & "$root\tests\verify-usb-image.ps1" "$directory\D.img" -Name "files.app" -Reference "$guest\FILES.APP" | ForEach-Object {Record-Result $_}
    Record-Result 'PASS AHCI boot, two SATA disks, C to D copy, clean DMA shutdown'
}
if($env:OS_QEMU_STOCK_GROUP -eq 'nvme'){
    if(!$Nvme){throw 'NVME test requires vm.ps1 -Nvme'}
    Invoke-Guest 'nvme-copy' {
        $seen=Read-Serial
        if($seen -notmatch 'NVME CONTROLLER READY' -or ([regex]::Matches($seen,'NVME NAMESPACE id=')).Count -ne 2 -or $seen -notmatch 'DRIVER NVME.BOOT'){throw 'NVME controller or disk missing'}
        if($gptBoot -and $seen -notmatch 'UEFI GPT SYSTEM PARTITION MATCH C'){throw 'GPT boot target was not selected by GUID'}
        Send-Keys 'home ret' 'OPEN C:\'
        Send-Keys 'home f5' 'CLIPBOARD C:\HELLO.TXT'
        Send-Keys 'backspace down ret' 'OPEN D:\'
        Send-Keys 'f6' 'COPY C:\HELLO.TXT -> D:\HELLO.TXT'
        Send-Keys 'backspace up ret' 'OPEN C:\'
        Send-Keys 'home down down'
        $selected=[regex]::Matches((Read-Serial),'(?im)^SELECT ([^\r\n]+)') | Select-Object -Last 1
        if(!$selected -or $selected.Groups[1].Value -ine 'OS'){Send-Keys 'down' 'SELECT OS'}
        Send-Keys 'ret' 'OPEN C:\OS'
        Send-Keys 'home down down down ret' 'OPEN C:\OS\APPS'
        Send-Keys 'home f5' 'CLIPBOARD C:\OS\APPS\FILES.APP'
        Send-Keys 'backspace backspace backspace down ret' 'OPEN D:\'
        Send-Keys 'f6' 'COPY C:\OS\APPS\FILES.APP -> D:\FILES.APP'
        Send-Keys 'esc' 'DESKTOP READY'
    } -ramMiB $(if($Uefi){128}else{64})
    $seen=[IO.File]::ReadAllText("$directory\nvme-copy.log")
    if($seen -notmatch 'NVME SHUTDOWN OK' -or $seen -notmatch 'HAL EXIT clean' -or $seen -match 'NVME (QUEUE TIMEOUT|COMMAND ERROR)'){throw 'NVME transfer or cleanup failure'}
    & "$root\tests\verify-usb-image.ps1" "$directory\D.img" | ForEach-Object {Record-Result $_}
    & "$root\tests\verify-usb-image.ps1" "$directory\D.img" -Name "files.app" -Reference "$guest\FILES.APP" | ForEach-Object {Record-Result $_}
    Record-Result 'PASS NVME boot, two NVMe namespaces, C to D copy, clean DMA shutdown'
    Invoke-Guest 'nvme-single' {
        $seen=Read-Serial
        if(([regex]::Matches($seen,'NVME NAMESPACE id=')).Count -ne 1){throw 'Expected one namespace'}
        if($seen -notmatch 'NVME NAMESPACE id=1 '){throw 'Expected namespace 1'}
        Send-Keys 'home ret' 'OPEN C:\'
        Send-Keys 'home f3' 'VIEW C:\HELLO.TXT'
        Send-Keys 'esc esc' 'DESKTOP READY'
    } $true -ramMiB $(if($Uefi){128}else{64})
    $seen=[IO.File]::ReadAllText("$directory\nvme-single.log")
    if($seen -notmatch 'NVME SHUTDOWN OK' -or $seen -notmatch 'HAL EXIT clean'){throw 'Single namespace cleanup failed'}
    Record-Result 'PASS NVME single namespace, offline D, clean shutdown'
}
if($env:OS_QEMU_STOCK_GROUP -eq 'uefi'){
    if(!$Uefi){throw 'UEFI test requires vm.ps1 -Uefi'}
    Invoke-Guest 'uefi-hdd' {
        $seen=Read-Serial
        if($seen -notmatch 'HAL READY x86 UEFI' -or $seen -match 'BOOT x86 BIOS|HDD FAT32') {throw 'Wrong firmware path'}
        if($gptBoot -and $seen -notmatch 'UEFI GPT SYSTEM PARTITION MATCH C'){throw 'GPT boot target was not selected by GUID'}
        Send-Keys 'home ret' 'OPEN C:\'
        Send-Keys 'home f5' 'CLIPBOARD C:\HELLO.TXT'
        Send-Keys 'backspace down ret' 'OPEN D:\'
        Send-Keys 'f6' 'COPY C:\HELLO.TXT -> D:\HELLO.TXT'
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f9' 'SHELL 1600x900x32 TASKBAR'
        Check-Desktop 'uefi-gop' 1600 900
        Send-Keys 'f8' 'SETTINGS GUI READY'
        Wait-Serial 'SETTINGS PROVIDER GUI READY'
        Send-Keys 'f1' 'TASK LIST READY'
        Wait-Serial 'TASK STATS REFRESH' 10
        Screenshot 'uefi-task-manager'
        Send-Keys 'esc' 'SHELL 1600x900x32 TASKBAR'
    } -ramMiB 128
    $seen=[IO.File]::ReadAllText("$directory\uefi-hdd.log")
    if($seen -notmatch '(?m)^HAL EXIT clean\r?$' -or $seen -notmatch '(?m)^ACPI S5\r?$'){throw 'UEFI cleanup or ACPI shutdown failed'}
    Record-Result 'PASS UEFI HDD, shared IA-32 HAL, C/D copy, GOP GUI, Task Manager, clean ACPI shutdown'
}
if($env:OS_QEMU_STOCK_GROUP -eq 'smp-budget'){
    Invoke-Guest 'smp-budget' {
        $seen=Read-Serial
        $m=[regex]::Match($seen,'SMP READY detected=24 online=(\d+) ')
        if(!$m.Success -or [int]$m.Groups[1].Value -ge 24 -or [int]$m.Groups[1].Value -lt 2 -or $seen -notmatch 'SMP AP DEFERRED: RAM budget'){throw 'Low-RAM AP budget did not limit startup'}
        Send-Keys 'esc' 'DESKTOP READY'
    } -cpuCount 24 -ramMiB 3 -temporary
    $seen=[IO.File]::ReadAllText("$directory\smp-budget.log")
    if($seen -notmatch 'SMP EXIT online=1 ' -or $seen -notmatch 'MEM EXIT blocks=0'){throw 'Low-RAM AP cleanup failed'}
    Record-Result 'PASS SMP RAM budget, single BSP fallback for remaining APs, clean shutdown'
}
if($env:OS_QEMU_STOCK_GROUP -eq 'system-api'){
    if(Test-PreSystemLibBuild $guest){throw 'Selected build predates SYSTEM.LIB'}
    function Exercise-SystemApi {
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f4' 'TOOLS READY'
        Send-Keys 'end' 'TOOL SELECT IPC.APP'
        Send-Keys 'up' 'TOOL SELECT SYSCALL.APP'
        Send-Keys 'ret' 'SYSCALL TEXT READY'
        for($i=0;$i -lt 3;++$i){Send-Keys 'q';Wait-Serial 'SYSTEM API CHECK PASS' 15}
        Send-Keys 'esc' 'DESKTOP READY'
    }
    foreach($cpu in 1,2,4){
        $name="system-api-$cpu"
        Invoke-Guest $name {Exercise-SystemApi} -cpuCount $cpu -ramMiB 64 -temporary
        $seen=[IO.File]::ReadAllText("$directory\$name.log")
        if($seen -match 'SYSTEM API CHECK ERROR|SYSTEM WORKER ERROR|USER FAULT|PANIC' -or
            [regex]::Matches($seen,'(?m)^SYSTEM API CHECK PASS\r?$').Count -ne 3 -or
            [regex]::Matches($seen,'(?m)^SYSTEM WORKER READY\r?$').Count -ne 3 -or
            $seen -notmatch '(?m)^LIB MAP .* slot=5 .* users=2\r?$'){
            throw "SYSTEM.LIB compatibility/sharing failed: $name"
        }
        Record-Result "PASS Unified System API $name / version negotiation, status, memory, IPC, SHM, sync, process and shared library"
    }
}
if($env:OS_QEMU_STOCK_GROUP -eq 'smp-cache'){
    function Exercise-Cache {
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f4' 'TOOLS READY'
        Send-Keys 'end' 'TOOL SELECT IPC.APP'
        Send-Keys 'up' 'TOOL SELECT SYSCALL.APP'
        Send-Keys 'ret' 'SYSCALL TEXT READY'
        Send-Keys 'e';Wait-Serial 'FS CACHE CHECK PASS' 120
        Send-Keys 'esc' 'DESKTOP READY'
    }
    $profile=if($Ahci){'ahci'}else{'ide'}
    foreach($config in @(@(1,64),@(4,64),@(1,8))){
        $cores=$config[0];$ram=$config[1];$name="smp-cache-$profile-$cores-$ram"
        Invoke-Guest $name {Exercise-Cache} -cpuCount $cores -ramMiB $ram -temporary
        $seen=[IO.File]::ReadAllText("$directory\$name.log")
        $metric=[regex]::Match($seen,'(?m)^CACHE EXIT pages=(\d+) pins=(\d+) hits=(\d+) misses=(\d+) snapshots=(\d+) evictions=(\d+) invalidations=(\d+) peak=(\d+)\r?$')
        $ap=[regex]::Match($seen,'(?m)^FS CACHE remote=(\d+) active=(\d+)\r?$')
        $workers=[regex]::Match($seen,'(?m)^SMP CACHE ACTIVE peak=(\d+) active=(\d+)\r?$')
        if(!$metric.Success -or !$ap.Success -or !$workers.Success -or $metric.Groups[1].Value -ne '0' -or $metric.Groups[2].Value -ne '0' -or $ap.Groups[2].Value -ne '0' -or $workers.Groups[2].Value -ne '0' -or $seen -notmatch 'MEM EXIT blocks=0' -or [regex]::Matches($seen,'(?m)^FILEINFO VERIFY PASS\r?$').Count -ne 4){throw "Cache lifetime failure $name"}
        $wb=[regex]::Match($seen,'(?m)^WRITEBACK EXIT queued=(\d+) flushes=(\d+) failed=(\d+) active=(\d+)\r?$')
        if(!$wb.Success -or $wb.Groups[3].Value -ne '0' -or $wb.Groups[4].Value -ne '0'){throw "Write-back lifetime failure $name"}
        if($cores -eq 4 -and $ram -eq 64 -and ([int]$wb.Groups[1].Value -eq 0 -or [int]$wb.Groups[2].Value -eq 0)){throw "No staged write-back work $name"}
        if(($cores -eq 1 -or $ram -eq 8) -and $wb.Groups[1].Value -ne '0'){throw "Unexpected scoped write-back $name"}
        $snapshots=[int]$metric.Groups[5].Value;$remote=[int]$ap.Groups[1].Value;$peak=[int]$workers.Groups[1].Value
        if($ram -eq 64 -and ($snapshots -lt 100 -or [int]$metric.Groups[7].Value -eq 0)){throw "Cache hit/invalidation missing $name"}
        if($ram -eq 8 -and ([int]$metric.Groups[8].Value -ne 0 -or $snapshots -ne 0)){throw "Cache must yield to low RAM $name"}
        if($cores -eq 4 -and ($remote -eq 0 -or $peak -eq 0)){throw "Cache AP work missing $name"}
        if($cores -eq 1 -and $remote -ne 0){throw "Cache AP work on UP $name"}
        Record-Result "PASS cache $name snapshots=$snapshots remote=$remote apPeak=$peak peakPages=$($metric.Groups[8].Value) invalidations=$($metric.Groups[7].Value)"
    }
}
if($env:OS_QEMU_STOCK_GROUP -eq 'smp-files'){
    function Exercise-ConcurrentFiles {
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f4' 'TOOLS READY'
        Send-Keys 'end' 'TOOL SELECT IPC.APP'
        Send-Keys 'up' 'TOOL SELECT SYSCALL.APP'
        Send-Keys 'ret' 'SYSCALL TEXT READY'
        Send-Keys 'p';Wait-Serial 'FS CONCURRENT CHECK PASS' 120
        Send-Keys 'esc' 'DESKTOP READY'
    }
    $profile=if($Ahci){'ahci'}else{'ide'}
    foreach($cores in @(1,4)){
        $name="smp-files-$profile-$cores"
        # Physical-controller overlap must be tested with cold I/O, not
        # short cached copies. 16 MiB exercises the automatic no-cache policy.
        Invoke-Guest $name {Exercise-ConcurrentFiles} -cpuCount $cores -ramMiB 16 -temporary
        $seen=[IO.File]::ReadAllText("$directory\$name.log")
        $metric=[regex]::Match($seen,'(?m)^FS CONCURRENT peak=(\d+) remote=(\d+) fallback=(\d+) active=(\d+)\r?$')
        if($seen -notmatch '(?m)^CACHE EXIT pages=0 pins=0 hits=0 misses=\d+ snapshots=0 evictions=0 invalidations=0 peak=0\r?$'){throw "Physical I/O test unexpectedly used the cache: $name"}
        if(!$metric.Success -or $metric.Groups[4].Value -ne '0' -or $seen -notmatch 'MEM EXIT blocks=0' -or [regex]::Matches($seen,'(?m)^FILEINFO VERIFY PASS\r?$').Count -ne 2 -or $seen -match 'FILEINFO VERIFY ERROR|FS CONCURRENT CHECK ERROR|PANIC'){throw "Concurrent file lifetime failure: $name"}
        $peak=[int]$metric.Groups[1].Value;$remote=[int]$metric.Groups[2].Value
        if($cores -eq 1 -and $remote -ne 0){throw "UP used an AP: $name"}
        if($cores -gt 1 -and $remote -eq 0){throw "No AP storage execution: $name"}
        if($profile -eq 'ide' -and $peak -ne 1){throw "Shared IDE channel was not serialized: $name"}
        if($profile -eq 'ahci' -and $cores -gt 1 -and $peak -lt 2){throw "No overlap on independent AHCI ports: $name"}
        $active=[regex]::Match($seen,'(?m)^SMP STORAGE ACTIVE peak=(\d+) active=(\d+)\r?$')
        $jobs=0;foreach($m in [regex]::Matches($seen,'(?m)^SMP STORAGE id=\d+ jobs=(\d+)\r?$')){$jobs+=[int]$m.Groups[1].Value}
        if(!$active.Success -or $active.Groups[2].Value -ne '0' -or $jobs -ne $remote){throw "AP storage accounting mismatch: $name"}
        $apPeak=[int]$active.Groups[1].Value
        if(($cores -eq 1 -and $apPeak -ne 0) -or ($cores -gt 1 -and $apPeak -lt 1) -or ($profile -eq 'ide' -and $apPeak -gt 1)){throw "Invalid AP overlap: $name"}
        if($profile -eq 'ahci' -and $cores -gt 1 -and $apPeak -lt 2){throw "No simultaneous AP work: $name"}
        Record-Result "PASS Concurrent files $name peak=$peak remote=$remote apPeak=$apPeak"
    }
}
if($env:OS_QEMU_STOCK_GROUP -eq 'smp-vmm'){
    function Exercise-Vmm {
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f4' 'TOOLS READY'
        Send-Keys 'down' 'TOOL SELECT CPU.APP'
        for($i=0;$i -lt 4;++$i){Send-Keys 'ret' 'TOOL START CPU.APP'}
        Send-Keys 'end' 'TOOL SELECT IPC.APP'
        Send-Keys 'up' 'TOOL SELECT SYSCALL.APP'
        Send-Keys 'ret' 'SYSCALL TEXT READY'
        for($i=0;$i -lt 3;++$i){Send-Keys 'x';Wait-Serial 'VMM CONCURRENT CHECK PASS' 120}
        Send-Keys 'esc' 'DESKTOP READY'
    }
    Invoke-Guest 'smp-vmm-one' {Exercise-Vmm} -cpuCount 1 -ramMiB 64 -temporary
    Invoke-Guest 'smp-vmm-two' {Exercise-Vmm} -cpuCount 2 -ramMiB 64 -temporary
    Invoke-Guest 'smp-vmm-four' {Exercise-Vmm} -cpuCount 4 -ramMiB 64 -temporary
    Invoke-Guest 'smp-vmm-eight' {Exercise-Vmm} -cpuCount 8 -ramMiB 64 -temporary
    foreach($name in @('smp-vmm-one','smp-vmm-two','smp-vmm-four','smp-vmm-eight')){
        $seen=[IO.File]::ReadAllText("$directory\$name.log")
        $rows=[regex]::Matches($seen,'(?m)^SMP VMM id=(\d+) alloc=(\d+) free=(\d+) rejected=(\d+) deferred=(\d+) staleFaults=(\d+)\r?$')
        $metric=[regex]::Match($seen,'(?m)^VMM CONCURRENT transactions=(\d+) maxActive=(\d+)\r?$')
        $totals=@(0,0,0,0,0)
        foreach($row in $rows){for($j=0;$j -lt 5;++$j){$totals[$j]+=[int]$row.Groups[$j+2].Value}}
        if(!$metric.Success -or $seen -notmatch 'VMM EXIT live=0' -or $seen -notmatch 'MEM EXIT blocks=0'){throw "Missing VMM teardown evidence: $name"}
        if($name -eq 'smp-vmm-one'){
            if($rows.Count){throw 'Unexpected AP execution in UP scenario'}
        }elseif($totals -contains 0 -or [int]$metric.Groups[2].Value -lt 2){throw "No concurrent VMM evidence: $name totals=$totals peak=$($metric.Groups[2].Value)"}
        Record-Result "PASS Concurrent VMM $name AP alloc=$($totals[0]) free=$($totals[1]) rejected=$($totals[2]) deferred=$($totals[3]) staleFaults=$($totals[4]) peak=$($metric.Groups[2].Value)"
    }
}
if($env:OS_QEMU_STOCK_GROUP -in @('smp-subsystems','smp-shared','smp-ipc','smp-sync')){
    $rounds=if($env:OS_SMP_SUBSYSTEM_ROUNDS){[int]$env:OS_SMP_SUBSYSTEM_ROUNDS}else{3}
    if($rounds -lt 1 -or $rounds -gt 100){throw 'OS_SMP_SUBSYSTEM_ROUNDS must be between 1 and 100'}
    function Exercise-Subsystems {
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f4' 'TOOLS READY'
        Send-Keys 'down' 'TOOL SELECT CPU.APP'
        for($i=0;$i -lt 4;++$i){Send-Keys 'ret' 'TOOL START CPU.APP'}
        Send-Keys 'end' 'TOOL SELECT IPC.APP'
        Send-Keys 'up' 'TOOL SELECT SYSCALL.APP'
        Send-Keys 'ret' 'SYSCALL TEXT READY'
        for($i=0;$i -lt $rounds;++$i){Send-Keys 't';Wait-Serial 'CONCURRENT CHECK PASS' 45}
        Send-Keys 'esc' 'DESKTOP READY'
    }
    Invoke-Guest 'smp-subsystems-two' {Exercise-Subsystems} -cpuCount 2 -ramMiB 64 -temporary
    Invoke-Guest 'smp-subsystems-four' {Exercise-Subsystems} -cpuCount 4 -ramMiB 64 -temporary
    Invoke-Guest 'smp-subsystems-one' {Exercise-Subsystems} -cpuCount 1 -ramMiB 64 -temporary
    $cases=@('smp-subsystems-two','smp-subsystems-four','smp-subsystems-one')
    if($env:OS_QEMU_STOCK_GROUP -in @('smp-shared','smp-ipc','smp-sync')){
        Invoke-Guest 'smp-subsystems-eight' {Exercise-Subsystems} -cpuCount 8 -ramMiB 64 -temporary
        $cases+='smp-subsystems-eight'
    }
    foreach($name in $cases){
        $seen=[IO.File]::ReadAllText("$directory\$name.log")
        if($seen -match 'CONCURRENT (?:CHECK|PEER) ERROR|SMP FATAL|PANIC' -or
           [regex]::Matches($seen,'(?m)^CONCURRENT CHECK PASS\r?$').Count -ne $rounds -or
           [regex]::Matches($seen,'(?m)^CONCURRENT PEER PASS\r?$').Count -ne $rounds){throw "Concurrent workload failed: $name"}
        $rows=[regex]::Matches($seen,'(?m)^SMP SUBSYSTEMS id=(\d+) ipc=(\d+) shared=(\d+) sync=(\d+) memory=(\d+) fileWatch=(\d+)\r?$')
        $totals=@(0,0,0,0,0)
        foreach($row in $rows){for($j=0;$j -lt 5;++$j){$totals[$j]+=[int]$row.Groups[$j+2].Value}}
        if($name -ne 'smp-subsystems-one' -and $totals -contains 0){throw "No AP evidence for one or more subsystems: $name $totals"}
        if($name -eq 'smp-subsystems-one' -and $rows.Count){throw 'Unexpected AP execution in UP scenario'}
        if($env:OS_QEMU_STOCK_GROUP -in @('smp-shared','smp-ipc','smp-sync')){
            if([regex]::Matches($seen,'(?m)^SHARED CONCURRENT PASS\r?$').Count -ne 2*$rounds -or
               $seen -notmatch 'SHM EXIT objects=0 mappings=0 pages=0' -or
               $seen -notmatch 'MEM EXIT blocks=0'){throw "Shared lifecycle failure: $name"}
            $shmRows=[regex]::Matches($seen,'(?m)^SMP SHARED id=(\d+) create=(\d+) map=(\d+) unmap=(\d+) close=(\d+) revoke=(\d+) deferred=(\d+)\r?$')
            $shm=@(0,0,0,0,0,0)
            foreach($row in $shmRows){for($j=0;$j -lt 6;++$j){$shm[$j]+=[int]$row.Groups[$j+2].Value}}
            if($name -eq 'smp-subsystems-one'){if($shmRows.Count){throw 'Unexpected AP shared operations on UP'}}
            elseif(!$shm[0] -or !$shm[1] -or !$shm[2] -or !$shm[3] -or !$shm[4] -or !$shm[5]){
                throw "Missing AP successful shared operations or fallback: $name $shm"
            }
            Record-Result "PASS Concurrent SHM $name AP create=$($shm[0]) map=$($shm[1]) unmap=$($shm[2]) close=$($shm[3]) revoke=$($shm[4]) deferred=$($shm[5])"
        }
        if($env:OS_QEMU_STOCK_GROUP -eq 'smp-ipc'){
            if([regex]::Matches($seen,'(?m)^IPC CONCURRENT PASS\r?$').Count -ne 2*$rounds -or
               [regex]::Matches($seen,'(?m)^IPC REOPEN PASS\r?$').Count -ne $rounds -or
               $seen -notmatch 'IPC EXIT endpoints=0 queued=0' -or
               $seen -notmatch 'MEM EXIT blocks=0'){throw "IPC lifecycle failure: $name"}
            $ipcRows=[regex]::Matches($seen,'(?m)^SMP IPC id=(\d+) send=(\d+) receive=(\d+) reply=(\d+) readyWait=(\d+) deferred=(\d+)\r?$')
            $counts=@(0,0,0,0,0)
            foreach($row in $ipcRows){for($j=0;$j -lt 5;++$j){$counts[$j]+=[int]$row.Groups[$j+2].Value}}
            $parallel=[regex]::Match($seen,'(?m)^IPC CONCURRENT leases=(\d+) peak=(\d+) active=(\d+)\r?$')
            if(!$parallel.Success -or [int]$parallel.Groups[3].Value){throw "Leaked IPC queue lease: $name"}
            if($name -eq 'smp-subsystems-one'){
                if($ipcRows.Count -or [int]$parallel.Groups[1].Value){throw 'Unexpected SMP IPC operations on UP'}
            }elseif($counts -contains 0 -or [int]$parallel.Groups[1].Value -eq 0 -or [int]$parallel.Groups[2].Value -lt 2){
                throw "Missing successful AP send/receive/reply/ready wait or broker fallback: $name $counts"
            }
            Record-Result "PASS Concurrent IPC $name AP send=$($counts[0]) receive=$($counts[1]) reply=$($counts[2]) readyWait=$($counts[3]) deferred=$($counts[4]) peak=$($parallel.Groups[2].Value)"
        }
        if($env:OS_QEMU_STOCK_GROUP -eq 'smp-sync'){
            if([regex]::Matches($seen,'(?m)^SYNC CONCURRENT PASS\r?$').Count -ne 2*$rounds -or
               $seen -notmatch 'SYNC EXIT objects=0 waiters=0 held=0' -or
               $seen -notmatch 'MEM EXIT blocks=0'){throw "Sync lifecycle failure: $name"}
            $syncRows=[regex]::Matches($seen,'(?m)^SMP SYNC id=(\d+) wait=(\d+) signal=(\d+) readyWait=(\d+) wake=(\d+) deferred=(\d+)\r?$')
            $syncCounts=@(0,0,0,0,0)
            foreach($row in $syncRows){for($j=0;$j -lt 5;++$j){$syncCounts[$j]+=[int]$row.Groups[$j+2].Value}}
            $syncParallel=[regex]::Match($seen,'(?m)^SYNC CONCURRENT leases=(\d+) peak=(\d+) active=(\d+) pending=(\d+)\r?$')
            $syncIpi=[regex]::Match($seen,'(?m)^SMP SYNC IPI sent=(\d+) received=(\d+)\r?$')
            if(!$syncParallel.Success -or [int]$syncParallel.Groups[3].Value -or [int]$syncParallel.Groups[4].Value -or !$syncIpi.Success){throw "Leaked synchronization lease or wait record: $name"}
            if($name -eq 'smp-subsystems-one'){
                if($syncRows.Count -or [int]$syncParallel.Groups[1].Value -or [int]$syncIpi.Groups[1].Value){throw 'Unexpected AP sync operations on UP'}
            }elseif($syncCounts -contains 0 -or [int]$syncParallel.Groups[2].Value -lt 2 -or ![int]$syncIpi.Groups[1].Value -or ![int]$syncIpi.Groups[2].Value){
                throw "Missing AP concurrent wait/signal/handoff/fallback or wake IPI: $name $syncCounts"
            }
            Record-Result "PASS Concurrent Sync $name AP wait=$($syncCounts[0]) signal=$($syncCounts[1]) timedReady=$($syncCounts[2]) completions=$($syncCounts[3]) deferred=$($syncCounts[4]) peak=$($syncParallel.Groups[2].Value) IPI=$($syncIpi.Groups[2].Value)"
        }
        Record-Result "PASS Concurrent subsystems $name AP ipc=$($totals[0]) shared=$($totals[1]) sync=$($totals[2]) memory=$($totals[3]) fileWatch=$($totals[4])"
    }
}
if($env:OS_QEMU_STOCK_GROUP -in @('smp-shared','smp-shared-lifetime')){
    # The existing shared scenario checks the precise read-only #PF, ACL,
    # delayed collection and owner exit, now with a real AP scheduler.
    Invoke-Guest 'shared' {
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f4' 'TOOLS READY'
        Send-Keys 'end' 'TOOL SELECT IPC.APP'
        Send-Keys 'up' 'TOOL SELECT SYSCALL.APP'
        Send-Keys 'ret' 'SYSCALL TEXT READY'
        Send-Keys 'f7' 'SHM CHECK PASS'
        Send-Keys 'f8' 'SHM FAULT PASS'
        Send-Keys 'f9' 'SHM OWNER EXIT ARMED'
        Wait-Serial 'SHM OWNER EXIT PASS'
        Start-Sleep -Milliseconds 250
        Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'f4' 'SYSCALL GUI READY'
        Send-Keys 'f7' 'SHM CHECK PASS'
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'esc' 'DESKTOP READY'
    } -cpuCount 4 -ramMiB 64 -temporary
}
if($env:OS_QEMU_STOCK_GROUP -eq 'smp-kernel'){
    function Exercise-SmpKernel([int]$batches){
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f4' 'TOOLS READY'
        Send-Keys 'down' 'TOOL SELECT CPU.APP'
        for($batch=0;$batch -lt $batches;++$batch){
            for($i=0;$i -lt 6;++$i){Send-Keys 'ret' 'TOOL START CPU.APP'}
            Send-Keys 'down' 'TOOL SELECT PROBE.APP'
            for($i=0;$i -lt 4;++$i){Send-Keys 'ret' 'TOOL START PROBE.APP'}
            $cpuTarget=6*($batch+1);$probeTarget=4*($batch+1)
            $watch=[Diagnostics.Stopwatch]::StartNew()
            do {
                $seen=Read-Serial
                if($seen -match 'CPU ERROR|USER PROBE ERROR|SMP FATAL|PANIC'){throw 'SMP kernel stress failure'}
                $cpuDone=[regex]::Matches($seen,'(?m)^CPU END id=\d+ step=8\r?$').Count
                $probeDone=[regex]::Matches($seen,'(?m)^TASK EXIT id=\d+ PROBE\.APP\r?$').Count
                if($cpuDone -eq $cpuTarget -and $probeDone -eq $probeTarget){break}
                Start-Sleep -Milliseconds 50
            }while($watch.Elapsed.TotalSeconds -lt 25)
            if($cpuDone -ne $cpuTarget -or $probeDone -ne $probeTarget){throw "SMP stress progress batch $batch CPU=$cpuDone/$cpuTarget probe=$probeDone/$probeTarget"}
            Send-Keys 'up' 'TOOL SELECT CPU.APP'
        }
        Send-Keys 'esc' 'APPLICATIONS READY'
    }
    Invoke-Guest 'smp-kernel-two' {Exercise-SmpKernel 8} -cpuCount 2 -ramMiB 64 -temporary
    Invoke-Guest 'smp-kernel-four' {Exercise-SmpKernel 4} -cpuCount 4 -ramMiB 64 -temporary
    foreach($name in @('smp-kernel-two','smp-kernel-four')){
        $seen=[IO.File]::ReadAllText("$directory\$name.log")
        $rows=[regex]::Matches($seen,'(?m)^SMP KERNEL id=(\d+) local=(\d+) compute=(\d+) maxQueue=(\d+) stats=(\d+)\r?$')
        $local=0;$compute=0;$depth=0;$active=0;$stats=0
        foreach($r in $rows){$local+=[int]$r.Groups[2].Value;$compute+=[int]$r.Groups[3].Value;$stats+=[int]$r.Groups[5].Value;$depth=[Math]::Max($depth,[int]$r.Groups[4].Value);if([int]$r.Groups[2].Value -gt 0){++$active}}
        $faults=0;foreach($r in [regex]::Matches($seen,'(?m)^SMP CPU id=\d+ slices=\d+ timers=\d+ calls=\d+ faults=(\d+)')){$faults+=[int]$r.Groups[1].Value}
        if($local -lt 100 -or !$compute -or !$stats -or !$faults -or !$active -or ($name -eq 'smp-kernel-two' -and $depth -lt 2)) {throw "SMP kernel evidence missing: $name local=$local compute=$compute stats=$stats faults=$faults depth=$depth"}
        if($seen -notmatch 'MEM EXIT blocks=0' -or $seen -notmatch 'SMP EXIT online=1 '){throw 'SMP kernel teardown leak'}
        Record-Result "PASS SMP kernel $name local=$local compute=$compute stats=$stats AP faults=$faults maxQueue=$depth activeAP=$active"
    }
}
if($env:OS_QEMU_STOCK_GROUP -eq 'smp'){
    function Check-Smp([int]$count){
        $seen=Read-Serial
        if($seen -notmatch "SMP READY detected=$count online=$count(?: |\r|\n)"){throw "SMP expected $count online processors"}
        if($count -gt 1 -and $seen -notmatch "SMP PARALLEL PASS workers=$($count-1) lock=$($count*512)(?:\r|\n)"){throw 'AP parallel barrier failed'}
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f4' 'TOOLS READY'
        Send-Keys 'end' 'TOOL SELECT IPC.APP'
        Send-Keys 'up' 'TOOL SELECT SYSCALL.APP'
        Send-Keys 'ret' 'SYSCALL TEXT READY'
        Send-Keys 'u' 'SMP API PASS'
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f9' $(if($Uefi){'SHELL 1600x900x32 TASKBAR'}else{'SHELL 800x600x32 TASKBAR'})
        Move-Pointer 25 15
        Send-Keys 'f8' 'SETTINGS GUI READY'
        Wait-Serial 'SETTINGS PROVIDER GUI READY'
        Send-Keys 'f1' 'TASK LIST READY';Wait-Serial 'TASK STATS REFRESH'
        Send-Keys 'esc' $(if($Uefi){'SHELL 1600x900x32 TASKBAR'}else{'SHELL 800x600x32 TASKBAR'})
    }
    if($Uefi){Invoke-Guest 'smp-uefi4' {Check-Smp 4} -cpuCount 4 -ramMiB 128 -temporary;$names=@('smp-uefi4')}
    else {
        Invoke-Guest 'smp-one' {Check-Smp 1} -cpuCount 1 -temporary
        Invoke-Guest 'smp-two' {Check-Smp 2} -cpuCount 2 -temporary
        Invoke-Guest 'smp-four' {Check-Smp 4} -cpuCount 4 -temporary
        Invoke-Guest 'smp-eight' {Check-Smp 8} -cpuCount 8 -temporary
        Invoke-Guest 'smp-pic' {Check-Smp 1} -cpuCount 1 -noApicCpu -temporary
        $names=@('smp-one','smp-two','smp-four','smp-eight','smp-pic')
    }
    foreach($name in $names){$seen=[IO.File]::ReadAllText("$directory\$name.log");if($seen -notmatch 'SMP EXIT online=1 ' -or $seen -notmatch 'MEM EXIT blocks=0'){throw "AP shutdown or RAM leak $name"}}
    Record-Result 'PASS SMP topology, AP work barrier, Ring 3 compute offload, IPI, GUI and clean AP teardown'
}
if($env:OS_QEMU_STOCK_GROUP -eq 'apic'){
    function Check-Apic([bool]$enabled){
        $seen=Read-Serial
        $expected=if($enabled){'IRQ CONTROLLER APIC/IOAPIC'}else{'IRQ CONTROLLER PIC8259'}
        if(!$seen.Contains($expected)){throw "Wrong interrupt backend: expected $expected"}
        if($enabled -and $seen -notmatch 'IOAPIC ROUTE irq=0 gsi=2'){throw 'PIT source override missing'}
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f4' 'TOOLS READY'
        Send-Keys 'end' 'TOOL SELECT IPC.APP'
        Send-Keys 'up' 'TOOL SELECT SYSCALL.APP'
        Send-Keys 'ret' 'SYSCALL TEXT READY'
        Send-Keys 'd' 'DEVICE API PASS'
        $expectedDevice=if($enabled){'DEVICE API APIC READY'}else{'DEVICE API PIC READY'}
        if(!(Read-Serial).Contains($expectedDevice)){throw 'Incorrect interrupt controller inventory'}
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
        Move-Pointer 26 15;Start-Sleep -Milliseconds 200
        Send-Keys 'f8' 'SETTINGS GUI READY';Wait-Serial 'SETTINGS PROVIDER GUI READY'
        Send-Keys 'f1' 'TASK LIST READY';Wait-Serial 'TASK STATS REFRESH' 10
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
    }
    Invoke-Guest 'apic-bios' {Check-Apic $true} -temporary
    Invoke-Guest 'apic-pentium2' {Check-Apic $true} -legacyCpu -noHpet -ramMiB 16 -temporary
    Invoke-Guest 'pic-cpu' {Check-Apic $false} -noApicCpu -temporary
    Invoke-Guest 'pic-no-acpi' {Check-Apic $false} -noAcpi -noHpet -temporary
    foreach($name in 'apic-bios','apic-pentium2','pic-cpu','pic-no-acpi'){
        $seen=[IO.File]::ReadAllText("$directory\$name.log")
        if($seen -notmatch '(?m)^IRQ EXIT ticks=\d+ keyboard=\d+ mouse=[1-9]\d* .* unhandled=0\r?$'){throw "Mouse IRQ or clean shutdown missing: $name"}
    }
    Record-Result 'PASS APIC and PIC timer, PS/2 input, GUI and task statistics on four profiles'
}
if($env:OS_QEMU_STOCK_GROUP -eq 'hal'){
    Invoke-Guest 'hal-hpet' {
        $seen=Read-Serial
        if($seen -notmatch 'HAL CLOCK HPET periodFs=' -or $seen -notmatch 'HAL READY x86 BIOS'){throw 'HAL HPET backend not active'}
        Send-Keys 'home ret' 'OPEN C:\'
        Send-Keys 'home f5' 'CLIPBOARD C:\HELLO.TXT'
        Send-Keys 'backspace down ret' 'OPEN D:\'
        Send-Keys 'f6' 'COPY C:\HELLO.TXT -> D:\HELLO.TXT'
    } -temporary
    Invoke-Guest 'hal-pit' {
        $seen=Read-Serial
        if($seen -notmatch 'HAL CLOCK PIT fallback' -or $seen -match 'HAL CLOCK HPET'){throw 'HAL PIT backend not active'}
        Send-Keys 'home ret' 'OPEN C:\'
        Send-Keys 'home f5' 'CLIPBOARD C:\HELLO.TXT'
        Send-Keys 'backspace down ret' 'OPEN D:\'
        Send-Keys 'f6' 'COPY C:\HELLO.TXT -> D:\HELLO.TXT'
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'f8' 'SETTINGS GUI READY'
        Wait-Serial 'SETTINGS PROVIDER GUI READY'
        Send-Keys 'f1' 'TASK LIST READY'
        Wait-Serial 'TASK STATS REFRESH' 10
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
    } -noHpet -legacyCpu -ramMiB 16 -temporary
    Invoke-Guest 'hal-no-acpi' {
        if((Read-Serial) -notmatch 'HAL CLOCK PIT fallback'){throw 'Fallback without ACPI absent'}
    } -noHpet -noAcpi -ramMiB 8 -temporary
    foreach($name in 'hal-hpet','hal-pit','hal-no-acpi'){
        $seen=[IO.File]::ReadAllText("$directory\$name.log")
        if($seen -notmatch '(?m)^HAL EXIT clean\r?$'){throw "HAL cleanup failed: $name"}
    }
    Record-Result 'PASS HAL HPET and PIT fallback, legacy CPU, disk transfer, GUI, ACPI-less boot'
}
if($env:OS_QEMU_STOCK_GROUP -eq 'acpi-power'){
    Invoke-Guest 'acpi-shutdown' {
        Send-Keys 'f8' 'SETTINGS CATALOG READY';Wait-Serial 'SETTINGS READY'
        Send-Keys 'end ret' 'POWER SETTINGS READY'
        Screenshot 'power-text'
        Send-Keys 'f2 esc f2 f2'
    } -powerTransition -temporary
    if([IO.File]::ReadAllText("$directory\acpi-shutdown.log") -notmatch '(?m)^ACPI S5\r?$'){throw 'Missing firmware S5 evidence'}
    Invoke-Guest 'acpi-restart' {
        Send-Keys 'f8' 'SETTINGS CATALOG READY';Wait-Serial 'SETTINGS READY'
        Send-Keys 'end ret' 'POWER SETTINGS READY'
        Send-Keys 'f3 f3'
    } -powerTransition -temporary
    if([IO.File]::ReadAllText("$directory\acpi-restart.log") -notmatch '(?m)^ACPI RESET\r?$|^POWER legacy 8042 reset\r?$'){throw 'Missing reset evidence'}
    Invoke-Guest 'acpi-graphics' {
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'f8' 'SETTINGS GUI READY'
        Wait-Serial 'SETTINGS PROVIDER GUI READY'
        Send-Keys 'f1' 'TASK LIST READY'
        Send-Keys 'tab' 'ASSOCIATIONS READY'
        Send-Keys 'tab' 'DEVICES READY'
        Send-Keys 'tab' 'POWER SETTINGS READY'
        Screenshot 'power-graphics'
        Send-Keys 'tab' 'SETTINGS PROVIDER GUI READY'
        Send-Keys 'f1' 'TASK LIST READY'
        Send-Keys 'tab' 'ASSOCIATIONS READY'
        Send-Keys 'tab' 'DEVICES READY'
        Send-Keys 'tab' 'POWER SETTINGS READY'
        Send-Keys 'f2 f2'
    } -powerTransition -temporary
    Invoke-Guest 'acpi-absent' {} -noAcpi -temporary
    [IO.File]::Copy("$run\seed\D.img","$directory\USB-XHCI.img",$false)
    Invoke-Guest 'acpi-usb-shutdown' {
        $script:offset=0;Wait-Serial 'USB STORAGE MOUNT E' 45 -Prefix
        Send-Keys 'f8' 'SETTINGS CATALOG READY';Wait-Serial 'SETTINGS READY'
        Send-Keys 'end ret' 'POWER SETTINGS READY'
        Send-Keys 'f2 f2'
    } -storageProfile XHCI -powerTransition -temporary
    $usbPowerLog=[IO.File]::ReadAllText("$directory\acpi-usb-shutdown.log")
    if($usbPowerLog -notmatch '(?m)^SYNC E OK\r?$' -or $usbPowerLog -notmatch '(?m)^ACPI S5\r?$'){throw 'Missing USB sync before firmware power off'}
    Record-Result 'PASS USB E synchronized before ACPI shutdown'
    Record-Result 'PASS ACPI shutdown, restart, and safe halt without ACPI'
}
if($env:OS_QEMU_STOCK_GROUP -eq 'usb-storage'){
    $profiles=if($env:OS_QEMU_STORAGE_PROFILE){@($env:OS_QEMU_STORAGE_PROFILE)}else{@('UHCI','OHCI','EHCI','XHCI','XHCI-HUB')}
    foreach($profile in $profiles){
        [IO.File]::Copy("$run\seed\D.img","$directory\USB-$profile.img",$false)
        Invoke-Guest "storage-$profile" {
            $script:offset=0;Wait-Serial 'USB STORAGE MOUNT E' 45 -Prefix
            Send-Keys 'home ret' 'OPEN C:\'
            Send-Keys 'home f5' 'CLIPBOARD C:\HELLO.TXT'
            Send-Keys 'backspace end ret' 'OPEN E:\'
            Send-Keys 'f6' 'COPY C:\HELLO.TXT -> E:\HELLO.TXT'
            $script:offset=(Read-Serial).Length
            Invoke-Qmp 'device_del' @{id='usb-storage'}
            Wait-Serial 'USB STORAGE DETACH E' 30
            Send-Keys 'home' 'OPEN Drives'
            $port=if($profile -eq 'XHCI-HUB'){'1.1'}else{'1'}
            $script:offset=(Read-Serial).Length
            Invoke-Qmp 'device_add' @{driver='usb-storage';id='usb-storage2';drive='usb-disk';bus='storagehost.0';port=$port}
            Wait-Serial 'USB STORAGE MOUNT E' 45 -Prefix
            Send-Keys 'end ret' 'OPEN E:\'
            Send-Keys 'end f5' 'CLIPBOARD E:\HELLO.TXT'
            Send-Keys 'backspace home down ret' 'OPEN D:\'
            Send-Keys 'f6' 'COPY E:\HELLO.TXT -> D:\HELLO.TXT'
            $script:offset=(Read-Serial).Length
            Invoke-Qmp 'device_del' @{id='usb-storage2'}
            Wait-Serial 'USB STORAGE DETACH E' 30
            Record-Result "PASS $profile USB exFAT mount, copy to USB, detach, reconnect, copy from USB"
        } -storageProfile $profile -temporary
        & "$root\tests\verify-usb-image.ps1" "$directory\USB-$profile.img"
    }
}
if($env:OS_QEMU_STOCK_GROUP -eq 'usb-hid'){
    $profiles=if($env:OS_QEMU_HID_PROFILE){@($env:OS_QEMU_HID_PROFILE)}else{@('UHCI','OHCI','EHCI','XHCI','XHCI-HUB','USBONLY')}
    foreach($profile in $profiles){
        Invoke-Guest "hid-$profile" {
            # Default Files launch uses the USB keyboard, then GUI interaction
            # is tested through an independent Ring 3 window.
            $script:offset=0;Wait-Serial 'USB HID KEYBOARD REPORT OK' 15
            Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
            Send-Keys 'ret' 'FILES GUI READY';Wait-Serial 'READY'
            Send-Keys 'f1' 'R3 WINDOW READY'
            Move-Pointer -100 -90;Start-Sleep -Milliseconds 300
            Invoke-Qmp 'input-send-event' @{events=@(@{type='btn';data=@{button='left';down=$true}})}
            Start-Sleep -Milliseconds 300;Wait-Serial 'R3 WINDOW CLICK' 15
            Invoke-Qmp 'input-send-event' @{events=@(@{type='btn';data=@{button='left';down=$false}})}
            Start-Sleep -Milliseconds 300
            $script:offset=0;Wait-Serial 'USB HID MOUSE REPORT OK' 15
            Invoke-Qmp 'input-send-event' @{events=@(@{type='btn';data=@{button='wheel-up';down=$true}})};Start-Sleep -Milliseconds 120
            Invoke-Qmp 'input-send-event' @{events=@(@{type='btn';data=@{button='wheel-up';down=$false}})}
            Wait-Serial 'USB HID WHEEL REPORT OK' 15
            Send-Keys 'c' 'R3 WINDOW KEY'
            # Remove a mouse with a held button, then exercise a fresh click
            # from the re-enumerated mouse in the same Ring 3 window.
            Invoke-Qmp 'input-send-event' @{events=@(@{type='btn';data=@{button='left';down=$true}})}
            Start-Sleep -Milliseconds 250
            $script:offset=(Read-Serial).Length;Invoke-Qmp 'device_del' @{id='hid-mouse'}
            Wait-Serial 'USB DEVICE REMOVED id=' 20 -Prefix
            $mp=if($profile -in 'XHCI-HUB','USBONLY'){'1.2'}else{'2'}
            $mv=if($profile -eq 'EHCI'){2}else{1}
            $script:offset=(Read-Serial).Length;Invoke-Qmp 'device_add' @{driver='usb-mouse';id='hid-mouse2';bus='hidhost.0';port=$mp;usb_version=$mv}
            Wait-Serial 'USB HID MOUSE READY' 25
            Start-Sleep -Milliseconds 300
            $script:offset=(Read-Serial).Length
            Invoke-Qmp 'input-send-event' @{events=@(@{type='btn';data=@{button='left';down=$true}})}
            Wait-Serial 'R3 WINDOW CLICK' 15
            Invoke-Qmp 'input-send-event' @{events=@(@{type='btn';data=@{button='left';down=$false}})}
            Start-Sleep -Milliseconds 300
            Send-Keys 'esc' 'R3 WINDOW CLOSED'
            Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
            Send-Keys 'esc' 'DESKTOP READY'
            $script:offset=(Read-Serial).Length;Invoke-Qmp 'device_del' @{id='hid-kbd'}
            Wait-Serial 'USB DEVICE REMOVED id=' 20 -Prefix
            # QEMU routes subsequent key events to PS/2 after removing USB keyboard.
            if($profile -ne 'USBONLY'){Send-Keys 'down' 'APP SELECT EDITOR.APP'}
            $port=if($profile -in 'XHCI-HUB','USBONLY'){'1.1'}else{'1'}
            $version=if($profile -eq 'EHCI'){2}else{1}
            $script:offset=(Read-Serial).Length;Invoke-Qmp 'device_add' @{driver='usb-kbd';id='hid-kbd2';bus='hidhost.0';port=$port;usb_version=$version}
            Wait-Serial 'USB HID KEYBOARD READY' 25
            if($profile -eq 'USBONLY'){Send-Keys 'down' 'APP SELECT EDITOR.APP'}
            Send-Keys 'up' 'APP SELECT FILES.APP'
            Record-Result "PASS $profile USB keyboard launches applications, USB mouse clicks and wheel in Ring 3, mouse reconnect with held button, keyboard detach/reconnect and PS2 fallback when available"
        } -hidProfile $profile -temporary
    }
}
if($env:OS_QEMU_STOCK_GROUP -eq 'usb-hub'){
    function Check-HubTree([int]$mouseCount=1){
        $deadline=(Get-Date).AddSeconds(35)
        do{
            $s=Read-Serial
            if(([regex]::Matches($s,'USB HUB READY id=\d+ ports=\d+ depth=[12]')).Count -ge 2 -and
               ([regex]::Matches($s,'USB DEVICE READY id=\d+ parent=\d+ port=2 depth=3 class=3')).Count -ge $mouseCount -and
               $s -match 'USB DEVICE READY id=\d+ parent=\d+ port=2 depth=2 class=3' -and
               $s -match 'USB DEVICE READY id=\d+ parent=\d+ port=3 depth=2 class=8'){return}
            Start-Sleep -Milliseconds 100
        }while((Get-Date) -lt $deadline)
        throw 'USB nested hub detection did not complete'
    }
    foreach($profile in 'UHCI','OHCI','XHCI'){
        Invoke-Guest "hub-$profile" {
            Check-HubTree
            Invoke-Qmp 'device_del' @{id='child-mouse'}
            Wait-Serial 'USB DEVICE REMOVED id=' 15 -Prefix
            Invoke-Qmp 'device_add' @{driver='usb-mouse';id='child-mouse2';bus='hubhost.0';port='1.1.2'}
            Check-HubTree 2
            # Remove the nested hub with an attached mouse; both records must disappear.
            $s=Read-Serial
            $nested=[regex]::Match($s,'USB HUB READY id=(\d+) ports=\d+ depth=2').Groups[1].Value
            $mouse=[regex]::Matches($s,'USB DEVICE READY id=(\d+) parent=\d+ port=2 depth=3 class=3') | Select-Object -Last 1
            Invoke-Qmp 'device_del' @{id='hub2'}
            Wait-Serial "USB DEVICE REMOVED id=$($mouse.Groups[1].Value)" 20
            Wait-Serial "USB DEVICE REMOVED id=$nested" 20
            Send-Keys 'esc' 'DESKTOP READY'
            Send-Keys 'f4' 'TOOLS READY'
            Send-Keys 'end' 'TOOL SELECT IPC.APP'
            Send-Keys 'up' 'TOOL SELECT SYSCALL.APP'
            Send-Keys 'ret' 'SYSCALL TEXT READY'
            Send-Keys 'd' 'USB INVENTORY PASS'
            Wait-Serial 'DEVICE API PASS'
            Send-Keys 'esc' 'DESKTOP READY'
            Record-Result "PASS $profile recursive USB hubs, HID/storage class discovery, reconnect, subtree removal and inventory"
        } -hubProfile $profile -temporary
    }
}
if($env:OS_QEMU_STOCK_GROUP -eq 'xhci-transfers'){
    Invoke-Guest 'xhci-transfers' {
        $script:offset=0
        Wait-Serial 'XHCI DIAG CONTROL SHORT WRAP OK' 15
        Wait-Serial 'XHCI DIAG BULK INQUIRY OK' 15
        Wait-Serial 'XHCI DIAG INTERRUPT WAIT' 15
        Invoke-Qmp 'input-send-event' @{events=@(@{type='abs';data=@{axis='x';value=10000}},@{type='abs';data=@{axis='y';value=12000}},@{type='btn';data=@{button='left';down=$true}})}
        Wait-Serial 'XHCI DIAG INTERRUPT REPORT OK' 10 -Prefix
        Wait-Serial 'XHCI DIAG INTERRUPT CANCEL OK' 10
        Invoke-Qmp 'input-send-event' @{events=@(@{type='btn';data=@{button='left';down=$false}})}
        if((Read-Serial) -match 'XHCI DIAG FAILED|USB ROOT PROBE FAILED'){throw 'xHCI data transfer test failed'}
        Record-Result 'PASS xHCI SuperSpeed BOT INQUIRY, short IN and high-speed interrupt report/cancel'
    } -xhciDiagnostics -temporary
}
if($env:OS_QEMU_STOCK_GROUP -eq 'xhci-driver'){
    function Check-Xhci([int]$high=1){
        $deadline=(Get-Date).AddSeconds(20)
        do{
            $s=Read-Serial
            if($s -match 'USB ROOT PROBE FAILED|USB HCD STOP FAILED'){throw 'xHCI root probe failed'}
            if(([regex]::Matches($s,'USB ROOT DEVICE DESCRIPTOR OK .*speed=4 .*bytes=18 .*hcd=xHCI')).Count -ge $high -and
               $s -match 'USB ROOT DEVICE DESCRIPTOR OK .*speed=8 .*bytes=18 .*hcd=xHCI'){return}
            Start-Sleep -Milliseconds 100
        }while((Get-Date) -lt $deadline)
        throw 'xHCI high/SuperSpeed descriptor transfers timed out'
    }
    Invoke-Guest 'xhci-root' {
        Check-Xhci
        $mouse='xhci-mouse'
        for($i=1;$i -le 25;++$i){
            Invoke-Qmp 'device_del' @{id=$mouse}
            Start-Sleep -Milliseconds 250
            $mouse="xhci-mouse$i"
            Invoke-Qmp 'device_add' @{driver='usb-mouse';id=$mouse;usb_version=2;bus='xhci.0';port='1'}
            Check-Xhci ($i+1)
        }
        Record-Result 'PASS xHCI 25 reconnect cycles, command and event ring wrap'
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f4' 'TOOLS READY'
        Send-Keys 'end' 'TOOL SELECT IPC.APP'
        Send-Keys 'up' 'TOOL SELECT SYSCALL.APP'
        Send-Keys 'ret' 'SYSCALL TEXT READY'
        Send-Keys 'd' 'DEVICE API XHCI READY'
        Wait-Serial 'RESOURCE API PASS'
        Wait-Serial 'DEVICE API PASS'
        Send-Keys 'esc' 'DESKTOP READY'
        Record-Result 'PASS xHCI USB 2/3 descriptors, reconnect and Ring 3 resources'
    } -xhciDevices -temporary
    Invoke-Guest 'xhci-mixed' {
        Check-Xhci
        $deadline=(Get-Date).AddSeconds(20)
        do{
            $s=Read-Serial
            if($s -match 'USB ROOT PROBE FAILED'){throw 'Mixed root probe failed'}
            $missing=@('UHCI','OHCI','EHCI' | Where-Object {$s -notmatch "USB ROOT DEVICE DESCRIPTOR OK .*hcd=$_"})
            if(!$missing.Count){break}
            Start-Sleep -Milliseconds 100
        }while((Get-Date) -lt $deadline)
        if($missing.Count){throw "Missing $missing"}
        Record-Result 'PASS four independent HCDs'
    } -xhciDevices -ehciDevices -ohciDevices -uhciDevices -temporary
    Invoke-Guest 'xhci-low-ram' {
        Check-Xhci
        Record-Result 'PASS xHCI control DMA with Pentium II profile and 8 MiB RAM'
    } -xhciDevices -legacyCpu -ramMiB 8 -temporary
    Invoke-Guest 'xhci-hotplug' {
        Invoke-Qmp 'device_add' @{driver='qemu-xhci';id='hot-xhci';addr='0x0b'}
        Wait-Serial 'PNP DRIVER READY XHCI.DRV' 15
        Invoke-Qmp 'device_add' @{driver='usb-mouse';id='hot-mouse';usb_version=2;bus='hot-xhci.0';port='1'}
        $deadline=(Get-Date).AddSeconds(20)
        do{
            $s=Read-Serial
            if($s -match 'USB ROOT PROBE FAILED'){throw 'Hotplug descriptor failed'}
            if($s -match 'USB ROOT DEVICE DESCRIPTOR OK .*hcd=xHCI'){break}
            Start-Sleep -Milliseconds 100
        }while((Get-Date) -lt $deadline)
        if($s -notmatch 'USB ROOT DEVICE DESCRIPTOR OK .*hcd=xHCI'){throw 'No hotplug descriptor'}
        Invoke-Qmp 'device_del' @{id='hot-mouse'}
        Invoke-Qmp 'device_del' @{id='hot-xhci'}
        $pci=Invoke-Qmp 'query-pci' @{} -passThru
        if(@($pci | ForEach-Object {$_.devices} | Where-Object qdev_id -eq 'hot-xhci').Count){
            Check-Halt $true;Invoke-Qmp 'stop'
            try{
                Invoke-Qmp 'human-monitor-command' @{'command-line'='o /w 0xae10 0'} | Out-Null
                Invoke-Qmp 'human-monitor-command' @{'command-line'='o /w 0xae08 0x800'} | Out-Null
            }finally{Invoke-Qmp 'cont'}
        }
        Wait-Serial 'PNP DRIVER DETACHED XHCI.DRV' 15
        Wait-Serial 'PNP REMOVAL id=65624' 15 -Prefix
        Record-Result 'PASS xHCI PCI attach, resource assignment, transfer and detach'
    } -temporary
}
if($env:OS_QEMU_STOCK_GROUP -eq 'ehci-driver'){
    function Check-Ehci([int]$count=2){
        $deadline=(Get-Date).AddSeconds(20)
        do {
            $serial=Read-Serial
            if($serial -match 'USB ROOT PROBE FAILED|USB HCD STOP FAILED'){throw 'USB root probe failed'}
            if(([regex]::Matches($serial,'USB ROOT DEVICE DESCRIPTOR OK port=\d+ speed=4 .*bytes=18 .*hcd=EHCI')).Count -ge $count){return}
            Start-Sleep -Milliseconds 100
        }while((Get-Date) -lt $deadline)
        throw 'EHCI high-speed descriptor transfers timed out'
    }
    Invoke-Guest 'ehci-driver' {
        Check-Ehci
        Invoke-Qmp 'device_del' @{id='ehci-mouse'}
        Start-Sleep -Milliseconds 400
        Invoke-Qmp 'device_add' @{driver='usb-mouse';id='ehci-mouse2';usb_version=2;bus='ehci.0';port='1'}
        Check-Ehci 3
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f4' 'TOOLS READY'
        Send-Keys 'end' 'TOOL SELECT IPC.APP'
        Send-Keys 'up' 'TOOL SELECT SYSCALL.APP'
        Send-Keys 'ret' 'SYSCALL TEXT READY'
        Send-Keys 'd' 'DEVICE API EHCI READY'
        Wait-Serial 'RESOURCE API PASS'
        Wait-Serial 'DEVICE API PASS'
        Send-Keys 'esc' 'DESKTOP READY'
        Record-Result 'PASS EHCI high-speed real control DMA, root reconnect and Ring 3 resource API'
    } -ehciDevices -temporary
    Invoke-Guest 'ehci-mixed' {
        Check-Ehci
        $deadline=(Get-Date).AddSeconds(16)
        do{
            $s=Read-Serial
            if(([regex]::Matches($s,'USB ROOT DEVICE DESCRIPTOR OK .*bytes=18 .*hcd=UHCI')).Count -ge 2 -and
               ([regex]::Matches($s,'USB ROOT DEVICE DESCRIPTOR OK .*bytes=18 .*hcd=OHCI')).Count -ge 2){break}
            Start-Sleep -Milliseconds 100
        }while((Get-Date) -lt $deadline)
        if(([regex]::Matches($s,'USB ROOT DEVICE DESCRIPTOR OK .*bytes=18 .*hcd=UHCI')).Count -ne 2 -or
           ([regex]::Matches($s,'USB ROOT DEVICE DESCRIPTOR OK .*bytes=18 .*hcd=OHCI')).Count -ne 2){throw 'Mixed HCD transfer failure'}
        Record-Result 'PASS simultaneous independent UHCI/OHCI/EHCI controllers'
    } -ehciDevices -ohciDevices -uhciDevices -temporary
    Invoke-Guest 'ehci-legacy' {
        Check-Ehci
        Record-Result 'PASS EHCI high-speed control DMA on emulated Pentium II and 8 MiB RAM'
    } -ehciDevices -legacyCpu -ramMiB 8 -temporary
    Invoke-Guest 'ehci-64cap' {
        Check-Ehci
        Record-Result 'PASS EHCI 64-bit DMA capability controller using 32-bit physical memory'
    } -ehciDevices -ehci64 -temporary
    Invoke-Guest 'ehci-hotplug' {
        try{Invoke-Qmp 'device_add' @{driver='usb-ehci';id='hot-ehci';addr='0x0b'}}
        catch{
            if($_.Exception.Message -match "does not support hotplugging"){
                Record-Result 'SKIP EHCI PCI controller hotplug: QEMU usb-ehci model rejects device_add'
                return
            }
            throw
        }
        Wait-Serial 'PNP ARRIVAL id=65624' 15 -Prefix
        Wait-Serial 'EHCI HCD BOUND' 15
        Wait-Serial 'PNP DRIVER READY EHCI.DRV' 15
        Invoke-Qmp 'device_add' @{driver='usb-mouse';id='hot-ehci-mouse';usb_version=2;bus='hot-ehci.0';port='1'}
        Check-Ehci 1
        Invoke-Qmp 'device_del' @{id='hot-ehci-mouse'}
        Invoke-Qmp 'device_del' @{id='hot-ehci'}
        $pci=Invoke-Qmp 'query-pci' @{} -passThru
        if(@($pci | ForEach-Object {$_.devices} | Where-Object qdev_id -eq 'hot-ehci').Count){
            Check-Halt $true;Invoke-Qmp 'stop'
            try{
                Invoke-Qmp 'human-monitor-command' @{'command-line'='o /w 0xae10 0'} | Out-Null
                Invoke-Qmp 'human-monitor-command' @{'command-line'='o /w 0xae08 0x800'} | Out-Null
            }finally{Invoke-Qmp 'cont'}
        }
        Wait-Serial 'PNP DRIVER DETACHED EHCI.DRV' 15
        Wait-Serial 'PNP REMOVAL id=65624' 15 -Prefix
        Record-Result 'PASS EHCI PCI hotplug, live MMIO, high-speed control transfer and safe removal'
    } -temporary
}
if($env:OS_QEMU_STOCK_GROUP -eq 'ohci-driver'){
    function Check-Ohci([int]$count=2){
        $deadline=(Get-Date).AddSeconds(20)
        do {
            $serial=Read-Serial
            if($serial -match 'USB ROOT PROBE FAILED|USB HCD STOP FAILED'){throw 'USB root probe failed'}
            if(([regex]::Matches($serial,'USB ROOT DEVICE DESCRIPTOR OK .*bytes=18 .*hcd=OHCI')).Count -ge $count){return}
            Start-Sleep -Milliseconds 100
        }while((Get-Date) -lt $deadline)
        throw 'OHCI descriptor transfers timed out'
    }
    Invoke-Guest 'ohci-driver' {
        Check-Ohci
        Invoke-Qmp 'device_del' @{id='ohci-mouse'}
        Start-Sleep -Milliseconds 400
        Invoke-Qmp 'device_add' @{driver='usb-mouse';id='ohci-mouse2';bus='ohci.0';port='1'}
        Check-Ohci 3
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f4' 'TOOLS READY'
        Send-Keys 'end' 'TOOL SELECT IPC.APP'
        Send-Keys 'up' 'TOOL SELECT SYSCALL.APP'
        Send-Keys 'ret' 'SYSCALL TEXT READY'
        Send-Keys 'd' 'DEVICE API OHCI READY'
        Wait-Serial 'RESOURCE API PASS'
        Wait-Serial 'DEVICE API PASS'
        Send-Keys 'esc' 'DESKTOP READY'
        Record-Result 'PASS OHCI actual DMA control transfers and root device reconnect; Ring 3 resource API'
    } -ohciDevices -temporary
    Invoke-Guest 'ohci-dual' {
        Check-Ohci
        $deadline=(Get-Date).AddSeconds(15)
        do{
            if(([regex]::Matches((Read-Serial),'USB ROOT DEVICE DESCRIPTOR OK .*bytes=18 .*hcd=UHCI')).Count -ge 2){break}
            Start-Sleep -Milliseconds 100
        }while((Get-Date) -lt $deadline)
        if(([regex]::Matches((Read-Serial),'USB ROOT DEVICE DESCRIPTOR OK .*bytes=18 .*hcd=UHCI')).Count -ne 2){throw 'UHCI concurrent transfers failed'}
        Record-Result 'PASS OHCI and UHCI independent simultaneous root probes'
    } -ohciDevices -uhciDevices -temporary
    Invoke-Guest 'ohci-legacy' {
        Check-Ohci
        Record-Result 'PASS OHCI control transfers on Pentium II profile and 8 MiB RAM'
    } -ohciDevices -legacyCpu -ramMiB 8 -temporary
    Invoke-Guest 'ohci-hotplug' {
        try{Invoke-Qmp 'device_add' @{driver='pci-ohci';id='hot-ohci';addr='0x0b'}}
        catch{
            if($_.Exception.Message -match "Device 'pci-ohci' does not support hotplugging"){
                Record-Result 'SKIP OHCI PCI controller hotplug: QEMU pci-ohci model rejects device_add; USB device reconnect tested separately'
                return
            }
            throw
        }
        Wait-Serial 'PNP ARRIVAL id=65624' 15 -Prefix
        Wait-Serial 'OHCI HCD BOUND' 15
        Wait-Serial 'PNP DRIVER READY OHCI.DRV' 15
        Invoke-Qmp 'device_add' @{driver='usb-mouse';id='hot-ohci-mouse';bus='hot-ohci.0';port='1'}
        Check-Ohci 1
        Invoke-Qmp 'device_del' @{id='hot-ohci-mouse'}
        Invoke-Qmp 'device_del' @{id='hot-ohci'}
        $pci=Invoke-Qmp 'query-pci' @{} -passThru
        if(@($pci | ForEach-Object {$_.devices} | Where-Object qdev_id -eq 'hot-ohci').Count){
            Check-Halt $true;Invoke-Qmp 'stop'
            try{
                Invoke-Qmp 'human-monitor-command' @{'command-line'='o /w 0xae10 0'} | Out-Null
                Invoke-Qmp 'human-monitor-command' @{'command-line'='o /w 0xae08 0x800'} | Out-Null
            }finally{Invoke-Qmp 'cont'}
        }
        Wait-Serial 'PNP DRIVER DETACHED OHCI.DRV' 15
        Wait-Serial 'PNP REMOVAL id=65624' 15 -Prefix
        Record-Result 'PASS OHCI PCI hotplug, live supervisor MMIO mapping, real descriptor and safe removal'
    } -temporary
}
if($env:OS_QEMU_STOCK_GROUP -eq 'uhci-driver'){
    Invoke-Guest 'uhci-driver' {
        $script:offset=0
        Wait-Serial 'UHCI HCD BOUND' 15
        Wait-Serial 'DRIVER UHCI.DRV' 15
        Wait-Serial 'USB ROOT DEVICE DESCRIPTOR OK port=1' 15 -Prefix
        Wait-Serial 'USB ROOT DEVICE DESCRIPTOR OK port=2' 15 -Prefix
        $serial=Read-Serial
        if(([regex]::Matches($serial,'USB ROOT SET_ADDRESS OK')).Count -ne 2 -or
           $serial -notmatch 'USB ROOT DEVICE DESCRIPTOR OK port=1 .*bytes=18' -or
           $serial -notmatch 'USB ROOT DEVICE DESCRIPTOR OK port=2 .*bytes=18' -or
           $serial -match 'USB ROOT PROBE FAILED|USB HCD STOP FAILED'){throw 'UHCI descriptor transfer or addressing failed'}
        Invoke-Qmp 'device_del' @{id='uhci-mouse'}
        Start-Sleep -Milliseconds 400
        Invoke-Qmp 'device_add' @{driver='usb-mouse';id='uhci-mouse2';bus='uhci.0';port='1'}
        Wait-Serial 'USB ROOT DEVICE DESCRIPTOR OK port=1' 15 -Prefix
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f4' 'TOOLS READY'
        Send-Keys 'end' 'TOOL SELECT IPC.APP'
        Send-Keys 'up' 'TOOL SELECT SYSCALL.APP'
        Send-Keys 'ret' 'SYSCALL TEXT READY'
        Send-Keys 'd' 'DEVICE API UHCI READY'
        Wait-Serial 'RESOURCE API PASS'
        Wait-Serial 'DEVICE API PASS'
        Send-Keys 'esc' 'DESKTOP READY'
        Record-Result 'PASS UHCI real DMA control transfers, reset, GET_DESCRIPTOR, SET_ADDRESS, two root devices and reconnect; Ring 3 resource API'
    } -uhciDevices -temporary
    Invoke-Guest 'uhci-hub-profile' {
        $script:offset=0
        Wait-Serial 'UHCI HCD BOUND' 15
        Wait-Serial 'USB ROOT DEVICE DESCRIPTOR OK port=1' 15 -Prefix
        Record-Result 'PASS interactive UHCI profile: root USB hub descriptor, PS/2 keyboard still usable'
    } -uhciHub -temporary
    Invoke-Guest 'uhci-legacy' {
        $script:offset=0
        Wait-Serial 'UHCI HCD BOUND' 15
        Wait-Serial 'USB ROOT DEVICE DESCRIPTOR OK port=1' 15 -Prefix
        Wait-Serial 'USB ROOT DEVICE DESCRIPTOR OK port=2' 15 -Prefix
        Record-Result 'PASS UHCI DMA control transfers on emulated Pentium II and 8 MiB RAM'
    } -uhciDevices -legacyCpu -ramMiB 8 -temporary
    Invoke-Guest 'uhci-hotplug' {
        Invoke-Qmp 'device_add' @{driver='piix3-usb-uhci';id='hot-uhci';addr='0x0b'}
        Wait-Serial 'PNP ARRIVAL id=65624' 15 -Prefix
        Wait-Serial 'UHCI HCD BOUND' 15
        Wait-Serial 'PNP DRIVER READY UHCI.DRV' 15
        Invoke-Qmp 'device_add' @{driver='usb-mouse';id='hot-mouse';bus='hot-uhci.0';port='1'}
        Wait-Serial 'USB ROOT DEVICE DESCRIPTOR OK port=1' 15 -Prefix
        Invoke-Qmp 'device_del' @{id='hot-mouse'}
        Invoke-Qmp 'device_del' @{id='hot-uhci'}
        $pci=Invoke-Qmp 'query-pci' @{} -passThru
        if(@($pci | ForEach-Object {$_.devices} | Where-Object qdev_id -eq 'hot-uhci').Count){
            Check-Halt $true;Invoke-Qmp 'stop'
            try{
                Invoke-Qmp 'human-monitor-command' @{'command-line'='o /w 0xae10 0'} | Out-Null
                Invoke-Qmp 'human-monitor-command' @{'command-line'='o /w 0xae08 0x800'} | Out-Null
            }finally{Invoke-Qmp 'cont'}
        }
        Wait-Serial 'PNP DRIVER DETACHED UHCI.DRV' 15
        Wait-Serial 'PNP REMOVAL id=65624' 15 -Prefix
        Record-Result 'PASS UHCI controller hotplug, verified I/O assignment, actual descriptor transfer and safe detach'
    } -temporary
}
if($env:OS_QEMU_STOCK_GROUP -eq 'usb-controller'){
    Invoke-Guest 'usb-controller' {
        foreach($type in 'UHCI','OHCI','EHCI','xHCI'){
            if((Read-Serial) -notmatch "(?m)^USB CONTROLLER $type id=\d+ bdf=\d+ \(detected, no HCD binding\)\r?$"){throw "Missing $type PCI controller"}
        }
        Send-Keys 'f8' 'SETTINGS CATALOG READY';Wait-Serial 'SETTINGS READY'
        Send-Keys $(if(Test-PreModuleBuild $guest 'POWER.APP' 33){'end ret'}else{'end up ret'}) 'DEVICES READY';Screenshot 'usb-controller-inventory'
        # A second controller arriving after boot is also classified by
        # the same PnP path; one resident instance per driver is supported.
        Invoke-Qmp 'device_add' @{driver='qemu-xhci';id='usb-hot';addr='0x0b'}
        Wait-Serial 'USB CONTROLLER xHCI id=65624' 15 -Prefix
        Wait-Serial 'PNP ARRIVAL id=65624' 15 -Prefix
        Wait-Serial 'DEVICES PNP REFRESH' 15
        Screenshot 'usb-controller-hotplug'
        Invoke-Qmp 'device_del' @{id='usb-hot'}
        $pci=Invoke-Qmp 'query-pci' @{} -passThru
        if(@($pci | ForEach-Object {$_.devices} | Where-Object qdev_id -eq 'usb-hot').Count){
            Check-Halt $true;Invoke-Qmp 'stop'
            try{
                # Test fixture only: acknowledge slot 11 eject on emulated
                # i440FX/PIIX4 ACPI PCI hotplug, not production USB code.
                Invoke-Qmp 'human-monitor-command' @{'command-line'='o /w 0xae10 0'} | Out-Null
                Invoke-Qmp 'human-monitor-command' @{'command-line'='o /w 0xae08 0x800'} | Out-Null
            }finally{Invoke-Qmp 'cont'}
        }
        Wait-Serial 'PNP REMOVAL id=65624' 15 -Prefix
        Wait-Serial 'DEVICES PNP REFRESH' 15
        Send-Keys 'esc';Wait-Serial 'TASK RESUME id=' -Prefix
        Send-Keys 'esc' 'READY';Send-Keys 'esc' 'DESKTOP READY'
        if((Read-Serial) -match 'USB HCD STOP FAILED|RESOURCE DMA CLAIM id=65624'){throw 'Unbound USB controller touched DMA'}
        Record-Result 'PASS USB Controller API PCI discovery: UHCI/OHCI/EHCI/xHCI, PnP arrival/removal and no false binding'
    } -usbControllers -temporary
}
if($env:OS_QEMU_STOCK_GROUP -eq 'plug-and-play'){
    # Fixture-only ACPI eject
    # acknowledgement. Production resource manager assigns the RTL8139 I/O BAR.
    function Fixture-IO([string]$command){
        $r=Invoke-Qmp 'human-monitor-command' @{'command-line'=$command} -passThru
        if($r -match 'invalid|unknown|error'){throw "Fixture monitor command failed: $r"}
        return $r
    }
    function Present-PnpNic {
        $pci=Invoke-Qmp 'query-pci' @{} -passThru
        return [bool]@($pci | ForEach-Object {$_.devices} | Where-Object qdev_id -eq 'pnpnic').Count
    }
    function Insert-PnpNic {
        Invoke-Qmp 'device_add' @{driver='rtl8139';id='pnpnic';bus='pci.0';addr='0x0b'}
        if(!(Present-PnpNic)){throw 'QMP NIC absent after insertion'}
        Wait-Serial 'PNP ARRIVAL id=65624' 15 -Prefix
        Wait-Serial 'RESOURCE PCI IO ASSIGNED id=65624' 15 -Prefix
        Wait-Serial 'PNP DRIVER READY RTL8139.DRV' 15
        Wait-Serial 'DEVICES PNP REFRESH' 15
    }
    function Remove-PnpNic {
        Invoke-Qmp 'device_del' @{id='pnpnic'}
        if(Present-PnpNic){
            Check-Halt $true
            Invoke-Qmp 'stop'
            try {
                # i440fx PIIX4 ACPI PCI hotplug eject register, slot 11.
                Fixture-IO 'o /w 0xae10 0' | Out-Null
                Fixture-IO 'o /w 0xae08 0x800' | Out-Null
            } finally {Invoke-Qmp 'cont'}
        }
        if(Present-PnpNic){throw 'QMP removal did not complete'}
        Wait-Serial 'PNP DRIVER DETACHED RTL8139.DRV' 15
        Wait-Serial 'PNP REMOVAL id=65624' 15 -Prefix
        Wait-Serial 'DEVICES PNP REFRESH' 15
    }
    function Test-ConflictingBar {
        # Reserve the same I/O address in an unsupported function, with its
        # decoding DISABLED: no actual simultaneous electrical/port access.
        $assigned=[regex]::Match((Read-Serial),'RESOURCE PCI IO ASSIGNED id=65624 base=(\d+)')
        if(!$assigned.Success){throw 'Missing automatic BAR assignment'}
        $bar=([uint32]$assigned.Groups[1].Value -bor 1)
        Invoke-Qmp 'device_add' @{driver='e1000';id='conflict';bus='pci.0';addr='0x0c'}
        Wait-Serial 'PNP ARRIVAL id=65632' 15 -Prefix
        Check-Halt $true
        Invoke-Qmp 'stop'
        try {
            Fixture-IO 'o /w 0xcf8 0x80006014' | Out-Null
            Fixture-IO ('o /w 0xcfc 0x{0:x}' -f $bar) | Out-Null
            Fixture-IO 'o /w 0xcf8 0' | Out-Null
        } finally {Invoke-Qmp 'cont'}
        Wait-Serial 'PNP CHANGE id=65632' 15 -Prefix
        Wait-Serial 'RESOURCE PCI IO CONFLICT id=65624' 15 -Prefix
        Wait-Serial 'PNP DRIVER WAIT RESOURCES RTL8139.DRV' 15
        Screenshot 'pnp-conflicted'
        Invoke-Qmp 'device_del' @{id='conflict'}
        $pci=Invoke-Qmp 'query-pci' @{} -passThru
        if(@($pci | ForEach-Object {$_.devices} | Where-Object qdev_id -eq 'conflict').Count){
            Check-Halt $true
            Invoke-Qmp 'stop'
            try {
                Fixture-IO 'o /w 0xae10 0' | Out-Null
                Fixture-IO 'o /w 0xae08 0x1000' | Out-Null
            } finally {Invoke-Qmp 'cont'}
        }
        Wait-Serial 'PNP REMOVAL id=65632' 15 -Prefix
        Wait-Serial 'RESOURCE PCI IO RESUMED id=65624' 15 -Prefix
        Wait-Serial 'PNP DRIVER READY RTL8139.DRV' 15
    }
    function Test-UnboundPci {
        # A different NIC model is a real PCI function but has no registered
        # driver. It must be inventoried, not blindly bound to RTL8139.
        Invoke-Qmp 'device_add' @{driver='e1000';id='pnpnic';bus='pci.0';addr='0x0b'}
        if(!(Present-PnpNic)){throw 'Unbound PCI fixture absent'}
        Wait-Serial 'PNP ARRIVAL id=65624' 15 -Prefix
        Wait-Serial 'DEVICES PNP REFRESH' 15
        if((Read-Serial) -match 'PNP DRIVER (READY|WAIT RESOURCES)|MEM RESIDENT RTL8139\.DRV'){throw 'Wrong driver bound to unsupported PCI device'}
        Invoke-Qmp 'device_del' @{id='pnpnic'}
        if(Present-PnpNic){
            Check-Halt $true
            Invoke-Qmp 'stop'
            try {
                Fixture-IO 'o /w 0xae10 0' | Out-Null
                Fixture-IO 'o /w 0xae08 0x800' | Out-Null
            } finally {Invoke-Qmp 'cont'}
        }
        if(Present-PnpNic){throw 'Unbound PCI removal did not complete'}
        Wait-Serial 'PNP REMOVAL id=65624' 15 -Prefix
        Wait-Serial 'DEVICES PNP REFRESH' 15
    }
    Invoke-Guest 'plug-and-play' {
        Send-Keys 'f8' 'SETTINGS CATALOG READY'
        Wait-Serial 'SETTINGS READY'
        Send-Keys $(if(Test-PreModuleBuild $guest 'POWER.APP' 33){'end ret'}else{'end up ret'}) 'DEVICES READY'
        Test-UnboundPci
        Insert-PnpNic
        Screenshot 'pnp-text-bound'
        Send-Keys 'end ret' 'DEVICE DETAILS READY'
        Screenshot 'resource-text-details'
        Send-Keys 'esc'
        Test-ConflictingBar
        Remove-PnpNic
        Screenshot 'pnp-text-removed'
        Send-Keys 'esc';Wait-Serial 'TASK RESUME id=' -Prefix
        Send-Keys 'esc' 'READY'
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'f8' 'SETTINGS GUI READY'
        Wait-Serial 'SETTINGS PROVIDER GUI READY'
        Send-Keys 'f1' 'TASK LIST READY'
        Send-Keys 'tab' 'ASSOCIATIONS READY'
        Send-Keys 'tab' 'DEVICES READY'
        Insert-PnpNic
        Screenshot 'pnp-graphics-bound'
        Send-Keys 'end ret' 'DEVICE DETAILS READY'
        Screenshot 'resource-graphics-details'
        Send-Keys 'esc'
        Send-Keys 'f2' 'DRIVERS READY'
        Screenshot 'pnp-driver-bound'
        Remove-PnpNic
        Screenshot 'pnp-driver-removed'
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f4' 'TOOLS READY'
        Send-Keys 'end' 'TOOL SELECT IPC.APP'
        Send-Keys 'up' 'TOOL SELECT SYSCALL.APP'
        Send-Keys 'ret' 'SYSCALL TEXT READY'
        Send-Keys 'd' 'PNP API PASS'
        Wait-Serial 'DEVICE API PASS'
        Send-Keys 'esc' 'DESKTOP READY'
        if([regex]::Matches((Read-Serial),'(?m)^MEM RESIDENT RTL8139\.DRV ').Count -ne 1){throw 'Resident NIC image not reused'}
        if((Read-Serial) -match 'DEVICE API RTL8139 READY'){throw 'Removed adapter reported ready'}
        $assigned=[regex]::Matches((Read-Serial),'RESOURCE PCI IO ASSIGNED id=65624 base=(\d+)')
        if($assigned.Count -ne 2 -or $assigned[0].Groups[1].Value -ne $assigned[1].Groups[1].Value){throw 'Released BAR was not reused'}
        if([regex]::Matches((Read-Serial),'(?m)^RESOURCE DMA CLAIM id=65624 bytes=').Count -ne 6){throw 'Unexpected DMA reservation lifecycle'}
    } -temporary
    Record-Result 'PASS Plug & Play: real QMP PCI arrival, unsupported device, automatic I/O assignment, conflict suspension/recovery, assigned-resource binding, detach, reattach, live text/GUI refresh, API and clean shutdown'
}
if((Test-StockGroup 'driver-manager') -and (Test-Path -LiteralPath "$guest\drivers.cfg")){
    function Test-DriverTool {
        Send-Keys 'f4' 'TOOLS READY'
        Send-Keys 'end' 'TOOL SELECT IPC.APP'
        Send-Keys 'up' 'TOOL SELECT SYSCALL.APP'
        Send-Keys 'ret' 'SYSCALL TEXT READY'
        Send-Keys 'd' 'DRIVER API PASS'
        Wait-Serial 'DEVICE API PASS'
        Send-Keys 'esc' 'DESKTOP READY'
    }
    Invoke-Guest 'driver-policy-disable' {
        Send-Keys 'f8' 'SETTINGS CATALOG READY'
        Wait-Serial 'SETTINGS READY'
        Send-Keys $(if(Test-PreModuleBuild $guest 'POWER.APP' 33){'end ret'}else{'end up ret'}) 'DEVICES READY'
        Send-Keys 'f2' 'DRIVERS READY'
        Screenshot 'driver-text-inventory'
        Send-Keys 'f3 f3' # essential VGA cannot be disabled
        Send-Keys 'down down f3 f3' 'DRIVER POLICY UI SAVED'
        Send-Keys 'home down down down f3 f3' 'DRIVER POLICY UI SAVED'
        Screenshot 'driver-policy-staged'
        Send-Keys 'esc'
        Wait-Serial 'TASK RESUME id=' -Prefix
        Send-Keys 'esc' 'READY'
        Send-Keys 'esc' 'DESKTOP READY'
        Test-DriverTool
        if([regex]::Matches((Read-Serial),'(?m)^DRIVER CONFIG SAVED\r?$').Count -ne 2){throw 'Required driver policy changed or optional save failed'}
        if((Read-Serial) -notmatch 'DEVICE API RTL8139 READY'){throw 'Policy change unexpectedly stopped a live driver'}
    } -rtl8139
    Invoke-Guest 'driver-policy-enable' {
        if((Read-Serial) -match '(?im)^LOAD C:\\OS\\DRIVERS\\(?:SPEAKER|RTL8139)\.DRV'){throw 'Disabled driver image loaded'}
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'f8' 'SETTINGS GUI READY'
        Wait-Serial 'SETTINGS PROVIDER GUI READY'
        Send-Keys 'f1' 'TASK LIST READY'
        Send-Keys 'tab' 'ASSOCIATIONS READY'
        Send-Keys 'tab' 'DEVICES READY'
        Send-Keys 'f2' 'DRIVERS READY'
        Screenshot 'driver-gui-disabled'
        Send-Keys 'down down f3 f3' 'DRIVER POLICY UI SAVED'
        Send-Keys 'home down down down f3 f3' 'DRIVER POLICY UI SAVED'
        Screenshot 'driver-gui-staged'
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'esc' 'DESKTOP READY'
        Test-DriverTool
        if((Read-Serial) -match 'DEVICE API RTL8139 READY'){throw 'Staged enable initialized hardware before reboot'}
    } -rtl8139 -disabledDrivers
    Invoke-Guest 'driver-policy-restored' {
        Send-Keys 'esc' 'DESKTOP READY'
        Test-DriverTool
        if((Read-Serial) -notmatch 'DEVICE API RTL8139 READY'){throw 'Re-enabled NIC not bound after reboot'}
    } -rtl8139
    Record-Result 'PASS Driver Manager staged policy, required driver protection, real PCI matching, persist/reboot, Ring 3 API and clean shutdown'
}
if(Test-StockGroup 'syscalls'){
Invoke-Guest 'syscalls' {
    Send-Keys 'esc' 'DESKTOP READY'
    Send-Keys 'f4' 'TOOLS READY'
    Send-Keys 'end' 'TOOL SELECT IPC.APP'
    Send-Keys 'up' 'TOOL SELECT SYSCALL.APP'
    Send-Keys 'ret' 'SYSCALL TEXT READY'
    Screenshot 'syscall-text'
    Send-Keys 'f2' 'SYSCALL WRITE PASS'
    Send-Keys 'f3' 'SYSCALL TASK START PASS'
    Send-Keys 'esc' 'DESKTOP READY'
    Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'f4' 'SYSCALL GUI READY'
    Screenshot 'syscall-graphics'
    Send-Keys 'f2' 'SYSCALL WRITE PASS'
    Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'esc' 'DESKTOP READY'
} -ramMiB 8
Invoke-Guest 'libraries' {
    Send-Keys 'esc' 'DESKTOP READY'
    Send-Keys 'f4' 'TOOLS READY'
    Send-Keys 'end' 'TOOL SELECT IPC.APP'
    Send-Keys 'up' 'TOOL SELECT SYSCALL.APP'
    Send-Keys 'ret' 'SYSCALL TEXT READY'
    Send-Keys 'l' 'LIB CHECK PASS'
    Send-Keys 'l' 'LIB CHECK PASS'
    Screenshot 'libraries-text'
    Send-Keys 'esc' 'DESKTOP READY'
} -ramMiB 3
}
if(Test-StockGroup 'ipc'){
Invoke-Guest 'ipc' {
    Send-Keys 'esc' 'DESKTOP READY'
    Send-Keys 'f4' 'TOOLS READY'
    Send-Keys 'end' 'TOOL SELECT IPC.APP'
    Send-Keys 'up' 'TOOL SELECT SYSCALL.APP'
    Send-Keys 'ret' 'SYSCALL TEXT READY'
    Send-Keys 'f4' 'IPC CHECK PASS'
    Screenshot 'ipc-text'
    Send-Keys 'f6' 'IPC FAULT PASS'
    Send-Keys 'f4' 'IPC CHECK PASS'
    Send-Keys 'esc' 'DESKTOP READY'
    Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'f4' 'SYSCALL GUI READY'
    Send-Keys 'f4' 'IPC CHECK PASS'
    Screenshot 'ipc-graphics'
    Send-Keys 'f5' 'IPC WAITING SERVER PASS'
    Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'esc' 'DESKTOP READY'
} -ramMiB 3
Invoke-Guest 'shared' {
    Send-Keys 'esc' 'DESKTOP READY'
    Send-Keys 'f4' 'TOOLS READY'
    Send-Keys 'end' 'TOOL SELECT IPC.APP'
    Send-Keys 'up' 'TOOL SELECT SYSCALL.APP'
    Send-Keys 'ret' 'SYSCALL TEXT READY'
    Send-Keys 'f7' 'SHM CHECK PASS'
    Screenshot 'shared-text'
    Send-Keys 'f8' 'SHM FAULT PASS'
    Send-Keys 'f9' 'SHM OWNER EXIT ARMED'
    Wait-Serial 'SHM OWNER EXIT PASS'
    Start-Sleep -Milliseconds 250
    Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'f4' 'SYSCALL GUI READY'
    Send-Keys 'f7' 'SHM CHECK PASS'
    Screenshot 'shared-graphics'
    Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'esc' 'DESKTOP READY'
} -ramMiB 3
}
if((Test-StockGroup 'ipc') -or $env:OS_QEMU_STOCK_GROUP -eq 'smp-sync-lifetime'){
Invoke-Guest 'sync' {
    Send-Keys 'esc' 'DESKTOP READY'
    Send-Keys 'f4' 'TOOLS READY'
    Send-Keys 'end' 'TOOL SELECT IPC.APP'
    Send-Keys 'up' 'TOOL SELECT SYSCALL.APP'
    Send-Keys 'ret' 'SYSCALL TEXT READY'
    Send-Keys 's' 'SYNC CHECK PASS'
    Screenshot 'sync-text'
    Send-Keys 'esc' 'DESKTOP READY'
    Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'f4' 'SYSCALL GUI READY'
    Send-Keys 's' 'SYNC CHECK PASS'
    Screenshot 'sync-graphics'
    Send-Keys 'w' 'SYNC WAITING SERVER PASS'
    Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'esc' 'DESKTOP READY'
} -ramMiB $(if($env:OS_QEMU_STOCK_GROUP -eq 'smp-sync-lifetime'){64}else{3}) -cpuCount $(if($env:OS_QEMU_STOCK_GROUP -eq 'smp-sync-lifetime'){4}else{0})
}
if((Test-StockGroup 'clipboard') -and !$preClipboard){
Invoke-Guest 'clipboard' {
    Send-Keys 'esc' 'DESKTOP READY'
    Send-Keys 'f4' 'TOOLS READY'
    Send-Keys 'end' 'TOOL SELECT IPC.APP'
    Send-Keys 'up' 'TOOL SELECT SYSCALL.APP'
    Send-Keys 'ret' 'SYSCALL TEXT READY'
    Send-Keys 'c' 'CLIP WRITER PASS'
    Wait-Serial 'DESKTOP READY'
    Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'f4' 'SYSCALL GUI READY'
    Send-Keys 'v' 'CLIP OWNER EXIT SNAPSHOT PASS'
    Wait-Serial 'CLIP READER PASS'
    Send-Keys 'c' 'CLIP WRITER PASS'
    Wait-Serial 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'esc' 'DESKTOP READY'
    Send-Keys 'f4' 'TOOLS READY'
    Send-Keys 'end' 'TOOL SELECT IPC.APP'
    Send-Keys 'up' 'TOOL SELECT SYSCALL.APP'
    Send-Keys 'ret' 'SYSCALL TEXT READY'
    Send-Keys 'v' 'CLIP READER PASS'
    # Retain clipboard contents through shutdown to test service-owned cleanup.
    Send-Keys 'c' 'CLIP WRITER PASS'
    Wait-Serial 'DESKTOP READY'
    $seen=Read-Serial
    if([regex]::Matches($seen,'(?m)^CLIP SERVICE READY\r?$').Count -ne 1 -or
       [regex]::Matches($seen,'(?m)^CLIP OWNER EXIT SNAPSHOT PASS\r?$').Count -ne 2 -or
       $seen -match 'CLIP (?:SERVICE|WRITER|READER) ERROR'){throw 'Clipboard singleton or snapshot verification failed'}
} -ramMiB 8
}
if((Test-StockGroup 'clipboard-library') -and !$preClipboardLib){
Invoke-Guest 'clipboard-library' {
    Send-Keys 'esc' 'DESKTOP READY'
    Send-Keys 'f4' 'TOOLS READY'
    Send-Keys 'end' 'TOOL SELECT IPC.APP'
    Send-Keys 'up' 'TOOL SELECT SYSCALL.APP'
    Send-Keys 'ret' 'SYSCALL TEXT READY'
    Send-Keys 'b' 'CLIP LIB CHECK PASS'
    Send-Keys 'esc' 'DESKTOP READY'
    Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'f4' 'SYSCALL GUI READY'
    Send-Keys 'b' 'CLIP LIB CHECK PASS'
    Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'esc' 'DESKTOP READY'
} -ramMiB 8
}
if($env:OS_QEMU_STOCK_GROUP -eq 'launcher-grid'){
    Invoke-Guest 'launcher-grid' {
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
        Move-To 24 585;Click-Left;Wait-Serial 'APP MENU READY'
        Start-Sleep -Milliseconds 350
        Screenshot 'launcher-grid'
        Move-To 120 310
        foreach($down in $true,$false){Invoke-Qmp 'input-send-event' @{events=@(@{type='btn';data=@{button='wheel-down';down=$down}})}}
        Wait-Serial 'APP SCROLL DOWN'
        foreach($down in $true,$false){Invoke-Qmp 'input-send-event' @{events=@(@{type='btn';data=@{button='wheel-up';down=$down}})}}
        Wait-Serial 'APP SCROLL UP'
        # Start is a toggle; repeated open/close must not allocate a second launcher.
        for($i=0;$i -lt 10;$i++){
            Move-To 24 585;Click-Left;Wait-Serial 'APP MENU TOGGLE CLOSE'
            Wait-Serial 'WM CLOSE';Start-Sleep -Milliseconds 180
            Move-To 24 585;Click-Left;Wait-Serial 'APP MENU READY'
            Start-Sleep -Milliseconds 160
        }
        if((Read-Serial) -match 'Not enough memory|APP AUTO REGISTER FAILED'){throw 'Launcher resource failure'}
        Send-Keys 'f2' 'APP MANAGEMENT READY'
        Screenshot 'launcher-manage'
        # Explicit management Back returns to the uncluttered tile launcher.
        Move-To 555 238;Click-Left;Wait-Serial 'APP GRID READY'
        Screenshot 'launcher-back'
        Move-To 231 285;Click-Left;Wait-Serial 'EDITOR GUI READY';Wait-Serial 'EDITOR NEW'
        Screenshot 'launcher-editor'
        Send-Keys 'esc' 'WM CLOSE'
        Wait-Serial 'SHELL 800x600x32 TASKBAR'
        Move-To 24 585;Click-Left;Wait-Serial 'APP MENU READY'
        Start-Sleep -Milliseconds 250
        Move-To 88 390;Click-Left;Wait-Serial 'PHOTO VIEWER READY'
        Screenshot 'launcher-photo'
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'ret' 'FILES GUI READY';Wait-Serial 'READY'
        Send-Keys 'down ret' 'OPEN D:\'
        Send-Keys 'home ret' 'OPEN D:\Apps'
        Send-Keys 'f5' 'CLIPBOARD D:\Apps\Photo.app'
        Send-Keys 'backspace backspace home ret' 'OPEN C:\'
        Send-Keys 'f6' 'COPY D:\Apps\Photo.app -> C:\Photo.app'
        Send-Keys 'ret' 'LOAD C:\Photo.app'
        Wait-Serial 'APP AUTO REGISTER OK';Wait-Serial 'PHOTO VIEWER READY'
        Send-Keys 'esc' 'WM CLOSE'
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
        Move-To 24 585;Click-Left;Wait-Serial 'APP MENU READY'
        Send-Keys 'end ret' 'LOAD C:\Photo.app';Wait-Serial 'PHOTO VIEWER READY'
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'esc' 'DESKTOP READY'
        Record-Result 'PASS application launcher: repeated toggle, grouped tiles, management/back, automatic registration and portable launch'
    } -ramMiB 64
}
if($env:OS_QEMU_STOCK_GROUP -eq 'app-registry'){
    Invoke-Guest 'app-registry' {
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'ret' 'FILES GUI READY';Wait-Serial 'READY'
        Send-Keys 'down ret' 'OPEN D:\'
        Start-Sleep -Milliseconds 500
        Send-Keys 'home ret' 'OPEN D:\Apps'
        Send-Keys 'f5' 'CLIPBOARD D:\Apps\Photo.app'
        Send-Keys 'backspace backspace home ret' 'OPEN C:\'
        Send-Keys 'f6' 'COPY D:\Apps\Photo.app -> C:\Photo.app'
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
        Move-To 24 585;Click-Left;Wait-Serial 'APP MENU READY';Start-Sleep -Milliseconds 250
        Screenshot 'registry-start'
        Send-Keys 'f2' 'APP MANAGEMENT READY'
        Screenshot 'registry-management'
        Send-Keys 'end delete' 'APP UNREGISTER OK'
        Send-Keys 'f2' 'FILE DIALOG WINDOW READY'
        Send-Keys 'c'
        Invoke-Qmp 'send-key' @{keys=@(@{type='qcode';data='shift'},@{type='qcode';data='semicolon'});'hold-time'=60}
        Start-Sleep -Milliseconds 120
        Send-Keys 'backslash p h o t o dot a p p ret' 'APP REGISTER OK'
        Screenshot 'registry-registered'
        if((Read-Serial) -match '(?m)^ASSOCIATION SAVE OK'){throw 'Registration replaced a user default'}
        Send-Keys 'f3' 'APP SHORTCUT OK'
        Send-Keys 'f4 ret' 'APP DEFAULTS OK'
        Send-Keys 'ret' 'LOAD C:\Photo.app';Wait-Serial 'PHOTO VIEWER READY'
        if((Read-Serial) -notmatch '(?m)^APP MENU LAUNCH\r?$'){Wait-Serial 'APP MENU LAUNCH'}
        Screenshot 'registry-photo'
        Move-To 24 585;Click-Left;Wait-Serial 'APP MENU READY';Start-Sleep -Milliseconds 250
        Screenshot 'registry-retained-start'
        Send-Keys 'home right ret' 'EDITOR GUI READY';Wait-Serial 'EDITOR NEW'
        Send-Keys 'esc' 'WM CLOSE'
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'esc' 'DESKTOP READY'
        Record-Result 'PASS registry portable registration/removal, metadata, shortcut, defaults, direct and retained Start launch'
    } -ramMiB 64
    Invoke-Guest 'app-registry-reboot' {
        if((Read-Serial) -notmatch '(?m)^APP REGISTRY LOAD OK\r?$'){throw 'Registry did not load after reboot'}
        Send-Keys 'esc' 'DESKTOP READY';Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
        Move-To 24 585;Click-Left;Wait-Serial 'APP MENU READY';Start-Sleep -Milliseconds 250
        Send-Keys 'end';Screenshot 'registry-reboot'
        Send-Keys 'ret' 'LOAD C:\Photo.app';Wait-Serial 'PHOTO VIEWER READY'
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR';Send-Keys 'esc' 'DESKTOP READY'
        Record-Result 'PASS persisted application registry and portable launch after reboot'
    } -ramMiB 64
}
if($env:OS_QEMU_STOCK_GROUP -eq 'file-search'){
    Invoke-Guest 'file-search' {
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 's' 'SEARCH UI READY'
        Screenshot 'search-filters'
        Send-Keys 'h e l l o ret' 'SEARCH START'
        Wait-Serial 'SEARCH END matches=' 30 -Prefix
        if((Read-Serial) -notmatch '(?m)^SEARCH END matches=[1-9][0-9]* visited=[1-9][0-9]* skipped=0 error=0\r?$'){throw 'All-drive search missed HELLO or encountered an error'}
        $allVisited=[long]([regex]::Matches((Read-Serial),'(?m)^SEARCH END matches=1 visited=(\d+) skipped=0 error=0\r?$') | Select-Object -Last 1).Groups[1].Value
        Screenshot 'search-all-drives'
        Send-Keys 'ret' 'SEARCH REVEAL'
        Start-Sleep -Milliseconds 350
        Screenshot 'search-reveal'
        Send-Keys 'esc' 'WM CLOSE'
        Send-Keys 'esc' 'WM CLOSE'
        Wait-Serial 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'home ret' 'FILES GUI READY';Wait-Serial 'READY'
        Send-Keys 'ret' 'OPEN C:\'
        Send-Keys 's' 'SEARCH UI READY'
        Send-Keys 'h e l l o ret' 'SEARCH START'
        Wait-Serial 'SEARCH END matches=1 ' 30 -Prefix
        $scopedVisited=[long]([regex]::Matches((Read-Serial),'(?m)^SEARCH END matches=1 visited=(\d+) skipped=0 error=0\r?$') | Select-Object -Last 1).Groups[1].Value
        if($env:OS_QEMU_SEARCH_PHOTO -eq '1' -and $scopedVisited -ge $allVisited){throw 'Scoped scan did not exclude populated D:'}
        Screenshot 'search-scoped'
        Send-Keys 'esc' 'WM CLOSE'
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'home down ret' 'EDITOR GUI READY';Wait-Serial 'EDITOR NEW'
        Send-Keys 'f3' 'EDITOR OPEN';Wait-Serial 'FILE DIALOG WINDOW READY'
        Send-Keys 'f3' 'SEARCH UI READY'
        Send-Keys 'h e l l o ret' 'SEARCH START'
        Wait-Serial 'SEARCH END matches=1 ' 30 -Prefix
        Send-Keys 'ret' 'SEARCH DIALOG SELECT'
        Screenshot 'search-dialog-selection'
        Send-Keys 'ret' 'EDIT C:\HELLO.TXT'
        Send-Keys 'f4' 'EDITOR SAVE AS';Wait-Serial 'FILE DIALOG WINDOW READY'
        Send-Keys 'f3' 'SEARCH UI READY'
        Send-Keys 'h e l l o ret' 'SEARCH START'
        Wait-Serial 'SEARCH END matches=1 ' 30 -Prefix
        Send-Keys 'ret' 'SEARCH DIALOG SELECT'
        Send-Keys 'esc';Wait-Serial 'MODAL COMPLETE owner=' -Prefix
        Send-Keys 'esc' 'WM CLOSE';Wait-Serial 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'esc' 'DESKTOP READY'
        Record-Result 'PASS File search: independent Desktop/Files launch, recursive all-drive and scoped search, reveal, Open/Save integration'
    } -ramMiB 64
}
if($env:OS_QEMU_STOCK_GROUP -eq 'file-properties'){
    Invoke-Guest 'file-properties' {
        function Right-Click {
            foreach($down in $true,$false){Invoke-Qmp 'input-send-event' @{events=@(@{type='btn';data=@{button='right';down=$down}})};Start-Sleep -Milliseconds 60}
        }
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
        # The foreground desktop has no other graphical window.
        Move-To 32 125;Right-Click;Wait-Serial 'DESKTOP CONTEXT MENU OPEN'
        Send-Keys 'end ret' 'FILE PROPERTIES READY';Screenshot 'properties-desktop-general'
        Send-Keys 'f2';Screenshot 'properties-shortcut'
        Send-Keys 'c'
        Invoke-Qmp 'send-key' @{keys=@(@{type='qcode';data='shift'},@{type='qcode';data='semicolon'});'hold-time'=60}
        Start-Sleep -Milliseconds 100
        Send-Keys 'backslash h e l l o dot t x t ret' 'PROPERTIES SHORTCUT SAVED'
        Start-Sleep -Milliseconds 250
        Move-To 32 125;Double-Click-Left;Wait-Serial 'EDIT C:\hello.txt'
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'home ret' 'FILES GUI READY';Wait-Serial 'READY'
        Send-Keys 'f11' 'FILES GUI MAXIMIZED'
        Move-To 45 166;Click-Left;Wait-Serial 'OPEN C:\'
        # No history entries exist: Properties is four enabled items before Recycle bin.
        Move-To 250 132;Right-Click;Wait-Serial 'FILES CONTEXT MENU OPEN'
        Send-Keys 'end up up up up ret' 'FILE PROPERTIES READY';Screenshot 'properties-file'
        Send-Keys 'esc';Wait-Serial 'MODAL COMPLETE owner=' -Prefix
        # Folder with files and nested directories.
        Move-To 250 184;Right-Click;Wait-Serial 'FILES CONTEXT MENU OPEN'
        Send-Keys 'end up up up up ret' 'FILE PROPERTIES READY'
        Wait-Serial 'PROPERTIES FOLDER bytes=' 30 -Prefix
        $found=[regex]::Matches((Read-Serial),'(?m)^PROPERTIES FOLDER bytes=(\d+) files=(\d+) folders=(\d+)\r?$')
        if(!$found.Count -or [long]$found[$found.Count-1].Groups[1].Value -lt 10000 -or [long]$found[$found.Count-1].Groups[3].Value -lt 3){throw 'Recursive properties scan did not count the system tree'}
        Screenshot 'properties-folder';Send-Keys 'esc' 'WM CLOSE';Wait-Serial 'READY'
        Send-Keys 'home down down ret' 'OPEN C:\OS'
        Send-Keys 'home down down down ret' 'OPEN C:\OS\Apps'
        Move-To 250 132;Right-Click;Wait-Serial 'FILES CONTEXT MENU OPEN'
        Send-Keys 'end up up up ret' 'FILE PROPERTIES READY'
        if((Read-Serial) -notmatch '(?m)^PROPERTIES MODULE HEADER\r?$'){throw 'OSM1 module header not read'}
        Send-Keys 'tab';Screenshot 'properties-module';Send-Keys 'esc' 'WM CLOSE';Wait-Serial 'READY'
        Send-Keys 'backspace' 'OPEN C:\OS'
        Send-Keys 'end up ret' 'OPEN C:\OS\Libs'
        $libraryY=if(Select-String -LiteralPath "$guest\version.txt" -SimpleMatch 'File types folder: LIBS\FileTypes' -Quiet){158}else{132}
        Move-To 250 $libraryY;Right-Click;Wait-Serial 'FILES CONTEXT MENU OPEN'
        Send-Keys 'end up up up ret' 'FILE PROPERTIES READY'
        if(([regex]::Matches((Read-Serial),'(?m)^PROPERTIES MODULE HEADER\r?$')).Count -lt 2){throw 'OSM1 library header not read'}
        Send-Keys 'tab';Screenshot 'properties-library';Send-Keys 'esc' 'WM CLOSE';Wait-Serial 'READY'
        Send-Keys 'f11' 'FILES GUI RESTORED'
        Move-To 32 203;Right-Click;Wait-Serial 'DESKTOP CONTEXT MENU OPEN'
        Send-Keys 'end up ret' 'FILE PROPERTIES READY';Screenshot 'properties-retained-desktop'
        Send-Keys 'esc';Wait-Serial 'MODAL COMPLETE owner=' -Prefix
        Start-Sleep -Milliseconds 500
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'esc' 'DESKTOP READY'
        Record-Result 'PASS File Properties: direct/retained Desktop, shortcut edit and launch, file, recursive folder, OSM1 application and library'
    } -ramMiB 64
}
if($env:OS_QEMU_STOCK_GROUP -eq 'drag-drop'){
    Invoke-Guest 'drag-drop' {
        function Modifier([string]$key,[bool]$down){
            Invoke-Qmp 'input-send-event' @{events=@(@{type='key';data=@{down=$down;key=@{type='qcode';data=$key}}})}
        }
        function Drag-File([int]$x,[int]$y,[int]$toX,[int]$toY,[string[]]$modifiers=@()){
            Move-To $x $y
            Invoke-Qmp 'input-send-event' @{events=@(@{type='btn';data=@{button='left';down=$true}})}
            Wait-Serial 'DRAG ARMED'
            foreach($m in $modifiers){Modifier $m $true}
            Start-Sleep -Milliseconds 80
            Move-To $toX $toY
            Wait-Serial 'DRAG START'
            Invoke-Qmp 'input-send-event' @{events=@(@{type='btn';data=@{button='left';down=$false}})}
            Start-Sleep -Milliseconds 150
            foreach($m in $modifiers){Modifier $m $false}
        }
        function Chord([string]$key,[string]$expected=''){
            Invoke-Qmp 'send-key' @{keys=@(@{type='qcode';data='ctrl'},@{type='qcode';data=$key});'hold-time'=60}
            Start-Sleep -Milliseconds 150;if($expected){Wait-Serial $expected}
        }
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'ret' 'FILES GUI READY';Wait-Serial 'READY'
        Send-Keys 'ret' 'OPEN C:\'
        Send-Keys 'f11' 'FILES GUI MAXIMIZED'
        # Select the two documents and start a drag on a selected member.
        Move-To 250 132;Click-Left;Start-Sleep -Milliseconds 150
        Move-To 250 158;Modifier 'shift' $true;Start-Sleep -Milliseconds 100;Click-Left;Start-Sleep -Milliseconds 100;Modifier 'shift' $false
        Wait-Serial 'FILES SELECTED 2'
        $before=(Read-Serial).Length
        Drag-File 250 132 45 190 @('ctrl')
        Wait-Serial 'FILES DROP QUEUED';Wait-Serial 'FILEOPS PASTE COMPLETE'
        if(([regex]::Matches((Read-Serial).Substring($before),'(?im)^COPY C:\\[^\r\n]+ -> D:\\[^\r\n]+\r?$')).Count -ne 2){throw 'Group drag did not copy both'}
        Send-Keys 'backspace down ret' 'OPEN D:\'
        Chord 'a' 'FILES SELECTED 2'
        Send-Keys 'f11' 'FILES GUI RESTORED'
        # Normal frame at x=60,y=54; release on exposed desktop, forcing move.
        $before=(Read-Serial).Length
        Drag-File 250 188 32 450 @('shift')
        Wait-Serial 'DRAG DROP DESKTOP';Wait-Serial 'DESKTOP DROP QUEUED';Wait-Serial 'FILEOPS PASTE COMPLETE'
        if(([regex]::Matches((Read-Serial).Substring($before),'(?im)^MOVE D:\\[^\r\n]+ -> C:\\Desktop\\[^\r\n]+\r?$')).Count -ne 2){throw 'Group drag did not move both to desktop'}
        Start-Sleep -Milliseconds 350
        # Drag the fourth desktop item to the Files window, default cross-volume copy.
        Drag-File 32 280 400 300
        Wait-Serial 'DRAG DROP WINDOW';Wait-Serial 'FILES DROP QUEUED';Wait-Serial 'FILEOPS PASTE COMPLETE'
        # Link creation and undo/redo retain original contents.
        Drag-File 32 280 400 300 @('ctrl','shift')
        $dropOffset=$script:offset;Wait-Serial 'FILES DROP QUEUED';$script:offset=$dropOffset;Wait-Serial 'FILEOPS LINK CREATED';Wait-Serial 'FILEOPS PASTE COMPLETE'
        Chord 'z' 'FILEOPS UNDO COMPLETE';Chord 'y' 'FILEOPS REDO COMPLETE'
        Move-To 32 125;Double-Click-Left;Wait-Serial 'EDITOR GUI READY';Wait-Serial 'EDITOR NEW'
        Drag-File 32 280 400 300
        Wait-Serial 'DRAG DROP WINDOW';Wait-Serial 'EDITOR DROP RECEIVED';Wait-Serial 'EDIT C:\Desktop\HELLO.TXT'
        Screenshot 'drop-editor'
        Send-Keys 'esc' 'WM CLOSE';Wait-Serial 'READY'
        Send-Keys 'esc' 'WM CLOSE';Wait-Serial 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'esc' 'DESKTOP READY'
        Record-Result 'PASS Drag & Drop / Ctrl copy, default group copy, Shift move, retained desktop, Link, Undo/Redo, Editor'
    } -ramMiB 64
}
if($env:OS_QEMU_STOCK_GROUP -eq 'history-manager'){
    Invoke-Guest 'history-manager' {
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f4' 'TOOLS READY'
        Send-Keys 'end' 'TOOL SELECT IPC.APP'
        Send-Keys 'up' 'TOOL SELECT SYSCALL.APP'
        Send-Keys 'ret' 'SYSCALL TEXT READY'
        Send-Keys 'h'
        foreach($event in 'HISTORY COPY PASS','HISTORY MOVE PASS','HISTORY RENAME PASS','HISTORY TREE PASS','HISTORY BATCH STACK PASS','HISTORY CONFLICT PASS','HISTORY OVERWRITE BARRIER PASS','HISTORY PERMANENT BARRIER PASS','HISTORY FIXTURE PASS'){Wait-Serial $event 40}
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'home f2'
        Send-Keys 'backspace backspace backspace backspace backspace backspace backspace backspace backspace a l i a s dot l n k ret'
        Wait-Serial 'FILEOPS RENAMED'
        Invoke-Qmp 'send-key' @{keys=@(@{type='qcode';data='ctrl'},@{type='qcode';data='z'});'hold-time'=60}
        Wait-Serial 'FILEOPS UNDO COMPLETE'
        Start-Sleep -Milliseconds 250
        Send-Keys 'home'
        Send-Keys 'ret' 'FILES GUI READY';Wait-Serial 'READY'
        Invoke-Qmp 'send-key' @{keys=@(@{type='qcode';data='ctrl'},@{type='qcode';data='y'});'hold-time'=60}
        Wait-Serial 'FILEOPS REDO COMPLETE'
        Invoke-Qmp 'send-key' @{keys=@(@{type='qcode';data='ctrl'},@{type='qcode';data='z'});'hold-time'=60}
        Wait-Serial 'FILEOPS UNDO COMPLETE'
        Send-Keys 'ret' 'OPEN C:\'
        Send-Keys 'home' 'SELECT HELLO.TXT'
        Send-Keys 'f2' 'RENAME INPUT'
        Send-Keys 'end backspace backspace backspace backspace backspace backspace backspace backspace backspace u i dot t x t ret' 'FILEOPS RENAMED'
        Invoke-Qmp 'send-key' @{keys=@(@{type='qcode';data='ctrl'},@{type='qcode';data='z'});'hold-time'=60}
        Wait-Serial 'FILEOPS UNDO COMPLETE'
        Invoke-Qmp 'send-key' @{keys=@(@{type='qcode';data='ctrl'},@{type='qcode';data='y'});'hold-time'=60}
        Wait-Serial 'FILEOPS REDO COMPLETE'
        Send-Keys 't' 'TRANSFER UI READY'
        Send-Keys 'h' 'TRANSFER HISTORY READY'
        Screenshot 'file-history'
        Invoke-Qmp 'send-key' @{keys=@(@{type='qcode';data='ctrl'},@{type='qcode';data='z'});'hold-time'=60}
        Wait-Serial 'FILEOPS UNDO COMPLETE'
        Send-Keys 'esc esc' 'TRANSFER UI CLOSED'
        Wait-Serial 'READY'
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
        Start-Sleep -Milliseconds 350
        if((Read-Serial).Substring($script:offset) -match '(?m)^GRAPHICS END\r?$'){Wait-Serial 'DESKTOP READY'}else{Send-Keys 'esc' 'DESKTOP READY'}
        Record-Result 'PASS history manager / copy, move, rename, recursive copy, group recycle, stack, external change, overwrite and permanent barriers, Files/Desktop/Transfer UI'
    } -ramMiB 64
}
if($env:OS_QEMU_STOCK_GROUP -eq 'recycle-manager'){
    Invoke-Guest 'recycle-manager' {
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f4' 'TOOLS READY'
        Send-Keys 'end' 'TOOL SELECT IPC.APP'
        Send-Keys 'up' 'TOOL SELECT SYSCALL.APP'
        Send-Keys 'ret' 'SYSCALL TEXT READY'
        Send-Keys 'g' 'RECYCLE FIXTURE PASS'
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'b' 'RECYCLE UI READY'
        Screenshot 'recycle-bin'
        Send-Keys 'r' 'RECYCLE COMPLETE'
        Send-Keys 'esc' 'RECYCLE UI CLOSED'
        Send-Keys 'ret' 'OPEN C:\'
        Send-Keys 'home' 'SELECT HELLO.TXT'
        Send-Keys 'f2' 'RENAME INPUT'
        Send-Keys 'end backspace backspace backspace backspace backspace backspace backspace backspace backspace g u i dot t x t'
        Send-Keys 'ret' 'FILEOPS RENAMED'
        Send-Keys 'home'
        Send-Keys 'delete' 'DELETE CONFIRM'
        Send-Keys 'y' 'FILEOPS DELETE COMPLETE'
        Send-Keys 'b' 'RECYCLE UI READY'
        Send-Keys 'delete';Screenshot 'recycle-purge-confirm'
        Send-Keys 'ret' 'RECYCLE COMPLETE'
        Send-Keys 'esc' 'RECYCLE UI CLOSED'
        Send-Keys 'end up'
        Invoke-Qmp 'send-key' @{keys=@(@{type='qcode';data='shift'},@{type='qcode';data='delete'});'hold-time'=60}
        Wait-Serial 'DELETE CONFIRM';Send-Keys 'y' 'FILEOPS DELETE COMPLETE'
        Send-Keys 'd' 'OPEN C:\Desktop'
        Invoke-Qmp 'send-key' @{keys=@(@{type='qcode';data='ctrl'},@{type='qcode';data='a'});'hold-time'=60}
        Wait-Serial 'FILES SELECTED 3';Send-Keys 'delete' 'DELETE CONFIRM';Send-Keys 'y' 'FILEOPS DELETE COMPLETE'
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'esc' 'DESKTOP READY'
        Record-Result 'PASS recycle manager / group recycle, restore, conflict protection, rename, permanent recursive delete, FAT32/exFAT, GUI restore'
    } -ramMiB 64
}
if($env:OS_QEMU_STOCK_GROUP -eq 'recycle-desktop'){
    Invoke-Guest 'recycle-desktop' {
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'home f2'
        Send-Keys 'backspace backspace backspace backspace backspace backspace backspace backspace backspace a l i a s dot l n k ret'
        Wait-Serial 'FILEOPS RENAMED'
        Invoke-Qmp 'send-key' @{keys=@(@{type='qcode';data='ctrl'},@{type='qcode';data='a'});'hold-time'=60}
        Start-Sleep -Milliseconds 150
        Send-Keys 'delete ret'
        Wait-Serial 'FILEOPS RECYCLED';Wait-Serial 'FILEOPS RECYCLED';Wait-Serial 'FILEOPS RECYCLED'
        Wait-Serial 'FILEOPS DELETE COMPLETE'
        Send-Keys 'b' 'RECYCLE UI READY'
        Send-Keys 'r' 'RECYCLE COMPLETE'
        Send-Keys 'esc' 'RECYCLE UI CLOSED';Wait-Serial 'READY';Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'esc' 'DESKTOP READY'
        Record-Result 'PASS graphical Desktop rename, group delete and Recycle bin restore'
    } -ramMiB 64
}
if($env:OS_QEMU_STOCK_GROUP -eq 'transfer-manager'){
    if((Get-Content -LiteralPath "$guest\version.txt") -notcontains 'File Transfer Manager: 1.0'){throw 'Selected image predates transfer manager'}
    Invoke-Guest 'transfer-manager' {
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f4' 'TOOLS READY'
        Send-Keys 'end' 'TOOL SELECT IPC.APP'
        Send-Keys 'up' 'TOOL SELECT SYSCALL.APP'
        Send-Keys 'ret' 'SYSCALL TEXT READY'
        Send-Keys 'y' 'TRANSFER FIXTURE PASS'
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 't' 'TRANSFER UI READY'
        Screenshot 'transfer-conflict'
        $decisionOffset=$script:offset;Send-Keys 'a k' 'TRANSFER APPLY ALL';$script:offset=$decisionOffset
        Wait-Serial 'FILEOPS PASTE COMPLETE' 30
        Screenshot 'transfer-queue'
        Move-To 717 98;Click-Left;Wait-Serial 'WM MINIMIZE'
        Screenshot 'transfer-minimized'
        Move-To 370 582;Click-Left;Wait-Serial 'WM RESTORE'
        Screenshot 'transfer-restored'
        Send-Keys 'esc' 'TRANSFER UI CLOSED'
        Send-Keys 't' 'TRANSFER UI READY'
        Send-Keys 'home p' 'TRANSFER RESUME'
        Send-Keys 'down delete' 'TRANSFER CANCEL'
        Send-Keys 'esc' 'TRANSFER UI CLOSED'
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f4' 'TOOLS READY'
        Send-Keys 'end' 'TOOL SELECT IPC.APP'
        Send-Keys 'up' 'TOOL SELECT SYSCALL.APP'
        Send-Keys 'ret' 'SYSCALL TEXT READY'
        Send-Keys 'z' 'TRANSFER VERIFY PASS'
        Send-Keys 'esc' 'DESKTOP READY'
        Record-Result 'PASS Transfer Manager GUI / desktop launch, conflict dialog Apply all, queue survives close, resume and cancel, disk readback'
    } -ramMiB 64
}
if($env:OS_QEMU_STOCK_GROUP -eq 'recursive-fileops'){
    if((Get-Content -LiteralPath "$guest\version.txt") -notcontains 'Recursive File Operations: 1.0'){throw 'Selected image predates recursive operations'}
    Invoke-Guest 'recursive-fileops' {
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f4' 'TOOLS READY'
        Send-Keys 'end' 'TOOL SELECT IPC.APP'
        Send-Keys 'up' 'TOOL SELECT SYSCALL.APP'
        Send-Keys 'ret' 'SYSCALL TEXT READY'
        Send-Keys 'r'
        foreach($marker in 'FILEOPS TREE ANCESTRY PASS','FILEOPS TREE COPY PASS','FILEOPS TREE KEEP BOTH PASS','FILEOPS TREE MOVE PASS','FILEOPS TREE CANCEL PASS','FILEOPS TREE BATCH PASS','FILEOPS RECURSIVE PASS'){
            Wait-Serial $marker 60
        }
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'ret' 'FILES GUI READY';Wait-Serial 'READY'
        Send-Keys 'ret' 'OPEN C:\'
        Send-Keys 'end'
        Invoke-Qmp 'send-key' @{keys=@(@{type='qcode';data='ctrl'},@{type='qcode';data='c'});'hold-time'=60}
        Wait-Serial 'CLIPBOARD C:\FO-MOVED'
        Send-Keys 'd' 'OPEN C:\DESKTOP'
        Invoke-Qmp 'send-key' @{keys=@(@{type='qcode';data='ctrl'},@{type='qcode';data='v'});'hold-time'=60}
        Wait-Serial 'COPY C:\FO-MOVED -> C:\Desktop\FO-MOVED' 60
        Wait-Serial 'FILEOPS PASTE COMPLETE' 30
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
        Move-To 55 280;Click-Left;Start-Sleep -Milliseconds 200
        Invoke-Qmp 'send-key' @{keys=@(@{type='qcode';data='ctrl'},@{type='qcode';data='x'});'hold-time'=60}
        Wait-Serial 'DESKTOP CUT'
        Send-Keys 'home ret' 'FILES GUI READY';Wait-Serial 'READY'
        Send-Keys 'f11' 'FILES GUI MAXIMIZED'
        Move-To 50 190;Click-Left;Wait-Serial 'OPEN D:\'
        Invoke-Qmp 'send-key' @{keys=@(@{type='qcode';data='ctrl'},@{type='qcode';data='v'});'hold-time'=60}
        Wait-Serial 'MOVE C:\Desktop\FO-MOVED -> D:\FO-MOVED' 60
        Wait-Serial 'FILEOPS PASTE COMPLETE' 30
        Record-Result 'PASS recursive FileOps: nested and empty directories, 20 children, exact bytes/size, FAT alias ancestry, conflict/keep both, move, cancellation and managed batch; GUI Files copy and Desktop cut/paste'
    } -ramMiB 64
}
if((Test-StockGroup 'fileops') -and !$preFileOps){
Invoke-Guest 'fileops' {
    Send-Keys 'esc' 'DESKTOP READY'
    Send-Keys 'f4' 'TOOLS READY'
    Send-Keys 'end' 'TOOL SELECT IPC.APP'
    Send-Keys 'up' 'TOOL SELECT SYSCALL.APP'
    Send-Keys 'ret' 'SYSCALL TEXT READY'
    Send-Keys 'j'; Wait-Serial 'FILEOPS CHECK PASS' 40
    Send-Keys 'k' 'FILEOPS DETACHED QUEUED'
    Wait-Serial 'DESKTOP READY'
    Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'f4' 'SYSCALL GUI READY'
    Send-Keys 'n' 'FILEOPS DETACHED PASS'
    Send-Keys 'j'; Wait-Serial 'FILEOPS CHECK PASS' 40
    Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'esc' 'DESKTOP READY'
} -ramMiB 8
}
if($env:OS_QEMU_STOCK_GROUP -eq 'context-menu' -and $hasContextMenu){
Invoke-Guest 'context-menu' {
    function Right-Click {
        foreach($down in $true,$false){
            Invoke-Qmp 'input-send-event' @{events=@(@{type='btn';data=@{button='right';down=$down}})}
            Start-Sleep -Milliseconds 60
        }
    }
    Send-Keys 'esc' 'DESKTOP READY'
    Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'ret' 'FILES GUI READY'
    Wait-Serial 'READY'
    Send-Keys 'down ret' 'OPEN D:\'
    Start-Sleep -Milliseconds 650
    Send-Keys 'home ret' 'OPEN D:\Apps'
    Start-Sleep -Milliseconds 350
    Send-Keys 'ret' 'LOAD D:\Apps\Photo.app'
    Wait-Serial 'PHOTO OPEN D:\Photos\Lake.bmp' 15
    Wait-Serial 'PHOTO VIEWER READY'
    Send-Keys 'f11' 'PHOTO RESIZED'
    Move-To 200 100; Right-Click; Wait-Serial 'CONTEXT MENU OPEN'
    Screenshot 'context-menu-open'
    Add-Type -AssemblyName System.Drawing
    $bmp=[Drawing.Bitmap]::new("$directory\context-menu-open.png")
    try {
        $hits=0
        for($x=196;$x -lt 400;++$x){for($y=96;$y -lt 294;++$y){if(($bmp.GetPixel($x,$y).ToArgb() -band 0xffffff) -eq 0x7892a4){++$hits}}}
        if($hits -lt 100){throw 'Popup was not rendered in the guest surface'}
    } finally {$bmp.Dispose()}
    # Cut is disabled in this read-only client, then choose Copy by mouse.
    Move-To 220 169; Click-Left; Start-Sleep -Milliseconds 120
    Move-To 220 145; Click-Left; Wait-Serial 'CONTEXT MENU COPY PASS'
    Send-Keys 'right' 'PHOTO OPEN D:\Photos\Mountain-lake.png'
    Move-To 200 100; Right-Click; Wait-Serial 'CONTEXT MENU OPEN'
    Move-To 220 192; Click-Left; Wait-Serial 'PHOTO OPEN D:\Photos\Lake.bmp'
    Wait-Serial 'CONTEXT MENU PASTE PASS'
    # Clamp near the bottom/right edges, then open a submenu by keyboard.
    Move-To 785 530; Right-Click; Wait-Serial 'CONTEXT MENU OPEN'
    Send-Keys 'end right'
    Screenshot 'context-menu-submenu'
    Send-Keys 'end ret' 'CONTEXT MENU CUSTOM PASS'
    Send-Keys 'f7' 'CONTEXT MENU OPEN'
    Send-Keys 'esc' 'CONTEXT MENU DISMISS'
    Send-Keys 'f7' 'CONTEXT MENU OPEN'
    Move-To 20 100; Click-Left; Wait-Serial 'CONTEXT MENU DISMISS'
    # Click the title bar (outside the client); then focus another window.
    Send-Keys 'f7' 'CONTEXT MENU OPEN'
    Move-To 220 12; Click-Left; Wait-Serial 'CONTEXT MENU DISMISS'
    Send-Keys 'f7' 'CONTEXT MENU OPEN'
    Send-Keys 'f12'; Wait-Serial 'CONTEXT MENU DISMISS'
    Send-Keys 'f1' 'R3 WINDOW READY'
    Send-Keys 'esc' 'R3 WINDOW CLOSED'
    # A right click on the exposed portion of the inactive Photo Viewer
    # should focus it and deliver the same input, never activate Files.
    Move-To 785 530; Right-Click; Wait-Serial 'CONTEXT MENU OPEN'
    Screenshot 'context-menu-refocused'
    Send-Keys 'esc' 'CONTEXT MENU DISMISS'
    if($hasClipboardHistory){
        Invoke-Qmp 'send-key' @{keys=@(@{type='qcode';data='ctrl'},@{type='qcode';data='c'});'hold-time'=60}
        Wait-Serial 'PHOTO IMAGE COPY PASS'
        Invoke-Qmp 'send-key' @{keys=@(@{type='qcode';data='ctrl'},@{type='qcode';data='v'});'hold-time'=60}
        Wait-Serial 'PHOTO IMAGE PASTE PASS'
        Screenshot 'photo-clipboard-pasted'
        Record-Result 'PASS Photo Viewer typed image clipboard round trip'
    }
    Send-Keys 'esc' 'PHOTO VIEWER CLOSED'
    Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'esc' 'DESKTOP READY'
    $serial=Read-Serial
    foreach($marker in 'CONTEXT MENU COPY PASS','CONTEXT MENU PASTE PASS','CONTEXT MENU CUSTOM PASS'){
        if([regex]::Matches($serial,'(?m)^'+[regex]::Escape($marker)+'\r?$').Count -ne 1){throw "Menu command not dispatched exactly once: $marker"}
    }
    if([regex]::Matches($serial,'(?m)^CONTEXT MENU DISMISS\r?$').Count -ne 5 -or
       [regex]::Matches($serial,'(?m)^PHOTO VIEWER CLOSED\r?$').Count -ne 1){throw 'Menu close or owner lifecycle failed'}
    Record-Result 'PASS Context Menu / real right click, disabled Cut, Copy/Paste via Clipboard.lib, nested custom command, Escape, outside clicks and focus'
} -ramMiB 64
}
if($env:OS_QEMU_STOCK_GROUP -eq 'desktop-selection'){
    if((Get-Content -LiteralPath "$guest\version.txt") -notcontains 'File Selection UI: 1.0'){throw 'Selected image predates File Selection UI'}
    Invoke-Guest 'desktop-selection' {
        function Chord([string]$key){
            Invoke-Qmp 'send-key' @{keys=@(@{type='qcode';data='ctrl'},@{type='qcode';data=$key});'hold-time'=60}
            Start-Sleep -Milliseconds 180
        }
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
        Chord 'a';Screenshot 'desktop-all-selected'
        Move-To 32 124
        Invoke-Qmp 'input-send-event' @{events=@(@{type='key';data=@{down=$true;key=@{type='qcode';data='ctrl'}}})}
        Start-Sleep -Milliseconds 100;Click-Left;Start-Sleep -Milliseconds 100
        Invoke-Qmp 'input-send-event' @{events=@(@{type='key';data=@{down=$false;key=@{type='qcode';data='ctrl'}}})}
        Start-Sleep -Milliseconds 150;Screenshot 'desktop-deselected-editor'
        Chord 'c';Wait-Serial 'DESKTOP COPY'
        Send-Keys 'home ret' 'FILES GUI READY';Wait-Serial 'READY'
        Send-Keys 'down ret' 'OPEN D:\'
        Chord 'v';Wait-Serial 'FILEOPS PASTE COMPLETE' 30
        $seen=Read-Serial
        if($seen -notmatch '(?im)^COPY C:\\Desktop\\FILES\.LNK -> D:\\FILES\.LNK\r?$' -or $seen -notmatch '(?im)^COPY C:\\Desktop\\SETTINGS\.LNK -> D:\\SETTINGS\.LNK\r?$' -or $seen -match '(?im)^COPY C:\\Desktop\\EDITOR\.LNK'){throw 'Foreground desktop Ctrl+A/Ctrl-click did not preserve exact membership'}
        Record-Result 'PASS foreground desktop Ctrl+A, Ctrl-click deselect, Ctrl+C and two exact link copies'
    } -ramMiB 64
}
if($env:OS_QEMU_STOCK_GROUP -eq 'multi-selection'){
    if((Get-Content -LiteralPath "$guest\version.txt") -notcontains 'File Selection UI: 1.0'){throw 'Selected image predates File Selection UI'}
    Invoke-Guest 'multi-selection' {
        function Chord([string]$key,[string]$expected=''){
            Invoke-Qmp 'send-key' @{keys=@(@{type='qcode';data='ctrl'},@{type='qcode';data=$key});'hold-time'=60}
            Start-Sleep -Milliseconds 180;if($expected){Wait-Serial $expected}
        }
        function Modified-Click([string]$modifier,[int]$x,[int]$y){
            Move-To $x $y
            Invoke-Qmp 'input-send-event' @{events=@(@{type='key';data=@{down=$true;key=@{type='qcode';data=$modifier}}})}
            Start-Sleep -Milliseconds 100;Click-Left;Start-Sleep -Milliseconds 100
            Invoke-Qmp 'input-send-event' @{events=@(@{type='key';data=@{down=$false;key=@{type='qcode';data=$modifier}}})}
            Start-Sleep -Milliseconds 150
        }
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'ret' 'FILES GUI READY';Wait-Serial 'READY'
        Send-Keys 'ret' 'OPEN C:\'
        Send-Keys 'f11' 'FILES GUI MAXIMIZED'
        Move-To 250 132;Click-Left;Start-Sleep -Milliseconds 150
        Modified-Click 'ctrl' 250 158;Wait-Serial 'FILES SELECTED 2'
        Modified-Click 'ctrl' 250 158;Wait-Serial 'FILES SELECTED 1'
        Modified-Click 'shift' 250 132;Wait-Serial 'FILES SELECTED 2'
        Screenshot 'files-two-selected'
        Chord 'c' 'COPY GROUP 2'
        Send-Keys 'backspace down ret' 'OPEN D:\'
        Chord 'v';Wait-Serial 'FILEOPS PASTE COMPLETE' 30
        $seen=Read-Serial
        if($seen -notmatch '(?im)^COPY C:\\HELLO\.TXT -> D:\\HELLO\.TXT\r?$' -or ([regex]::Matches($seen,'(?im)^COPY C:\\[^\r\n]+ -> D:\\[^\r\n]+\r?$')).Count -lt 2){throw 'Two-file clipboard copy did not commit'}
        Chord 'a' 'FILES SELECTED 2'
        Chord 'x' 'CUT GROUP 2'
        Send-Keys 'f11' 'FILES GUI RESTORED'
        Move-To 32 400;Click-Left;Start-Sleep -Milliseconds 200
        Chord 'v';Wait-Serial 'DESKTOP PASTE QUEUED' 12;Wait-Serial 'FILEOPS PASTE COMPLETE' 30
        if(([regex]::Matches((Read-Serial),'(?im)^MOVE D:\\[^\r\n]+ -> C:\\Desktop\\[^\r\n]+\r?$')).Count -ne 2){throw 'Retained desktop did not move both files'}
        Start-Sleep -Milliseconds 350
        # Fourth and fifth icons on the retained desktop are the copied files.
        Move-To 32 280;Click-Left;Start-Sleep -Milliseconds 150
        Modified-Click 'shift' 32 358
        Screenshot 'desktop-two-selected'
        Chord 'c' 'DESKTOP COPY'
        # Return to Files with a focus click; Paste both files back to D.
        Move-To 500 300;Click-Left;Start-Sleep -Milliseconds 250
        Chord 'v';Wait-Serial 'FILEOPS PASTE COMPLETE' 30
        if(([regex]::Matches((Read-Serial),'(?im)^COPY C:\\Desktop\\[^\r\n]+ -> D:\\[^\r\n]+\r?$')).Count -ne 2){throw 'Desktop group copy did not commit'}
        # Two existing regular targets: ordinary Paste now asks the manager.
        Send-Keys 'backspace up ret' 'OPEN C:\'
        if((Get-Content -LiteralPath "$guest\version.txt") -contains 'File Transfer Manager: 1.0'){
            Send-Keys 'home';Invoke-Qmp 'send-key' @{keys=@(@{type='qcode';data='shift'},@{type='qcode';data='down'});'hold-time'=60};Wait-Serial 'FILES SELECTED 2'
            Chord 'c' 'COPY GROUP 2'
            Send-Keys 'backspace down ret' 'OPEN D:\'
            Chord 'v';Wait-Serial 'TRANSFER UI READY'
            $decisionOffset=$script:offset;Send-Keys 'a s' 'TRANSFER APPLY ALL';$script:offset=$decisionOffset;Wait-Serial 'FILEOPS PASTE INCOMPLETE'
            Send-Keys 'esc' 'TRANSFER UI CLOSED'
            Chord 'v';Wait-Serial 'TRANSFER UI READY'
            $decisionOffset=$script:offset;Send-Keys 'a r' 'TRANSFER APPLY ALL';$script:offset=$decisionOffset;Wait-Serial 'FILEOPS PASTE COMPLETE'
            Send-Keys 'esc' 'TRANSFER UI CLOSED'
            Record-Result 'PASS multi-selection / Ctrl-click, Shift-click, Ctrl+A/C/X/V, retained desktop focus, interactive Skip/Replace all'
        }else{
            Chord 'a';Wait-Serial 'FILES SELECTED 4'
            Chord 'c' 'COPY GROUP 4'
            Send-Keys 'backspace down ret' 'OPEN D:\'
            Chord 'v';Wait-Serial 'FILES PASTE BLOCKED' -Prefix
            if(([regex]::Matches((Read-Serial),'(?m)^FILEOPS PASTE QUEUED\r?$')).Count -ne 3){throw 'Conflicting selection queued a partial transfer'}
            Record-Result 'PASS multi-selection / Ctrl-click, Shift-click, Ctrl+A/C/X/V, retained desktop focus, atomic conflict rejection'
        }
    } -ramMiB 64
}
if($env:OS_QEMU_STOCK_GROUP -eq 'files-context' -and $hasFileClipboardUI){
Invoke-Guest 'files-context' {
    function Right-Click {
        foreach($down in $true,$false){
            Invoke-Qmp 'input-send-event' @{events=@(@{type='btn';data=@{button='right';down=$down}})}
            Start-Sleep -Milliseconds 60
        }
    }
    Send-Keys 'esc' 'DESKTOP READY'
    Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'ret' 'FILES GUI READY'
    Wait-Serial 'READY'
    Send-Keys 'ret' 'OPEN C:\'
    Send-Keys 'f11' 'FILES GUI MAXIMIZED'
    Move-To 250 132; Right-Click; Wait-Serial 'FILES CONTEXT MENU OPEN'
    Screenshot 'files-copy-menu'
    Send-Keys 'home down ret' 'CLIPBOARD C:\HELLO.TXT'
    Send-Keys 'backspace down ret' 'OPEN D:\'
    Move-To 250 200; Right-Click; Wait-Serial 'FILES CONTEXT MENU OPEN'
    Send-Keys 'home ret'
    Wait-Serial 'FILEOPS PASTE COMPLETE' 20
    if((Read-Serial) -notmatch '(?im)^COPY C:\\HELLO\.TXT -> D:\\HELLO\.TXT\r?$'){throw 'Copy did not commit'}
    Move-To 250 132; Right-Click; Wait-Serial 'FILES CONTEXT MENU OPEN'
    Send-Keys 'home down down ret' 'CUT CLIPBOARD D:\HELLO.TXT'
    Send-Keys 'f11' 'FILES GUI RESTORED'
    # Leave Files open: the retained desktop must accept the right click.
    Move-To 32 400; Right-Click; Wait-Serial 'DESKTOP CONTEXT MENU OPEN'
    Screenshot 'desktop-paste-menu'
    # The additional Search item introduces menu scrolling on 800x600.
    $pasteY=if((Get-Content -LiteralPath "$guest\version.txt") -contains "File Search API: 1.0"){416}else{403}
    Move-To 70 $pasteY; Click-Left
    Wait-Serial 'FILEOPS PASTE COMPLETE' 20
    $seen=Read-Serial
    if($seen -notmatch '(?im)^MOVE D:\\HELLO\.TXT -> C:\\Desktop\\HELLO\.TXT\r?$' -or $seen -notmatch '(?m)^FILEOPS CUT CONSUMED\r?$'){throw 'Desktop move or Cut consumption failed'}
    Start-Sleep -Milliseconds 500
    Screenshot 'desktop-after-paste'
    Send-Keys 'd' 'OPEN C:\DESKTOP'
    Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
    # The foreground Shell uses the same clipboard. Copy the fourth icon
    # (the new file), then attempt Paste on the same desktop; no overwrite.
    Move-To 55 280; Right-Click; Wait-Serial 'DESKTOP CONTEXT MENU OPEN'
    Screenshot 'desktop-copy-menu'
    Send-Keys 'home down ret' 'DESKTOP COPY'
    Move-To 300 300; Right-Click; Wait-Serial 'DESKTOP CONTEXT MENU OPEN'
    if((Get-Content -LiteralPath "$guest\version.txt") -contains 'File Transfer Manager: 1.0'){
        Send-Keys 'home ret' 'TRANSFER UI READY'
        Send-Keys 's' 'TRANSFER SKIP'
        Send-Keys 'esc' 'TRANSFER UI CLOSED'
    }else{
        Send-Keys 'home ret' 'DESKTOP PASTE BLOCKED'
        Send-Keys 'home ret' 'FILES GUI READY'
        Wait-Serial 'READY'
    }
    Send-Keys 'f11' 'FILES GUI MAXIMIZED'
    # Navigate to D: using the fixed sidebar and paste the desktop file.
    Move-To 50 190; Click-Left; Wait-Serial 'OPEN D:\'
    Move-To 250 200; Right-Click; Wait-Serial 'FILES CONTEXT MENU OPEN'
    Send-Keys 'home ret'; Wait-Serial 'FILEOPS PASTE COMPLETE' 20
    if((Read-Serial) -notmatch '(?im)^COPY C:\\Desktop\\HELLO\.TXT -> D:\\HELLO\.TXT\r?$'){throw 'Copy from Desktop did not commit'}
    Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'esc' 'DESKTOP READY'
    Record-Result 'PASS Files and Desktop / real right click, shared clipboard, background copy and Cut/Paste while Files stays open'
} -ramMiB 64
}
if(Test-StockGroup 'applications'){
Invoke-Guest 'applications' {
    Send-Keys 'esc' 'DESKTOP READY'
    Send-Keys 'f4' 'TOOLS READY'
    Send-Keys 'end' 'TOOL SELECT IPC.APP'
    Send-Keys 'up up' 'TOOL SELECT FILEINFO.APP'
    Send-Keys 'ret' 'TOOL START FILEINFO.APP'
    if ((Read-Serial) -notmatch '(?m)^FILEINFO OK\r?$') { Wait-Serial 'FILEINFO OK' }
    Send-Keys 'down' 'TOOL SELECT SYSCALL.APP'
    Send-Keys 'ret' 'SYSCALL TEXT READY'
    Send-Keys 'a' 'APP CHECK PASS'
    Screenshot 'application-text'
    Send-Keys 'o' 'APP ORPHAN ARMED'
    Wait-Serial 'DESKTOP READY'
    Wait-Serial 'APP ORPHAN PASS'
    Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'f4' 'SYSCALL GUI READY'
    Send-Keys 'a' 'APP CHECK PASS'
    Screenshot 'application-graphics'
    Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'esc' 'DESKTOP READY'
} -ramMiB 3
# Move from an arbitrary cursor position to exact coordinates using bounded PS/2 packets.
# Open the Editor shortcut as the first graphical application, before Files
# has ever initialized the native GUI backend. Exercise the actual open dialog.
}
if($env:OS_QEMU_STOCK_GROUP -eq 'editor-clipboard'){
Invoke-Guest 'editor-clipboard' {
    function Chord([string]$modifier,[string]$key,[string]$expected='') {
        Invoke-Qmp 'send-key' @{keys=@(@{type='qcode';data=$modifier},@{type='qcode';data=$key});'hold-time'=60}
        Start-Sleep -Milliseconds 150
        if($expected){Wait-Serial $expected}
    }
    function Right-Click {
        foreach($down in $true,$false){Invoke-Qmp 'input-send-event' @{events=@(@{type='btn';data=@{button='right';down=$down}})};Start-Sleep -Milliseconds 60}
    }
    Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'ret' 'FILES GUI READY';Wait-Serial 'READY'
    Send-Keys 'ret' 'OPEN C:\'
    Send-Keys 'f5' 'CLIPBOARD C:\HELLO.TXT'
    Send-Keys 'down ret' 'EDITOR GUI READY'
    Wait-Serial 'EDIT C:\Привіт.txt'
    Chord 'ctrl' 'a' 'EDITOR SELECT ALL'
    Chord 'ctrl' 'v' 'EDITOR PASTE BLOCKED' # file-list clipboard cannot replace selected text
    Screenshot 'editor-selected-utf8'
    Chord 'ctrl' 'c' 'EDITOR COPY'
    # Click the exposed desktop's Editor shortcut while two windows remain open.
    Move-To 32 124;Double-Click-Left;Wait-Serial 'EDITOR GUI READY';Wait-Serial 'EDITOR NEW'
    Chord 'ctrl_r' 'v' 'EDITOR PASTE'
    # Shift+Left selects the CRLF as a unit, Cut removes it, and Paste restores it.
    Chord 'shift' 'left'
    Chord 'ctrl' 'x' 'EDITOR CUT'
    Send-Keys 'f2' 'EDITOR SAVE AS';Wait-Serial 'FILE DIALOG WINDOW READY'
    Send-Keys 'c l i p c u t dot t x t ret' 'SAVED C:\clipcut.txt'
    Chord 'ctrl' 'v' 'EDITOR PASTE'
    Send-Keys 'f4' 'EDITOR SAVE AS';Wait-Serial 'FILE DIALOG WINDOW READY'
    Send-Keys 'c l i p o u t dot t x t ret' 'SAVED C:\clipout.txt'
    # Mouse selection of the first Cyrillic code point, then context-menu Copy.
    Send-Keys 'f11';Start-Sleep -Milliseconds 250
    Move-To 18 72
    Invoke-Qmp 'input-send-event' @{events=@(@{type='btn';data=@{button='left';down=$true}})}
    Start-Sleep -Milliseconds 80;Move-Pointer 9 0;Start-Sleep -Milliseconds 150
    Invoke-Qmp 'input-send-event' @{events=@(@{type='btn';data=@{button='left';down=$false}})}
    Start-Sleep -Milliseconds 150;Screenshot 'editor-mouse-selected'
    Add-Type -AssemblyName System.Drawing
    $bmp=[Drawing.Bitmap]::new("$directory\editor-mouse-selected.png")
    try {if(($bmp.GetPixel(21,83).ToArgb() -band 0xffffff) -ne 0xb8dcea){throw 'Selected glyph background not rendered'}}finally{$bmp.Dispose()}
    Right-Click;Wait-Serial 'EDITOR CONTEXT MENU OPEN';Screenshot 'editor-clipboard-menu'
    Send-Keys 'home ret' 'EDITOR COPY'
    Chord 'ctrl' 'a' 'EDITOR SELECT ALL'
    Chord 'ctrl' 'v' 'EDITOR PASTE'
    Send-Keys 'f4' 'EDITOR SAVE AS';Wait-Serial 'FILE DIALOG WINDOW READY'
    Send-Keys 'c l i p c h dot t x t ret' 'SAVED C:\clipch.txt'
    Send-Keys 'esc' 'WM CLOSE'
    Send-Keys 'esc' 'WM CLOSE'
    Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'esc' 'DESKTOP READY'
    Send-Keys 'home down ret' 'EDITOR TEXT READY';Wait-Serial 'EDITOR NEW'
    Chord 'ctrl' 'v' 'EDITOR PASTE'
    Send-Keys 'f2' 'EDITOR SAVE AS'
    Send-Keys 'c l i p t e x t dot t x t ret' 'SAVED C:\cliptext.txt'
    Send-Keys 'esc' 'DESKTOP READY'
} -ramMiB 64
# Independent FAT32 byte-level readback of the bytes saved through Editor.
$original="Привіт, світе!`r`n"
foreach($case in @(@{sfn='CLIPCUT TXT';expected=$original.Substring(0,$original.Length-2)},@{sfn='CLIPOUT TXT';expected=$original},@{sfn='CLIPCH  TXT';expected=$original.Substring(0,1)},@{sfn='CLIPTEXTTXT';expected=$original.Substring(0,1)})){
    $result=& "$root\tools\verify-system.ps1" -Directory $directory -Guest $guest -ProbeRootSfn $case.sfn
    $hex=[BitConverter]::ToString([Text.Encoding]::UTF8.GetBytes($case.expected))
    if($result -notmatch ('ROOT PROBE HEX='+[regex]::Escape($hex)+' SHA256=')){throw "Incorrect saved bytes for $($case.sfn): $result"}
    Record-Result "PASS Clipboard Editor byte readback $($case.sfn) $hex"
}
Record-Result 'PASS Editor clipboard / actual Ctrl+C/X/V/A, Shift selection, mouse selection, menu Copy, file-data rejection, independent Ring 3 clients and text mode'
}
if($env:OS_QEMU_STOCK_GROUP -eq 'clipboard-history'){
    if(!$hasClipboardHistory){throw 'Selected image predates Clipboard History'}
    Invoke-Guest 'clipboard-history' {
        function Chord([string]$key,[string]$expected=''){
            Invoke-Qmp 'send-key' @{keys=@(@{type='qcode';data='ctrl'},@{type='qcode';data=$key});'hold-time'=60}
            Start-Sleep -Milliseconds 150
            if($expected){Wait-Serial $expected}
        }
        Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'down ret' 'EDITOR GUI READY';Wait-Serial 'EDITOR NEW'
        Send-Keys 'a';Chord 'a' 'EDITOR SELECT ALL';Chord 'c' 'EDITOR COPY'
        Send-Keys 'b';Chord 'a' 'EDITOR SELECT ALL';Chord 'c' 'EDITOR COPY'
        Move-To 200 180
        foreach($down in $true,$false){Invoke-Qmp 'input-send-event' @{events=@(@{type='btn';data=@{button='right';down=$down}})};Start-Sleep -Milliseconds 60}
        Wait-Serial 'EDITOR CONTEXT MENU OPEN'
        Send-Keys 'home down down down right home'
        Screenshot 'clipboard-history-menu'
        Send-Keys 'ret' 'CLIP HISTORY RESTORE'
        Chord 'a' 'EDITOR SELECT ALL';Chord 'v' 'EDITOR PASTE'
        Send-Keys 'f2' 'EDITOR SAVE AS';Wait-Serial 'FILE DIALOG WINDOW READY'
        Send-Keys 'h i s t o r y dot t x t ret' 'SAVED C:\history.txt'
        Send-Keys 'esc' 'WM CLOSE'
        Send-Keys 'esc' 'DESKTOP READY'
    } -ramMiB 64
    $result=& "$root\tools\verify-system.ps1" -Directory $directory -Guest $guest -ProbeRootSfn 'HISTORY TXT'
    if($result -notmatch 'ROOT PROBE HEX=61 SHA256='){throw "History restore did not produce the original byte: $result"}
    Record-Result 'PASS clipboard history restored through Editor context menu, then pasted and saved, verified byte 61'
}
if($env:OS_QEMU_STOCK_GROUP -eq 'editor-clipboard-large'){
    Push-Location -LiteralPath $directory
    try {& "$build\x64\tests\Release\fs_checks.exe" large-editor-write;if($LASTEXITCODE){throw 'Cannot prepare large Editor fixture'}}finally{Pop-Location}
    Invoke-Guest 'editor-clipboard-large' {
        function Chord([string]$key,[string]$expected) {
            Invoke-Qmp 'send-key' @{keys=@(@{type='qcode';data='ctrl'},@{type='qcode';data=$key});'hold-time'=60}
            Wait-Serial $expected 20
        }
        Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'home down ret' 'EDITOR GUI READY';Wait-Serial 'EDITOR NEW'
        Send-Keys 'f3' 'EDITOR OPEN';Wait-Serial 'FILE DIALOG WINDOW READY'
        Send-Keys 'l a r g e minus e d i t o r dot t x t ret' 'EDIT C:\large-editor.txt'
        Chord 'a' 'EDITOR SELECT ALL';Chord 'c' 'EDITOR COPY'
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'home down ret' 'EDITOR TEXT READY';Wait-Serial 'EDITOR NEW'
        Chord 'v' 'EDITOR PASTE'
        Send-Keys 'x f2' 'EDITOR SAVE AS'
        Send-Keys 'l a r g e minus e d i t o r dot t x t ret' 'EDITOR REPLACE?'
        Send-Keys 'y' 'EDITOR VERSION REPLACE?'
        Send-Keys 'y' 'SAVED C:\large-editor.txt'
        Send-Keys 'esc' 'DESKTOP READY'
    } -ramMiB 64
    Push-Location -LiteralPath $directory
    try {$result=& "$build\x64\tests\Release\fs_checks.exe" large-editor-verify;if($LASTEXITCODE){throw 'Large clipboard byte verification failed'};Record-Result ($result -join "`n")}finally{Pop-Location}
    Record-Result 'PASS large Editor clipboard / copied a >16 KiB Unicode document from GUI to a fresh text-mode Editor, grew storage and verified all saved bytes'
}
if(Test-StockGroup 'editor'){
Invoke-Guest 'editor-shell' {
    Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
    Move-To 54 128
    Double-Click-Left
    Wait-Serial 'GDI BACKEND READY'
    Wait-Serial 'GUI BACKEND READY'
    Wait-Serial 'EDITOR GUI READY'
    Wait-Serial 'EDITOR NEW'
    Check-Desktop 'editor-shell-open' 800 600
    Assert-TaskSlots 'editor-shell-open' 1
    Send-Keys 't o p'
    Send-Keys (('ret ' * 25).Trim())
    Send-Keys 'b o t t o m'
    Move-To 300 260;Screenshot 'editor-scroll-bottom'
    for($i=0;$i -lt 5;$i++){
        foreach($down in $true,$false){Invoke-Qmp 'input-send-event' @{events=@(@{type='btn';data=@{button='wheel-up';down=$down}})}}
        Start-Sleep -Milliseconds 100
    }
    Screenshot 'editor-scroll-top'
    Add-Type -AssemblyName System.Drawing
    function Top-Ink([string]$name){
        $img=[Drawing.Bitmap]::new("$directory\$name.png")
        try{$ink=0;for($y=124;$y -lt 145;$y++){for($x=80;$x -lt 130;$x++){if($img.GetPixel($x,$y).R -lt 130){$ink++}}};return $ink}finally{$img.Dispose()}
    }
    if((Top-Ink 'editor-scroll-bottom') -ne 0 -or (Top-Ink 'editor-scroll-top') -lt 10){throw 'Editor wheel did not reveal the first line'}
    Move-To 723 138;Drag-Window 0 150 '';Screenshot 'editor-scroll-drag'
    if((Top-Ink 'editor-scroll-drag') -ne 0){throw 'Editor scrollbar drag did not leave the first line'}
    Invoke-Qmp 'send-key' @{keys=@(@{type='qcode';data='ctrl'},@{type='qcode';data='a'});'hold-time'=60}
    Wait-Serial 'EDITOR SELECT ALL';Send-Keys 'backspace'
    Record-Result 'PASS Editor wheel and scrollbar thumb scroll the document without editing it'
    # A newly typed document is saved without overwriting an existing file.
    Send-Keys 'n e w f2' 'EDITOR SAVE AS'
    Send-Keys 'n e w d o c dot t x t ret' 'SAVED C:\newdoc.txt'
    Send-Keys 'f3' 'EDITOR OPEN'
    Send-Keys 'h e l l o dot t x t ret' 'EDIT C:\hello.txt'
    Check-Desktop 'editor-shell-document' 800 600
    Assert-TaskSlots 'editor-shell-document' 1
    Send-Keys 'x esc' 'EDIT DISCARD?'
    Send-Keys 'y' 'SHELL 800x600x32 TASKBAR'
    if((Read-Serial) -match '(?m)^EDITOR TEXT READY\r?$'){throw 'Editor used text UI in a native GUI mode'}
    # Other graphical apps still work when the Editor was opened first.
    Send-Keys 'ret' 'FILES GUI READY'
    Wait-Serial 'READY'
    Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
    # Unsupported compact video retains the existing projected text fallback.
    Send-Keys 'f6' 'SHELL 1024x768x32 TASKBAR'
    Send-Keys 'f6' 'SHELL 640x480x32 TASKBAR'
    Send-Keys 'f6' 'SHELL 320x200x8 TASKBAR'
    Send-Keys 'right ret' 'EDITOR TEXT READY'
    Wait-Serial 'EDITOR NEW'
    Check-Desktop 'editor-shell-compact' 320 200
    Send-Keys 'esc' 'SHELL 320x200x8 TASKBAR'
    Send-Keys 'esc' 'DESKTOP READY'
} -temporary
Record-Result 'PASS first graphical Editor shortcut, blank document, Save as, Open, Files after Editor and compact fallback'
}
# Exercise genuine PS/2 click/release pairs in the Ring 3 Files window.
if(Test-StockGroup 'double-click'){
Invoke-Guest 'double-click' {
    Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'ret' 'FILES GUI READY'
    Wait-Serial 'READY'
    Send-Keys 'f11' 'FILES GUI MAXIMIZED'
    Move-To 220 132
    Click-Left
    Start-Sleep -Milliseconds 650
    if((Read-Serial) -match '(?m)^OPEN C:\\\r?$'){throw 'A single click opened the drive'}
    Click-Left
    Start-Sleep -Milliseconds 650
    if((Read-Serial) -match '(?m)^OPEN C:\\\r?$'){throw 'Slow clicks opened the drive'}
    Click-Left
    Start-Sleep -Milliseconds 75
    Click-Left
    Wait-Serial 'FILES DOUBLE CLICK'
    Wait-Serial 'OPEN C:\'
    Screenshot 'double-click-drive'
    # Current test system volume has EFI before OS and Desktop.
    Move-To 220 210
    Click-Left
    Start-Sleep -Milliseconds 75
    Click-Left
    Wait-Serial 'FILES DOUBLE CLICK'
    Wait-Serial 'OPEN C:\OS'
    Screenshot 'double-click-folder'
    Send-Keys 'backspace' 'OPEN C:\'
    Move-To 220 236
    Click-Left
    Start-Sleep -Milliseconds 75
    Click-Left
    Wait-Serial 'FILES DOUBLE CLICK'
    Wait-Serial 'OPEN C:\DESKTOP'
    Move-To 220 184
    Click-Left
    Start-Sleep -Milliseconds 75
    Click-Left
    Wait-Serial 'FILES DOUBLE CLICK'
    Wait-Serial 'SHORTCUT OPEN SETTINGS.APP'
    Wait-Serial 'SETTINGS READY'
    Send-Keys 'esc' 'READY'
    Send-Keys 'backspace' 'OPEN C:\'
    Move-To 220 132
    Click-Left
    Start-Sleep -Milliseconds 75
    Click-Left
    Wait-Serial 'FILES DOUBLE CLICK'
    Wait-Serial 'EDITOR GUI READY'
    Wait-Serial 'EDIT C:\HELLO.TXT'
    Screenshot 'double-click-file'
    Send-Keys 'esc' 'WM CLOSE'
    Wait-Serial 'WINDOW Files'
    Wait-Serial 'READY'
    Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'esc' 'DESKTOP READY'
}
Record-Result 'PASS double-click: single and delayed clicks do not open, drive/folder/shortcut/file open via PS/2'
}
if(Test-StockGroup 'windows'){
Invoke-Guest 'windows' {
    Send-Keys 'ret' 'OPEN C:\'
    Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
    Screenshot 'wm-desktop'
    Assert-TaskSlots 'wm-desktop' 0
    Send-Keys 'ret' 'FILES GUI READY'
    Wait-Serial 'READY'
    Screenshot 'wm-one-window'
    Assert-TaskSlots 'wm-one-window' 1
    Assert-DesktopRegion 'wm-desktop' 'wm-one-window'
    Send-Keys 'ret' 'EDIT C:\HELLO.TXT'
    Screenshot 'wm-two-windows'
    Assert-TaskSlots 'wm-two-windows' 2
    Assert-DesktopRegion 'wm-desktop' 'wm-two-windows'
    Move-To 140 94
    Drag-Window 20 15 'WM MOVED'
    Move-To 133 98
    Drag-Window 30 20 'WM RESIZED'
    Screenshot 'wm-moved-resized'
    # 800x600 editor now has frame=(162,117,630,438), right=792.
    Move-To 714 128
    Click-Left
    Wait-Serial 'WM MINIMIZE'
    Screenshot 'wm-minimized'
    Assert-TaskSlots 'wm-minimized' 2
    Assert-DesktopRegion 'wm-desktop' 'wm-minimized'
    Move-To 335 581
    Click-Left
    Wait-Serial 'WM RESTORE'
    Screenshot 'wm-restored'
    Assert-TaskSlots 'wm-restored' 2
    Assert-DesktopRegion 'wm-desktop' 'wm-restored'
    Send-Keys 'f12' 'WM FOCUS'
    Send-Keys 'down'
    Send-Keys 'f3' 'EDITOR GUI READY'
    Screenshot 'wm-three-windows'
    Assert-TaskSlots 'wm-three-windows' 3
    Send-Keys 'f12' 'WM FOCUS'
    Send-Keys 'esc' 'WM CLOSE'
    # Files exited; both independent editor stacks are still alive.
    Send-Keys 'f12' 'WM FOCUS'
    Send-Keys 'esc' 'WM CLOSE'
    Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'esc' 'DESKTOP READY'
} -ramMiB 3
}
if(Test-StockGroup 'cache'){
Invoke-Guest 'ram-cache' {
    Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'ret' 'FILES GUI CACHED'
    Wait-Serial 'READY'
    Send-Keys 'f8' 'SETTINGS READY'
    Screenshot 'ram-settings'
    Send-Keys 'f1' 'TASK LIST READY'
    Screenshot 'tasks-graphics'
    Send-Keys 'esc' 'READY'
} -ramMiB 8 -smallVideo
if ($testIso) {
    Invoke-Guest 'ram-iso' {
        Send-Keys 'f8' 'SETTINGS READY'
        Screenshot 'iso-settings'
        Send-Keys 'f1' 'TASK LIST READY'
        Screenshot 'tasks-text'
    } -ramMiB 128 -cdBoot
} else { Record-Result 'SKIP ISO memory check, HDD-only build' }
}
if(Test-StockGroup 'storage'){
Record-Result 'HDD acceptance / 64 MiB / no CD attached'
Invoke-Guest '01-forward' {
    if ((Read-Serial) -notmatch '(?m)^DRIVE C: FAT32\r?$' -or
        (Read-Serial) -notmatch '(?m)^DRIVE D: exFAT\r?$') { throw 'Drive list missing a mounted volume' }
    Check-Desktop 'boot' 720 400
    Send-Keys 'esc' 'DESKTOP READY'
    Check-Desktop 'returned-desktop' 720 400
    Send-Keys 'ret' 'READY'
    Send-Keys 'ret' 'OPEN C:\'
    Screenshot 'c-root'
    Send-Keys 'down down' 'SELECT OS'
    Screenshot 'system-folder'
    Send-Keys 'ret' 'OPEN C:\OS'
    Send-Keys 'up' 'SELECT KERNEL.BIN'
    Screenshot 'system-files'
    Send-Keys 'f2' 'INFO C:\OS\KERNEL.BIN'
    Wait-Serial 'ATTR HSRA'
    Screenshot 'kernel-info'
    Send-Keys 'esc down' 'SELECT VERSION.TXT'
    Send-Keys 'f3' 'VIEW C:\OS\VERSION.TXT'
    Screenshot 'version'
    Send-Keys 'esc f4' 'BLOCKED System folder protected'
    Send-Keys 'down' 'SELECT DRIVERS'
    Send-Keys 'ret' 'OPEN C:\OS\DRIVERS'
    Send-Keys 'up' 'SELECT VGA.DRV'
    Screenshot 'drivers'
    Send-Keys 'backspace' 'OPEN C:\OS'
    Send-Keys 'down' 'SELECT APPS'
    Send-Keys 'ret' 'OPEN C:\OS\APPS'
    Send-Keys 'up' 'SELECT FILES.APP'
    Screenshot 'applications'
    Send-Keys 'backspace' 'OPEN C:\OS'
    Send-Keys 'down' 'SELECT SYSTEM'
    Send-Keys 'ret' 'OPEN C:\OS\SYSTEM'
    Send-Keys 'up' 'SELECT SHELL.APP'
    Screenshot 'system-components'
    Send-Keys 'backspace' 'OPEN C:\OS'
    Send-Keys 'down' 'SELECT TOOLS'
    Send-Keys 'ret' 'OPEN C:\OS\TOOLS'
    Send-Keys 'up' 'SELECT WORKER.APP'
    Screenshot 'development-tools'
    Send-Keys 'backspace' 'OPEN C:\OS'
    Send-Keys 'down' 'SELECT LIBS'
    Send-Keys 'ret' 'OPEN C:\OS\LIBS'
    if(Select-String -LiteralPath "$guest\version.txt" -SimpleMatch 'File types folder: LIBS\FileTypes' -Quiet){
        Send-Keys 'home down' 'SELECT CONIO.LIB'
    }else{Send-Keys 'up' 'SELECT CONIO.LIB'}
    Screenshot 'console-library'
    Send-Keys 'f2' 'INFO C:\OS\LIBS\CONIO.LIB'
    Wait-Serial 'ATTR -SRA'
    Screenshot 'console-library-info'
    Send-Keys 'esc down' 'SELECT TUI.LIB'
    Screenshot 'tui-library'
    Send-Keys 'f2' 'INFO C:\OS\LIBS\TUI.LIB'
    Wait-Serial 'ATTR -SRA'
    Send-Keys 'esc backspace' 'OPEN C:\OS'
    Send-Keys 'backspace' 'OPEN C:\'
    Send-Keys 'up up' 'SELECT HELLO.TXT'
    Send-Keys 'f5' 'CLIPBOARD C:\HELLO.TXT'
    if ((Read-Serial) -match '(?m)^COPY ') { throw 'F5 must not write before F6' }
    Send-Keys 'f6' 'BLOCKED Source and destination are the same file'
    Send-Keys 'backspace' 'OPEN Drives'
    Screenshot 'clipboard-drives'
    Send-Keys 'down' 'SELECT D:'
    Send-Keys 'ret' 'OPEN D:\'
    Send-Keys 'f7' 'F7 input'
    Send-Keys 'z esc' 'F7 cancelled'
    Send-Keys 'f7' 'F7 input'
    Send-Keys 'o t left u end'
    Screenshot 'new-folder'
    Send-Keys 'ret' 'MKDIR D:\out'
    Send-Keys 'ret' 'OPEN D:\out'
    Send-Keys 'f6' 'COPY C:\HELLO.TXT -> D:\out\HELLO.TXT'
    Screenshot 'copy'
    Send-Keys 'f6' 'CONFIRM D:\out\HELLO.TXT'
    Send-Keys 'f2' 'INSPECT D:\out\HELLO.TXT'
    Send-Keys 'esc' 'CONFIRM D:\out\HELLO.TXT'
    Send-Keys 'ret' 'CANCEL D:\out\HELLO.TXT'
    Send-Keys 'f6' 'CONFIRM D:\out\HELLO.TXT'
    Send-Keys 'n' 'CANCEL D:\out\HELLO.TXT'
    Send-Keys 'backspace' 'OPEN D:\'
    Send-Keys 'backspace' 'OPEN Drives'
    Send-Keys 'up' 'SELECT C:'
    Send-Keys 'ret' 'OPEN C:\'
    Send-Keys 'down' 'SELECT Привіт.txt'
    Send-Keys 'f5' 'CLIPBOARD C:\Привіт.txt'
    # Keep clipboard and selected path while Files is retained in RAM.
    Send-Keys 'f8' 'SETTINGS READY'
    Send-Keys 'esc' 'READY'
    Send-Keys 'backspace' 'OPEN Drives'
    Send-Keys 'down' 'SELECT D:'
    Send-Keys 'ret' 'OPEN D:\'
    Send-Keys 'ret' 'OPEN D:\out'
    Send-Keys 'f6' 'COPY C:\Привіт.txt -> D:\out\Привіт.txt'
    Screenshot 'ukrainian'
}
Check-Bytes 'vm-forward'
Invoke-Guest '02-reverse' {
    Send-Keys 'down' 'SELECT D:'
    Send-Keys 'ret' 'OPEN D:\'
    Send-Keys 'ret' 'OPEN D:\out'
    Send-Keys 'f3' 'VIEW D:\out\HELLO.TXT'
    Screenshot 'reopened'
    Send-Keys 'esc down f3' 'VIEW D:\out\Привіт.txt'
    Screenshot 'ukrainian-text'
    Send-Keys 'esc up f5' 'CLIPBOARD D:\out\HELLO.TXT'
    Send-Keys 'backspace' 'OPEN D:\'
    Send-Keys 'backspace' 'OPEN Drives'
    Send-Keys 'up' 'SELECT C:'
    Send-Keys 'ret' 'OPEN C:\'
    Send-Keys 'f7' 'F7 input'
    Send-Keys 'b a c k ret' 'MKDIR C:\back'
    Send-Keys 'ret' 'OPEN C:\back'
    Send-Keys 'f6' 'COPY D:\out\HELLO.TXT -> C:\back\HELLO.TXT'
    Screenshot 'reverse'
}
Check-Bytes 'vm-reverse'
Invoke-Guest '03-reopen' {
    Send-Keys 'ret' 'OPEN C:\'
    Send-Keys 'down down down down' 'SELECT back'
    Send-Keys 'ret' 'OPEN C:\back'
    Send-Keys 'f3' 'VIEW C:\back\HELLO.TXT'
    Screenshot 'returned'
    Send-Keys 'esc backspace' 'OPEN C:\'
    Send-Keys 'up up up up' 'SELECT HELLO.TXT'
    Send-Keys 'f5' 'CLIPBOARD C:\HELLO.TXT'
    Send-Keys 'backspace' 'OPEN Drives'
    Send-Keys 'down' 'SELECT D:'
    Send-Keys 'ret' 'OPEN D:\'
    Send-Keys 'ret' 'OPEN D:\out'
    Send-Keys 'f6' 'CONFIRM D:\out\HELLO.TXT'
    Screenshot 'confirm'
    Send-Keys 'y' 'COPY C:\HELLO.TXT -> D:\out\HELLO.TXT'
    Send-Keys 'backspace' 'OPEN D:\'
    Send-Keys 'backspace' 'OPEN Drives'
    Send-Keys 'up' 'SELECT C:'
    Send-Keys 'ret' 'OPEN C:\'
    Send-Keys 'down down' 'SELECT OS'
    Send-Keys 'ret' 'OPEN C:\OS'
    Send-Keys 'up' 'SELECT KERNEL.BIN'
    Send-Keys 'f5' 'CLIPBOARD C:\OS\KERNEL.BIN'
    Send-Keys 'backspace' 'OPEN C:\'
    Send-Keys 'backspace' 'OPEN Drives'
    Send-Keys 'down' 'SELECT D:'
    Send-Keys 'ret' 'OPEN D:\'
    Send-Keys 'f6' 'COPY C:\OS\KERNEL.BIN -> D:\KERNEL.BIN'
    Send-Keys 'f5' 'CLIPBOARD D:\KERNEL.BIN'
    Send-Keys 'backspace' 'OPEN Drives'
    Send-Keys 'up' 'SELECT C:'
    Send-Keys 'ret' 'OPEN C:\'
    Send-Keys 'down down' 'SELECT OS'
    Send-Keys 'ret' 'OPEN C:\OS'
    Send-Keys 'f6' 'BLOCKED System folder protected'
    Screenshot 'protected'
}
Check-Bytes 'vm-reverse' $true
Invoke-Guest '04-single' {
    if ((Read-Serial) -notmatch '(?m)^DRIVE C: FAT32\r?$' -or
        (Read-Serial) -match '(?m)^DRIVE D:') { throw 'Offline D must not appear in the drive list' }
    Screenshot 'missing'
    Send-Keys 'down' 'SELECT C:'
    Send-Keys 'ret' 'OPEN C:\'
    Send-Keys 'f3' 'VIEW C:\HELLO.TXT'
    Send-Keys 'esc'
} $true
Check-Bytes 'vm-reverse' $true
Record-Result 'PASS four cold HDD boots, drive list, clipboard, persistent data and system files'
}
if(Test-StockGroup 'desktop-folder'){
Invoke-Guest 'desktop-folder' {
    Send-Keys 'ret' 'OPEN C:\'
    Send-Keys 'f5' 'CLIPBOARD C:\HELLO.TXT'
    Send-Keys 'd' 'OPEN C:\DESKTOP'
    Send-Keys 'f6' 'COPY C:\HELLO.TXT -> C:\DESKTOP\HELLO.TXT'
    Send-Keys 'f7' 'F7 input'
    Send-Keys 'w o r k ret' 'MKDIR C:\DESKTOP\work'
    Send-Keys 'backspace' 'OPEN C:\'
    Send-Keys 'up' 'SELECT OS'
    Send-Keys 'ret' 'OPEN C:\OS'
    Send-Keys 'down down down' 'SELECT APPS'
    Send-Keys 'ret' 'OPEN C:\OS\APPS'
    Send-Keys 'end' 'SELECT Settings'
    Send-Keys 'up' 'SELECT SETTINGS.APP'
    Send-Keys 'l' 'SHORTCUT INPUT'
    Send-Keys '2 ret' 'SHORTCUT CREATED C:\DESKTOP\SETTINGS2.LNK'
    Send-Keys 'esc' 'DESKTOP READY'
    Screenshot 'desktop-with-files'
    Send-Keys 'end' 'APP SELECT SETTINGS.APP'
    Send-Keys 'ret' 'SETTINGS READY'
    Send-Keys 'esc' 'DESKTOP READY'
    Send-Keys 'home' 'APP SELECT FILES.APP'
    Send-Keys 'down down down' 'ITEM SELECT HELLO.TXT'
    Send-Keys 'ret' 'EDIT C:\DESKTOP\HELLO.TXT'
    Send-Keys 'esc' 'DESKTOP READY'
    Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
    Screenshot 'desktop-graphic-with-files'
    Send-Keys 'right right right ret' 'EDITOR GUI READY'
    Wait-Serial 'EDIT C:\DESKTOP\HELLO.TXT'
    Screenshot 'desktop-file-native-editor'
    Assert-TaskSlots 'desktop-file-native-editor' 1
    Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
     Send-Keys 'end ret' 'SETTINGS READY'
     Wait-Serial 'SETTINGS PROVIDER GUI READY'
    Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'f7' 'OPEN C:\DESKTOP'
    Wait-Serial 'READY'
}
Invoke-Guest 'desktop-reopen' {
    Send-Keys 'd' 'OPEN C:\DESKTOP'
    Send-Keys 'end' 'SELECT SETTINGS2.LNK'
    Send-Keys 'delete' 'REMOVE CONFIRM C:\DESKTOP\SETTINGS2.LNK'
    Send-Keys 'y' 'REMOVED C:\DESKTOP\SETTINGS2.LNK'
    Send-Keys 'esc' 'DESKTOP READY'
    Screenshot 'desktop-after-remove'
    if ((Read-Serial) -notmatch '(?m)^DESKTOP ITEM HELLO\.TXT\r?$') {throw 'Desktop file not persistent'}
    Send-Keys 'end' 'ITEM SELECT work'
    Send-Keys 'ret' 'OPEN C:\DESKTOP\work'
    Wait-Serial 'READY'
}
Record-Result 'PASS desktop directory, copy, folder, program shortcut, graphical/text launch, restart persistence and shortcut removal'
}

# These one-disk fixtures never reuse the acceptance disks. mkimages copies
# just the pristine C seed to a new directory before using FatFs on the copy.
function Test-BootFixture([string]$kind) {
    Push-Location -LiteralPath "$run\seed"
    try {
        & $maker $kind $kind
        if ($LASTEXITCODE) { throw "Could not prepare $kind" }
        $directory="$run\seed\$kind"
        $negative=($kind -eq 'missing')
        $noManager=($kind -eq 'no-manager')
        $noEditor=($kind -eq 'no-editor')
        $noConio=($kind -eq 'no-conio')
        $noTui=($kind -eq 'no-tui')
        $noDisplay=($kind -eq 'no-display')
        $noWm=($kind -eq 'no-wm')
        Set-Location -LiteralPath $directory
        & "$root\tools\verify-system.ps1" -Directory $directory -Guest $guest -Missing:$negative -NoManager:$noManager -NoEditor:$noEditor -NoConio:$noConio -NoTui:$noTui -NoDisplay:$noDisplay -NoWm:$noWm |
            ForEach-Object { Record-Result $_ }
        Record-Result "C.img SHA256 $((Get-FileHash -LiteralPath 'C.img').Hash)"
        if ($negative) {
            Invoke-Guest 'negative' {} $true $true
        } elseif ($noConio) {
            Invoke-Guest 'negative-conio' {} $true $false $false $true
        } elseif ($noTui) {
            Invoke-Guest 'negative-tui' {} -single $true -noTui $true
        } elseif ($noManager) {
            Invoke-Guest 'negative-manager' {} $true $false $true
        } elseif ($noDisplay) {
            Invoke-Guest 'no-display' {
                Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
                Send-Keys 'ret' 'FILES GUI CACHED'
                Wait-Serial 'DISPLAY SERVER UNAVAILABLE - KERNEL FALLBACK'
                Wait-Serial 'READY'
                Send-Keys 'ret' 'OPEN C:\'
                Send-Keys 'ret' 'EDITOR GUI READY'
                Screenshot 'display-fallback'
                Send-Keys 'esc' 'WM CLOSE'
                Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
                Send-Keys 'esc' 'DESKTOP READY'
                if((Read-Serial) -match '(?m)^TASK START .* DISPLAY\.APP\r?$'){throw 'Missing display server ran anyway'}
            } -single $true
        } elseif ($noWm) {
            Invoke-Guest 'no-wm' {
                Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
                Send-Keys 'ret' 'FILES GUI CACHED'
                Wait-Serial 'READY'
                if((Read-Serial) -notmatch 'WINDOW MANAGER UNAVAILABLE - KERNEL FALLBACK'){throw 'Missing Window Manager not detected'}
                Send-Keys 'ret' 'OPEN C:\'
                Send-Keys 'ret' 'EDITOR GUI READY'
                Send-Keys 'f11'
                Screenshot 'wm-fallback'
                Send-Keys 'esc' 'WM CLOSE'
                Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
                Send-Keys 'esc' 'DESKTOP READY'
                if((Read-Serial) -match '(?m)^TASK START .* WINMGR\.APP\r?$'){throw 'Missing Window Manager ran anyway'}
            } -single $true
        } elseif ($noEditor) {
            Invoke-Guest 'negative-editor' {
                Send-Keys 'ret' 'OPEN C:\'
                Send-Keys 'ret' 'MODULE ERROR C:\OS\APPS\EDITOR.APP'
                Wait-Serial 'MEM REUSE FILES.APP'
                Wait-Serial 'READY'
                Screenshot 'editor-missing'
                Send-Keys 'f8' 'SETTINGS READY'
                Send-Keys 'esc' 'READY'
                Send-Keys 'f5' 'CLIPBOARD C:\HELLO.TXT'
            } -single $true
        } elseif ($kind -eq 'pages' -and $env:OS_QEMU_STOCK_GROUP -eq 'selection-pages') {
            Invoke-Guest 'selection-pages' {
                function Chord([string]$modifier,[string]$key,[string]$expected=''){
                    Invoke-Qmp 'send-key' @{keys=@(@{type='qcode';data=$modifier},@{type='qcode';data=$key});'hold-time'=60}
                    Start-Sleep -Milliseconds 180;if($expected){Wait-Serial $expected}
                }
                Send-Keys 'esc' 'DESKTOP READY'
                Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
                Send-Keys 'ret' 'FILES GUI READY';Wait-Serial 'READY'
                Send-Keys 'ret' 'OPEN C:\'
                Send-Keys 'end ret' 'OPEN C:\PAGES'
                Send-Keys 'f11' 'FILES GUI MAXIMIZED'
                Move-To 250 180
                foreach($down in $true,$false){Invoke-Qmp 'input-send-event' @{events=@(@{type='btn';data=@{button='wheel-down';down=$down}})}}
                Start-Sleep -Milliseconds 200
                Move-To 250 130;Click-Left;Wait-Serial 'SELECT ITEM02.TXT'
                foreach($down in $true,$false){Invoke-Qmp 'input-send-event' @{events=@(@{type='btn';data=@{button='wheel-up';down=$down}})}}
                Start-Sleep -Milliseconds 350
                Move-To 250 130;Click-Left;Wait-Serial 'SELECT ITEM01.TXT'
                Move-To 784 140;Drag-Window 0 40 ''
                Move-To 250 130;Click-Left;Wait-Serial 'SELECT ITEM02.TXT'
                Send-Keys 'home'
                Record-Result 'PASS Files wheel and draggable scrollbar preserve row hit testing'
                Chord 'ctrl' 'a' 'FILES SELECTED 17'
                Chord 'ctrl' 'c' 'COPY GROUP 17'
                Send-Keys 'pgdn';Screenshot 'selected-page-two'
                Send-Keys 'home'
                Chord 'shift' 'end' 'FILES SELECTED 17'
                Chord 'ctrl' 'c' 'COPY GROUP 17'
                Send-Keys 'd' 'OPEN C:\DESKTOP'
                Chord 'ctrl' 'v'
                Wait-Serial 'FILEOPS PASTE COMPLETE' 60
                $seen=Read-Serial
                if(([regex]::Matches($seen,'(?im)^COPY C:\\PAGES\\[^\r\n]+ -> C:\\Desktop\\[^\r\n]+\r?$')).Count -ne 17){throw 'Dynamic queue did not transfer all 17 files'}
                if((Get-Content -LiteralPath "$guest\version.txt") -contains 'File Transfer Manager: 1.0'){
                    Chord 'ctrl' 'v';Wait-Serial 'TRANSFER UI READY'
                    $decisionOffset=$script:offset;Send-Keys 'a k' 'TRANSFER APPLY ALL';$script:offset=$decisionOffset
                }else{
                    Chord 'ctrl' 'v';Wait-Serial 'FILES PASTE BLOCKED' -Prefix
                    Send-Keys 'pgdn'
                    Move-To 250 500
                    foreach($down in $true,$false){Invoke-Qmp 'input-send-event' @{events=@(@{type='btn';data=@{button='right';down=$down}})};Start-Sleep -Milliseconds 60}
                    Wait-Serial 'FILES CONTEXT MENU OPEN'
                    Send-Keys 'home down ret'
                }
                Wait-Serial 'FILEOPS PASTE COMPLETE' 60
                if(([regex]::Matches((Read-Serial),'(?im)^COPY C:\\PAGES\\[^\r\n]+ -> C:\\Desktop\\[^\r\n]+ \(copy 2\)\.[^\r\n]+\r?$')).Count -ne 17){throw 'Keep both did not commit all 17 siblings'}
                if((Get-Content -LiteralPath "$guest\version.txt") -contains 'File Transfer Manager: 1.0'){Send-Keys 'esc' 'TRANSFER UI CLOSED'}
                Record-Result 'PASS cross-page selection and dynamic queue / 17 files copied, 17 explicit Keep-both siblings'
            } -single $true -ramMiB 64
        } else {
            Invoke-Guest 'pages' {
                Send-Keys 'ret' 'OPEN C:\'
                Send-Keys 'down down down down' 'SELECT PAGES'
                Send-Keys 'ret' 'OPEN C:\PAGES'
                Send-Keys 'up' 'SELECT ITEM01.TXT'
                Send-Keys 'pgdn' 'SELECT Long file name beyond the first screen.txt'
                Send-Keys 'pgup' 'SELECT ITEM01.TXT'
                for ($n=2;$n -le 16;$n++) { Send-Keys 'down' ('SELECT ITEM{0:D2}.TXT' -f $n) }
                Send-Keys 'down' 'SELECT Long file name beyond the first screen.txt'
                Screenshot 'page-two'
                Send-Keys 'f2' 'INFO C:\PAGES\Long file name beyond the first screen.txt'
                Screenshot 'long-path'
                Send-Keys 'esc f3' 'VIEW C:\PAGES\Long file name beyond the first screen.txt'
                Send-Keys 'esc up' 'SELECT ITEM16.TXT'
                Send-Keys 'backspace' 'OPEN C:\'
                Send-Keys 'up up up' 'SELECT Привіт.txt'
                Send-Keys 'f3' 'VIEW C:\Привіт.txt'
                Screenshot 'text-before'
                Send-Keys 'esc up' 'SELECT HELLO.TXT'
                Send-Keys 'f9' 'LOAD C:\OS\SYSTEM\TASKBAR.APP'
                Wait-Serial 'LOAD C:\OS\SYSTEM\SHELL.APP'
                Wait-Serial 'SHELL 800x600x32 TASKBAR'
                Check-Desktop 'shell' 800 600
                Move-Pointer 40 20
                Wait-Serial 'POINTER MOVED'
                Check-Desktop 'shell-pointer' 800 600
                if ((Get-FileHash 'shell.png').Hash -eq (Get-FileHash 'shell-pointer.png').Hash) {
                    throw 'Mouse moved but framebuffer did not change'
                }
                Send-Keys 'f6' 'SHELL 1024x768x32 TASKBAR'
                Check-Desktop 'shell-1024' 1024 768
                Send-Keys 'f6' 'SHELL 640x480x32 TASKBAR'
                Check-Desktop 'shell-640' 640 480
                Send-Keys 'ret' 'GDI BACKEND READY'
                Wait-Serial 'GUI BACKEND READY'
                Wait-Serial 'GDI USER READY'
                Wait-Serial 'GUI USER READY'
                Wait-Serial 'FILES GUI CACHED'
                Wait-Serial 'FILES GUI READY'
                Wait-Serial 'READY'
                Check-Desktop 'files-640' 640 480
                Send-Keys 'ret' 'LOAD C:\OS\APPS\EDITOR.APP'
                Wait-Serial 'EDITOR GUI READY'
                Wait-Serial 'EDIT C:\HELLO.TXT'
                Check-Desktop 'editor-enter-640' 640 480
                Send-Keys 'x esc' 'EDIT DISCARD?'
                Send-Keys 'ret' 'EDIT RESUME'
                Send-Keys 'esc y' 'WM CLOSE'
                Wait-Serial 'WINDOW Files'
                Wait-Serial 'READY'
                Send-Keys 'esc' 'SHELL 640x480x32 TASKBAR'
                Send-Keys 'f6' 'SHELL 320x200x8 TASKBAR'
                Check-Desktop 'shell-320' 320 200
                Send-Keys 'ret' 'WINDOW Files'
                Wait-Serial 'READY'
                Check-Desktop 'files-320' 320 200
                Send-Keys 'f11 f12'
                Check-Desktop 'files-320-pan' 320 200
                if ((Get-FileHash 'files-320.png').Hash -eq (Get-FileHash 'files-320-pan.png').Hash) {
                    throw 'Small viewport did not pan'
                }
                Send-Keys 'esc' 'SHELL 320x200x8 TASKBAR'
                Send-Keys 'f6' 'SHELL 800x600x32 TASKBAR'
                Check-Desktop 'shell-return' 800 600
                # One graphics session must survive all application transitions.
                $switches=[regex]::Matches((Read-Serial),'(?m)^GRAPHICS (BEGIN|END)').Count
                # The former pinned Settings position must no longer launch anything.
                Move-Pointer -120 110
                Move-Pointer -5 100
                Move-Pointer 0 74
                Click-Left
                Start-Sleep -Milliseconds 100
                if((Read-Serial) -match '(?m)^WINDOW Settings\r?$'){throw 'Idle taskbar launched Settings'}
                Move-To 54 205
                Double-Click-Left
                Wait-Serial 'WINDOW Settings'
                Wait-Serial 'SETTINGS READY'
                Wait-Serial 'SETTINGS PROVIDER GUI READY'
                Check-Desktop 'settings' 800 600
                # The desktop taskbar button minimizes native Settings.
                Move-To 25 582
                Click-Left
                Wait-Serial 'WM MINIMIZE'
                Move-To 150 582
                Click-Left
                Wait-Serial 'WM RESTORE'
                Send-Keys 'esc'
                Wait-Serial 'SHELL 800x600x32 TASKBAR'
                Screenshot 'shell-before-files'
                Assert-TaskSlots 'shell-before-files' 0
                Send-Keys 'ret' 'WINDOW Files'
                Wait-Serial 'READY'
                Check-Desktop 'files-800' 800 600
                Assert-TaskSlots 'files-800' 1
                Assert-DesktopRegion 'shell-before-files' 'files-800'
                Send-Keys 'f11' 'FILES GUI MAXIMIZED'
                Check-Desktop 'files-maximized-800' 800 600
                if ((Get-FileHash 'files-800.png').Hash -eq (Get-FileHash 'files-maximized-800.png').Hash) {
                    throw 'Native window did not maximize'
                }
                Send-Keys 'f11' 'FILES GUI RESTORED'
                Check-Desktop 'files-restored-800' 800 600
                Assert-DesktopRegion 'shell-before-files' 'files-restored-800'
                # Normalize relative PS/2 position to the upper-left corner;
                # then press the native title, move while held, and release.
                for ($n=0;$n -lt 7;$n++) { Move-Pointer -120 -120; Start-Sleep -Milliseconds 40 }
                Move-Pointer 100 65
                Start-Sleep -Milliseconds 100
                Drag-Window 30 30 'FILES GUI MOVED'
                Check-Desktop 'files-moved-800' 800 600
                # From (130,95) move onto the upper left corner of (90,84,680,460).
                Move-Pointer -38 -9
                Start-Sleep -Milliseconds 80
                Drag-Window 100 80 'FILES GUI RESIZED'
                Check-Desktop 'files-smaller-800' 800 600
                Send-Keys 'f11' 'FILES GUI MAXIMIZED'
                Send-Keys 'f11' 'FILES GUI RESTORED'
                Check-Desktop 'files-smaller-restored-800' 800 600
                if ((Get-FileHash 'files-smaller-800.png').Hash -ne (Get-FileHash 'files-smaller-restored-800.png').Hash) {
                    throw 'Restored frame differs after corner resize'
                }
                Drag-Window -100 -80 'FILES GUI RESIZED'
                Check-Desktop 'files-grown-800' 800 600
                Move-Pointer 38 9
                Start-Sleep -Milliseconds 110
                Check-Desktop 'files-roundtrip-800' 800 600
                if ((Get-FileHash 'files-moved-800.png').Hash -ne (Get-FileHash 'files-roundtrip-800.png').Hash) {
                    throw 'Resize round trip left stale pixels'
                }
                Record-Result 'PASS cached drag, resize, maximize and restore, exact pixels after round trip'
                # One held button, many successive motion events, then a release.
                Invoke-Qmp 'input-send-event' @{events=@(@{type='btn';data=@{button='left';down=$true}})}
                Start-Sleep -Milliseconds 50
                for ($n=0;$n -lt 10;$n++) { Move-Pointer 2 1; Start-Sleep -Milliseconds 5 }
                Wait-Serial 'FILES GUI MOVED'
                Start-Sleep -Milliseconds 80
                Check-Desktop 'files-drag-800' 800 600
                for ($n=0;$n -lt 10;$n++) { Move-Pointer -2 -1; Start-Sleep -Milliseconds 5 }
                Invoke-Qmp 'input-send-event' @{events=@(@{type='btn';data=@{button='left';down=$false}})}
                Start-Sleep -Milliseconds 120
                Check-Desktop 'files-drag-return-800' 800 600
                $before=(Get-FileHash 'files-roundtrip-800.png').Hash
                if ($before -eq (Get-FileHash 'files-drag-800.png').Hash -or
                    $before -ne (Get-FileHash 'files-drag-return-800.png').Hash) {
                    throw 'Continuous drag did not return to the initial pixels'
                }
                Record-Result 'PASS 20-event continuous drag and release'
                Send-Keys 'f7' 'F7 input'
                Check-Desktop 'moved-dialog-800' 800 600
                Send-Keys 'esc' 'F7 cancelled'
                Check-Desktop 'moved-dialog-cancel-800' 800 600
                if ((Get-FileHash 'moved-dialog-800.png').Hash -eq (Get-FileHash 'moved-dialog-cancel-800.png').Hash) {throw 'Moved modal was not rendered'}
                Record-Result 'PASS user-mode modal after cached drag'
                Send-Keys 'down down ret' 'OPEN C:\OS'
                Check-Desktop 'files-system-800' 800 600
                Send-Keys 'backspace home' 'SELECT HELLO.TXT'
                Send-Keys 'backspace' 'OPEN Drives'
                Check-Desktop 'drives-800' 800 600
                Send-Keys 'ret' 'OPEN C:\'
                Send-Keys 'f7' 'F7 input'
                Check-Desktop 'folder-800' 800 600
                Send-Keys 'esc' 'F7 cancelled'
                Send-Keys 'f5' 'CLIPBOARD C:\HELLO.TXT'
                Send-Keys 'f7' 'F7 input'
                Send-Keys 'g u i ret' 'MKDIR C:\gui'
                Send-Keys 'ret' 'OPEN C:\gui'
                Send-Keys 'f6' 'COPY C:\HELLO.TXT -> C:\gui\HELLO.TXT'
                Send-Keys 'f6' 'CONFIRM C:\gui\HELLO.TXT'
                Check-Desktop 'gui-replace-800' 800 600
                Send-Keys 'n' 'CANCEL C:\gui\HELLO.TXT'
                Send-Keys 'f6' 'CONFIRM C:\gui\HELLO.TXT'
                Send-Keys 'y' 'COPY C:\HELLO.TXT -> C:\gui\HELLO.TXT'
                Send-Keys 'f3' 'LOAD C:\OS\APPS\EDITOR.APP'
                Wait-Serial 'EDITOR GUI READY'
                Wait-Serial 'VIEW C:\gui\HELLO.TXT'
                Send-Keys 'esc backspace home' 'SELECT HELLO.TXT'
                Record-Result 'PASS GUI create folder, copy, cancel and confirm replacement, view'
                Send-Keys 'down' 'SELECT Привіт.txt'
                Send-Keys 'f3' 'VIEW C:\Привіт.txt'
                Check-Desktop 'view-800' 800 600
                Send-Keys 'esc up' 'SELECT HELLO.TXT'
                Send-Keys 'f4' 'LOAD C:\OS\APPS\EDITOR.APP'
                Wait-Serial 'EDITOR GUI READY'
                Wait-Serial 'EDIT C:\HELLO.TXT'
                Check-Desktop 'editor-800' 800 600
                Send-Keys 'esc' 'WINDOW Files'
                Wait-Serial 'READY'
                Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
                Send-Keys 'right ret' 'LOAD C:\OS\APPS\EDITOR.APP'
                Wait-Serial 'EDITOR GUI READY'
                Wait-Serial 'EDITOR NEW'
                Check-Desktop 'editor-desktop-800' 800 600
                Assert-TaskSlots 'editor-desktop-800' 1
                Record-Result 'PASS single EDITOR.APP, native GUI from both Files and graphical desktop'
                Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
                if ([regex]::Matches((Read-Serial),'(?m)^GRAPHICS (BEGIN|END)').Count -ne $switches) {
                    throw 'Graphics mode changed while launching applications'
                }
                Record-Result 'PASS Files, Editor and Settings keep the display mode'
                Send-Keys 'f8' 'SETTINGS READY'
                Wait-Serial 'SETTINGS PROVIDER GUI READY'
                foreach($i in 1..4){Send-Keys 'tab' 'SETTINGS PROVIDER GUI READY'}
                Send-Keys '1' 'ACCENT CHANGED'
                Send-Keys 'tab' 'TASK LIST READY'
                Send-Keys 'tab' 'ASSOCIATIONS READY'
                Send-Keys 'tab' 'SETTINGS PROVIDER GUI READY'
                Send-Keys '4' 'DISPLAY CHANGED'
                Check-Desktop 'settings-1024-selected' 800 600
                Send-Keys 'esc' 'SHELL 1024x768x32 TASKBAR'
                Check-Desktop 'shell-blue' 1024 768
                Send-Keys 'ret' 'WINDOW Files'
                Wait-Serial 'READY'
                Check-Desktop 'files-1024' 1024 768
                Send-Keys 'esc' 'SHELL 1024x768x32 TASKBAR'
                Send-Keys 'esc' 'GRAPHICS END'
                Wait-Serial 'DESKTOP READY'
                Send-Keys 'ret' 'READY'
                Send-Keys 'down' 'SELECT Привіт.txt'
                Send-Keys 'f3' 'VIEW C:\Привіт.txt'
                Screenshot 'text-restored'
                if ((Get-FileHash 'text-before.png').Hash -ne (Get-FileHash 'text-restored.png').Hash) {
                    throw 'Text framebuffer changed after return from graphics'
                }
                Record-Result 'PASS identical Ukrainian text before and after graphics'
                Send-Keys 'esc down down down' 'SELECT PAGES'
                Send-Keys 'ret' 'OPEN C:\PAGES'
                Send-Keys 'up' 'SELECT ITEM01.TXT'
                Send-Keys 'f9' 'SHELL 1024x768x32 TASKBAR'
                Send-Keys 'ret' 'FILES GUI READY'
                Wait-Serial 'READY'
                Send-Keys 'ret' 'LOAD C:\OS\APPS\EDITOR.APP'
                Wait-Serial 'EDITOR GUI READY'
                Wait-Serial 'EDIT C:\PAGES\ITEM01.TXT'
                Send-Keys 'a b c'
                # Move from the centered cursor to the editor's upper left edge.
                for ($n=0;$n -lt 3;$n++) { Move-Pointer -120 -90; Start-Sleep -Milliseconds 40 }
                Move-Pointer -39 -31
                Start-Sleep -Milliseconds 90
                Check-Desktop 'editor-dirty' 1024 768
                Drag-Window 80 40 ''
                Move-Pointer -80 -40
                Start-Sleep -Milliseconds 100
                Check-Desktop 'editor-resized' 1024 768
                if ((Get-FileHash 'editor-dirty.png').Hash -eq (Get-FileHash 'editor-resized.png').Hash) {
                    throw 'Editor did not resize'
                }
                Send-Keys 'f11 f11 f2' 'SAVED C:\PAGES\ITEM01.TXT'
                Check-Desktop 'edited' 1024 768
                Send-Keys 'esc' 'WINDOW Files'
                Wait-Serial 'READY'
                Send-Keys 'esc' 'SHELL 1024x768x32 TASKBAR'
                Send-Keys 'right ret' 'EDITOR GUI READY'
                Wait-Serial 'EDITOR NEW'
                Send-Keys 'f3' 'EDITOR OPEN'
                Send-Keys 'p a g e s backslash i t e m 0 1 dot t x t ret' 'EDIT C:\pages\item01.txt'
                Check-Desktop 'edited-desktop' 1024 768
                Send-Keys 'esc' 'SHELL 1024x768x32 TASKBAR'
                Send-Keys 'esc' 'GRAPHICS END'
                Wait-Serial 'DESKTOP READY'
                Send-Keys 'ret' 'READY'
                Send-Keys 'f3' 'VIEW C:\PAGES\ITEM01.TXT'
                Send-Keys 'esc'
            } $true
            $check=& "$build\x64\tests\Release\fs_checks.exe" vm-editor
            if ($LASTEXITCODE) { throw 'Editor save/readback failed' }
            Record-Result ($check -join [Environment]::NewLine)
            & "$root\tools\verify-system.ps1" -Directory $directory -Guest $guest |
                ForEach-Object { Record-Result $_ }
        }
    } finally { Pop-Location }
}
if(Test-StockGroup 'negative'){
Test-BootFixture 'missing'
Record-Result 'PASS missing kernel on separate copy'
Test-BootFixture 'no-conio'
Record-Result 'PASS CONIO.LIB required on separate copy'
Test-BootFixture 'no-tui'
Record-Result 'PASS TUI.LIB required after CONIO.LIB on separate copy'
Test-BootFixture 'no-manager'
Record-Result 'PASS desktop works without FILES.APP, no embedded manager fallback'
Test-BootFixture 'no-editor'
Record-Result 'PASS failed child load resumes Files and permits the next child launch'
Test-BootFixture 'no-display'
Record-Result 'PASS optional Display Server missing, kernel fallback and independent Editor'
Test-BootFixture 'no-wm'
Record-Result 'PASS optional Window Manager missing, kernel fallback and independent Editor'
}
if($env:OS_QEMU_STOCK_GROUP -eq 'selection-pages'){Test-BootFixture 'pages'}
if(Test-StockGroup 'pages'){
Test-BootFixture 'pages'
Record-Result 'PASS paging, persistent graphics session, all modes, settings and editor readback on separate copy'
}
if(!$env:OS_QEMU_STOCK_GROUP){Record-Result 'PASS QEMU cold boots, drive list, keyboard, clipboard copy, reopen, overwrite and absent disk'}else{Record-Result "PASS selected stock group $env:OS_QEMU_STOCK_GROUP"}





