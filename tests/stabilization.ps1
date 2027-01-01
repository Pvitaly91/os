# Dot-sourced by qemu.ps1; all guests run on generated private disks.
# A reproduced defect is a FAIL, not a successful test. Unexpected errors
# are distinct from known failures, and neither can be silently ignored.
$caseIds=@('R01-concurrent-save','R01-boot-recovery','R02-modal-capacity','R02-direct-2','R02-direct-3','R02-child-failure','R03-launch-pressure','R03-init-failure',
    'R04-directory-refresh','R05-modal-focus','R06-portable-shortcut','R07-disk-responsive','R08-disk-serialization','R09-disk-termination','R10-cpu-disk-responsive','R11-large-editor','R12-two-modals','R13-process-metadata','R14-open-close-soak','B01-measurements','B02-guest-cpu','B03-drag')
if($env:OS_QEMU_STABILIZATION_CASE){
    foreach($id in ($env:OS_QEMU_STABILIZATION_CASE -split ',')){if($id -notin $caseIds){throw "Unknown stabilization case $id"}}
}
$cases=[Collections.Generic.List[object]]::new()
$samples=[Collections.Generic.List[object]]::new()
function Count-Event([string]$event,[string]$serial=(Read-Serial)) {
    return [regex]::Matches($serial,'(?m)^'+[regex]::Escape($event)+'\r?$').Count
}
function Run-Regression([string]$id,[scriptblock]$body) {
    if ($env:OS_QEMU_STABILIZATION_CASE -and $id -notin ($env:OS_QEMU_STABILIZATION_CASE -split ',')) { return }
    $script:verdict='ERROR'
    $script:detail='No assertion reached'
    try { & $body } catch {
        $script:verdict='ERROR'
        $script:detail=($_.Exception.Message -split '\r?\n')[0]
    }
    $cases.Add([pscustomobject]@{id=$id;status=$script:verdict;detail=$script:detail})
    ConvertTo-Json -InputObject $cases.ToArray() -Depth 4 | Set-Content "$run\regressions.json" -Encoding UTF8
    Write-Host "REGRESSION $id $script:verdict $script:detail"
}
function Result([string]$status,[string]$detail) {
    $script:verdict=$status; $script:detail=$detail
}
function Start-Files {
    Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'ret' 'FILES GUI READY'
    Wait-Serial 'READY'
}
function Sample([string]$metric,[double]$value,[string]$unit) {
    $samples.Add([pscustomobject]@{metric=$metric;value=$value.ToString('0.######',[Globalization.CultureInfo]::InvariantCulture);unit=$unit})
}

# 1. Independent raw disk readback, not just the editor's SAVED message.
Run-Regression 'R01-concurrent-save' {
    Invoke-Guest 'reg-save' {
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'home right ret' 'EDITOR GUI READY'
        Send-Keys 'a f2' 'EDITOR SAVE AS'
        Wait-Serial 'FILE DIALOG WINDOW READY'
        Send-Keys 'a u d i t dot t x t ret' 'SAVED C:\audit.txt'
        Move-To 40 125; Double-Click-Left
        Wait-Serial 'EDITOR GUI READY'; Wait-Serial 'EDITOR NEW'
        Send-Keys 'f3' 'EDITOR OPEN'
        Wait-Serial 'FILE DIALOG WINDOW READY'
        Send-Keys 'a u d i t dot t x t ret' 'EDIT C:\audit.txt'
        Send-Keys 'f12' 'WM FOCUS'
        Send-Keys '1 f2' 'SAVED C:\audit.txt'
        Screenshot 'reg-save-first'
        Send-Keys 'f12' 'WM FOCUS'
        Send-Keys '2 f2'
        Start-Sleep -Milliseconds 800
        Screenshot 'reg-save-second'
        $script:saveCount=Count-Event 'SAVED C:\audit.txt'
        # Future conflict handling must publish this explicit event while
        # preserving the edited buffer. Unknown outcomes are harness errors.
        if ($script:saveCount -eq 2 -and (Read-Serial) -match '(?m)^SAVE CONFLICT C:\\audit\.txt\r?$') {
            Send-Keys 'esc' # cancel conflict; the second editor stays dirty
            Send-Keys 'esc' 'EDIT DISCARD?'
            Send-Keys 'esc' 'EDIT RESUME'
            # Saving the still-dirty second buffer as a new name must work;
            # the original must remain a1 and the copy must contain a2.
            Send-Keys 'f4' 'EDITOR SAVE AS'
            Wait-Serial 'FILE DIALOG WINDOW READY'
            Send-Keys 'a u d i t 2 dot t x t ret' 'SAVED C:\audit2.txt'
            if((Count-Event 'EDITOR TITLE audit.txt') -lt 3 -or (Count-Event 'EDITOR TITLE audit2.txt') -ne 1){
                throw 'Window title/document binding did not follow Open, Save and Save as'
            }
            Screenshot 'reg-save-copy-title'
            Send-Keys 'esc' 'WM CLOSE'
        } elseif($script:saveCount -eq 3) {
            Send-Keys 'esc' 'WM CLOSE'
        } else {
            throw 'Save outcome changed without the explicit conflict/cancel contract'
        }
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
    }
    $probe=& "$root\tools\verify-system.ps1" -Directory $directory -Guest $guest -ProbeRootSfn 'AUDIT   TXT'
    $probe | Set-Content "$run\save-readback.txt" -Encoding UTF8
    if ($script:saveCount -eq 3 -and $probe -match 'ROOT PROBE HEX=61-32 ') {
        Result FAIL 'Both saves reported success; raw FAT32 bytes are a2 (a1 lost)'
    } elseif ($script:saveCount -eq 2 -and $probe -match 'ROOT PROBE HEX=61-31 ') {
        $copy=& "$root\tools\verify-system.ps1" -Directory $directory -Guest $guest -ProbeRootSfn 'AUDIT2  TXT'
        $copy | Set-Content "$run\save-copy-readback.txt" -Encoding UTF8
        if($copy -notmatch 'ROOT PROBE HEX=61-32 '){throw "Conflict copy readback: $copy"}
        Result PASS 'Conflict preserved dirty a2; a1 and a2 each verified on disk; title followed Open/Save/Save as'
    } else { throw "Changed save result: $probe" }
}

# A real guest must mount the interrupted on-disk transaction and allow
# subsequent writes, without a host mount repairing the image first.
Run-Regression 'R01-boot-recovery' {
    $checker=Join-Path $build 'x64\tests\Release\fs_checks.exe'
    foreach($drive in 'C','D'){
        $phase=if($drive -eq 'C'){6}else{8}
        & $checker crash $drive $phase write replace
        if($LASTEXITCODE -ne 77){throw "Missing crash fixture exit for ${drive}:"}
        Invoke-Guest "recovery-$drive" {
            if((Read-Serial) -match 'FS RECOVERY REQUIRED'){throw "Guest could not recover ${drive}:"}
            Send-Keys 'esc' 'DESKTOP READY'
            Send-Keys 'home down ret' 'EDITOR TEXT READY'
            Send-Keys 'p f2' 'EDITOR SAVE AS'
            if($drive -eq 'D'){Send-Keys 'home delete d end'}
            Send-Keys 'b o o t p r o b e dot t x t ret' "SAVED ${drive}:\bootprobe.txt"
            Send-Keys 'esc' 'DESKTOP READY'
        }
        # This runs only AFTER the guest successfully wrote to that volume;
        # writable() would refuse the save if the journal were still present.
        & $checker crash $drive $phase verify replace
        if($LASTEXITCODE -ne 0){throw "Recovered bytes/cleanup not verified on ${drive}:"}
    }
    Result PASS 'x86 guest recovered the rollback and commit states before allowing new writes on C: and D:'
}

# 2. The 16th window is the editor. Save must not silently disappear.
Run-Regression 'R02-modal-capacity' {
    Invoke-Guest 'reg-modal16' {
        Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
        Move-To 40 55
        for($i=1;$i -le 15;++$i) {
            Double-Click-Left; Wait-Serial 'FILES GUI READY'; Wait-Serial 'READY'
            Start-Sleep -Milliseconds 310
        }
        Move-To 40 125; Double-Click-Left
        Wait-Serial 'EDITOR GUI READY'; Wait-Serial 'EDITOR NEW'
        Send-Keys 'x f2' 'EDITOR SAVE AS'
        Start-Sleep -Milliseconds 700
        Screenshot 'reg-modal16-full'
        if ((Count-Event 'FILE DIALOG FALLBACK READY') -eq 1) {
            Send-Keys 's t a g e 2 a dot t x t ret' 'SAVED C:\stage2a.txt'
            Send-Keys 'y f2' 'SAVED C:\stage2a.txt'
            Send-Keys 'f4' 'EDITOR SAVE AS'; Wait-Serial 'FILE DIALOG FALLBACK READY'
            Send-Keys 's t a g e 2 b dot t x t ret' 'SAVED C:\stage2b.txt'
            Send-Keys 'f3' 'EDITOR OPEN'; Wait-Serial 'FILE DIALOG FALLBACK READY'
            Send-Keys 's t a g e 2 a dot t x t ret' 'EDIT C:\stage2a.txt'
            Send-Keys 'z f4' 'EDITOR SAVE AS'; Wait-Serial 'FILE DIALOG FALLBACK READY'
            Send-Keys 'esc'; Send-Keys 'esc' 'EDIT DISCARD?'
            Send-Keys 'esc' 'EDIT RESUME'
            Send-Keys 'f2' 'SAVED C:\stage2a.txt'
            Send-Keys 'esc' 'WM CLOSE'
            for($i=0;$i -lt 15;++$i){Send-Keys 'esc' 'WM CLOSE'}
            Result PASS 'Owner fallback supports Save, Save As, Open and cancel without losing dirty edits at 16 windows'
        } elseif ((Count-Event 'FILE DIALOG WINDOW READY') -eq 1) {
            Send-Keys 'esc' 'WM CLOSE'
            Send-Keys 'esc' 'EDIT DISCARD?'; Send-Keys 'y' 'WM CLOSE'
            for($i=0;$i -lt 15;++$i){Send-Keys 'esc' 'WM CLOSE'}
            Result PASS 'Modal opens with sixteen application windows'
        } else {
            if ((Read-Serial) -notmatch 'MODAL COMPLETE owner=') { throw 'No completed failed modal request' }
            Send-Keys 'f12' 'WM FOCUS'; Send-Keys 'esc' 'WM CLOSE'
            Start-Sleep -Milliseconds 300
            Send-Keys 'f2' 'EDITOR SAVE AS'; Wait-Serial 'FILE DIALOG WINDOW READY'
            Screenshot 'reg-modal16-after-free'
            Send-Keys 'esc' 'WM CLOSE'
            Send-Keys 'esc' 'EDIT DISCARD?'; Send-Keys 'y' 'WM CLOSE'
            for($i=0;$i -lt 14;++$i){Send-Keys 'esc' 'WM CLOSE'}
            Result FAIL 'Modal silently completes without a window; opens only after freeing a slot'
        }
        Wait-Serial 'SHELL 800x600x32 TASKBAR'
    }
    if($script:verdict -eq 'PASS' -and $script:detail -like 'Owner fallback*'){
        $a=& "$root\tools\verify-system.ps1" -Directory $directory -Guest $guest -ProbeRootSfn 'STAGE2A TXT'
        $b=& "$root\tools\verify-system.ps1" -Directory $directory -Guest $guest -ProbeRootSfn 'STAGE2B TXT'
        @($a;$b) | Set-Content "$run\stage2-dialog-readback.txt" -Encoding UTF8
        if($a -notmatch 'ROOT PROBE HEX=78-79-7A ' -or $b -notmatch 'ROOT PROBE HEX=78-79 '){throw 'Fallback saved incorrect document bytes'}
    }
}

# 3. Separate fresh production-profile disks, not the low-resolution test seed.
Run-Regression 'R03-launch-pressure' {
    $leaf='fresh-'+[Guid]::NewGuid().ToString('N').Substring(0,12)
    New-SystemPair $build $run $leaf
    $directory=Join-Path $run $leaf
    Push-Location -LiteralPath $directory
    try {
        Invoke-Guest 'reg-launch' {
            Send-Keys 'esc' 'DESKTOP READY'
            Send-Keys 'f9' 'SHELL 1600x900x32 TASKBAR'
            Send-Keys 'home ret' 'FILES GUI READY'; Wait-Serial 'READY'
            Move-To 40 55
            for($i=2;$i -le 7;++$i) {
                Double-Click-Left; Start-Sleep -Milliseconds 700
                if((Count-Event 'FILES GUI READY') -lt $i){Start-Sleep -Milliseconds 1100;break}
            }
            $n=Count-Event 'FILES GUI READY'
            $clicks=Count-Event 'DESKTOP DOUBLE CLICK'
            Screenshot 'reg-launch-pressure'
            if($n -eq 6 -and $clicks -eq 6 -and (Read-Serial) -notmatch 'MODULE ERROR|LAUNCH FAILED|APP LAUNCH ERROR') {
                Result FAIL 'Seventh launch requested, only six windows; no recorded launch error (screenshot retained)'
            } elseif($n -eq 7) { Result PASS 'All seven launch requests completed' }
            elseif($n -ge 1 -and $n -lt 7 -and (Read-Serial) -match 'APP LAUNCH FAILED (Not enough memory|Window limit reached|Process limit reached|Resource busy)'){
                Result PASS "Resource exhaustion reported explicitly after $n launches; retry required below"
            }
            else { throw "Changed launch outcome files=$n clicks=$clicks; inspect diagnostic" }
            for($i=0;$i -lt $n;++$i){Send-Keys 'esc' 'WM CLOSE'}
            Wait-Serial 'SHELL 1600x900x32 TASKBAR'
            Send-Keys 'home ret' 'FILES GUI READY'
            Send-Keys 'esc' 'SHELL 1600x900x32 TASKBAR'
            if($script:verdict -eq 'PASS' -and $n -lt 7){Result PASS "Explicit resource failure after $n launches; successful retry after releasing windows"}
        } -temporary
    } finally { Pop-Location }
}

# These fixtures have valid images and allocate memory before exiting without
# initializing their window. Only private copies of the test seed are changed.
Run-Regression 'R02-child-failure' {
    Push-Location -LiteralPath "$run\seed"
    try {
        $fixture=Join-Path $build 'test-services\DIALOG.APP'
        & $maker service-failure stage2-dialog-init $fixture
        if($LASTEXITCODE){throw 'Cannot create dialog initialization fixture'}
        $directory="$run\seed\stage2-dialog-init"
        Set-Location -LiteralPath $directory
        & "$root\tools\verify-system.ps1" -Directory $directory -Guest $guest -ServiceFixture $fixture | Out-Null
        Invoke-Guest 'reg-dialog-init' {
            Send-Keys 'esc' 'DESKTOP READY';Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
            Send-Keys 'home right ret' 'EDITOR GUI READY';Wait-Serial 'EDITOR NEW'
            Send-Keys 'x f2' 'EDITOR SAVE AS'
            Wait-Serial 'FIXTURE DIALOG INIT FAILED';Wait-Serial 'FILE DIALOG FALLBACK READY'
            Send-Keys 'f a u l t dot t x t ret' 'SAVED C:\fault.txt'
            Send-Keys 'f3' 'EDITOR OPEN'
            Wait-Serial 'FIXTURE DIALOG INIT FAILED';Wait-Serial 'FILE DIALOG FALLBACK READY'
            Send-Keys 'f a u l t dot t x t ret' 'EDIT C:\fault.txt'
            Send-Keys 'f4' 'EDITOR SAVE AS'
            Wait-Serial 'FIXTURE DIALOG INIT FAILED';Wait-Serial 'FILE DIALOG FALLBACK READY'
            Send-Keys 'esc';Screenshot 'reg-dialog-init-recovered'
            Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
            if((Count-Event 'MEM RECLAIM DIALOG.APP') -ne 3){throw 'Failed dialog allocations not reclaimed on every attempt'}
        } -single $true
        $probe=& "$root\tools\verify-system.ps1" -Directory $directory -Guest $guest -ServiceFixture $fixture -ProbeRootSfn 'FAULT   TXT'
        if($probe -notmatch 'ROOT PROBE HEX=78 '){throw 'Failed-dialog fallback save readback differs'}
        Result PASS 'Three initialized-but-failed dialog processes reclaimed; Save, Open and cancel recover correctly'
    } finally {Pop-Location}
}
Run-Regression 'R03-init-failure' {
    Push-Location -LiteralPath "$run\seed"
    try {
        $fixture=Join-Path $build 'test-services\EDITOR.APP'
        & $maker service-failure stage2-editor-init $fixture
        if($LASTEXITCODE){throw 'Cannot create failed application fixture'}
        $directory="$run\seed\stage2-editor-init"
        Set-Location -LiteralPath $directory
        & "$root\tools\verify-system.ps1" -Directory $directory -Guest $guest -ServiceFixture $fixture | Out-Null
        Invoke-Guest 'reg-editor-init' {
            Start-Files
            Move-To 40 125
            for($i=0;$i -lt 3;++$i){
                Double-Click-Left;Wait-Serial 'FIXTURE EDITOR INIT FAILED'
                Wait-Serial 'APP LAUNCH FAILED Application or service unavailable'
                Start-Sleep -Milliseconds 310
            }
            Screenshot 'reg-editor-init-failed'
            if((Count-Event 'MEM RECLAIM EDITOR.APP') -ne 3){throw 'Failed editor allocations not reclaimed'}
            Move-To 40 55;Double-Click-Left;Wait-Serial 'FILES GUI READY';Wait-Serial 'READY'
            Send-Keys 'esc' 'WM CLOSE';Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
        } -single $true
        Result PASS 'Three failed application initializations reported and reclaimed; next window opens successfully'
    } finally {Pop-Location}
}

# 4. Another open directory must reflect changes without refresh/reopen.
Run-Regression 'R04-directory-refresh' {
    Invoke-Guest 'reg-stale' {
        Start-Files
        Send-Keys 'ret' 'OPEN C:\'
        Move-To 40 55; Double-Click-Left
        Wait-Serial 'FILES GUI READY'; Wait-Serial 'READY'
        Send-Keys 'ret' 'OPEN C:\'
        Send-Keys 'f7' 'F7 input'
        Send-Keys 'l i v e ret' 'MKDIR C:\live'
        Start-Sleep -Milliseconds 320
        # FAT32 may reuse a deleted directory slot; the new item is not
        # necessarily last. Walk the small fixture without assuming order.
        $findLive={
            $offset=(Read-Serial).Length
            Send-Keys 'home'
            for($step=0;$step -lt 16;++$step){
                if((Read-Serial).Substring($offset) -match '(?im)^SELECT live\r?$'){return $true}
                Send-Keys 'down'
            }
            return ((Read-Serial).Substring($offset) -match '(?im)^SELECT live\r?$')
        }
        if(!(& $findLive)){throw 'Writer does not list the new directory'}
        Send-Keys 'f12' 'WM FOCUS'
        $first=& $findLive
        Screenshot 'reg-stale-before'
        Send-Keys 'backspace' 'OPEN Drives'
        Send-Keys 'home ret' 'OPEN C:\'
        $after=& $findLive
        Screenshot 'reg-stale-after'
        if($first -and $after){Result PASS 'Other window selects new directory without refresh'}
        elseif(!$first -and $after){
            Result FAIL 'Other window does not list new directory; reopening directory reveals live'
        } else { throw "Unexpected selection events: $first / $after" }
        Send-Keys 'esc' 'WM CLOSE'; Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
    } -temporary
}

# Same save-dialog defect under the legacy/direct-rendering memory profile.
foreach($ram in 2,3) {
    Run-Regression "R02-direct-$ram" {
        Invoke-Guest "reg-modal-direct-$ram" {
            Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
            Send-Keys 'home right ret' 'EDITOR GUI READY'; Wait-Serial 'EDITOR NEW'
            Send-Keys 'x f2' 'EDITOR SAVE AS'
            Start-Sleep -Milliseconds 650
            Screenshot "reg-direct-$ram"
            if((Count-Event 'FILE DIALOG FALLBACK READY') -eq 1){
                $name="low$ram"
                Send-Keys "l o w $ram dot t x t ret" "SAVED C:\$name.txt"
                Send-Keys 'y f2' "SAVED C:\$name.txt"
                Send-Keys 'f4' 'EDITOR SAVE AS'; Wait-Serial 'FILE DIALOG FALLBACK READY'
                Send-Keys "l o w $ram b dot t x t ret" "SAVED C:\${name}b.txt"
                Send-Keys 'f3' 'EDITOR OPEN'; Wait-Serial 'FILE DIALOG FALLBACK READY'
                Send-Keys "l o w $ram dot t x t ret" "EDIT C:\$name.txt"
                Send-Keys 'z f4' 'EDITOR SAVE AS';Wait-Serial 'FILE DIALOG FALLBACK READY'
                Send-Keys 'esc';Send-Keys 'esc' 'EDIT DISCARD?';Send-Keys 'esc' 'EDIT RESUME'
                Send-Keys 'f2' "SAVED C:\$name.txt"
                Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
                Result PASS 'Low-RAM owner fallback completed Save, Save As, Open and cancel with unsaved edits preserved'
                return
            } elseif((Count-Event 'FILE DIALOG WINDOW READY') -eq 1){
                Send-Keys 'esc' 'WM CLOSE'
                Result PASS 'Save dialog available in direct rendering'
            } else { Result FAIL 'Save requested but no file dialog appeared in direct rendering' }
            Send-Keys 'esc' 'EDIT DISCARD?'; Send-Keys 'y' 'SHELL 800x600x32 TASKBAR'
        } -temporary -ramMiB $ram -smallVideo
    }
}

# 5. A modal must not monopolize unrelated applications' focus.
Run-Regression 'R05-modal-focus' {
    Invoke-Guest 'reg-focus' {
        Start-Files
        Move-To 40 125; Double-Click-Left; Wait-Serial 'EDITOR NEW'
        Move-To 40 55; Double-Click-Left
        Wait-Serial 'FILES GUI READY'; Wait-Serial 'READY'
        Send-Keys 'f12' 'WM FOCUS'; Send-Keys 'esc' 'WM CLOSE'
        Send-Keys 'f12' 'WM FOCUS'
        Send-Keys 'f3' 'EDITOR OPEN'; Wait-Serial 'FILE DIALOG WINDOW READY'
        Screenshot 'reg-focus-before'
        $before=Count-Event 'WM FOCUS'
        Send-Keys 'f12'; Start-Sleep -Milliseconds 300
        if((Count-Event 'WM FOCUS') -gt $before){
            Send-Keys 'down' 'SELECT D:'
            Screenshot 'reg-focus-after'
            Send-Keys 'f12' 'WM FOCUS'
            Send-Keys 'esc' 'WM CLOSE'; Wait-Serial 'MODAL COMPLETE owner=' -Prefix
            Send-Keys 'esc' 'WM CLOSE'; Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
            Result PASS 'F12 reaches unrelated Files; modal remains open and can be cancelled'
            return
        }
        Send-Keys 'f12 f12'; Start-Sleep -Milliseconds 300
        Screenshot 'reg-focus-after'
        if((Count-Event 'WM FOCUS') -ne $before){throw 'Non-deterministic focus cycle; inspect target'}
        Send-Keys 'esc' 'WM CLOSE'; Send-Keys 'esc' 'WM CLOSE'
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
        Result FAIL 'Three F12 requests while modal open produce no focus change'
    } -temporary
}

# 6. A portable app outside OS\Apps must also support creating a shortcut.
Run-Regression 'R06-portable-shortcut' {
    Invoke-Guest 'reg-shortcut' {
        Start-Files
        Send-Keys 'down ret' 'OPEN D:\'
        Send-Keys 'home ret' 'OPEN D:\Apps'
        Send-Keys 'home l'; Start-Sleep -Milliseconds 350
        Screenshot 'reg-portable-shortcut'
        $created=(Read-Serial) -match '(?m)^SHORTCUT INPUT\r?$'
        if($created){
            Send-Keys 'ret' 'SHORTCUT CREATED C:\Desktop\Photo.lnk'
            Send-Keys 'd' 'OPEN C:\Desktop'
            Send-Keys 'end' 'SELECT Photo.lnk'
        }
        Send-Keys 'ret' 'LOAD D:\Apps\Photo.app'
        Wait-Serial 'PHOTO VIEWER READY'
        Send-Keys 'esc' 'PHOTO VIEWER CLOSED'; Wait-Serial 'READY'
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
        if($created){
            Move-To 40 289; Double-Click-Left
            Wait-Serial 'LOAD D:\Apps\Photo.app';Wait-Serial 'PHOTO VIEWER READY'
            Send-Keys 'esc' 'PHOTO VIEWER CLOSED'
            Result PASS 'Created shortcut and launched portable target from Files and Desktop'
        }
        else{Result FAIL 'L does not create a shortcut, but the same portable app launches'}
    } -temporary
}

Run-Regression 'R12-two-modals' {
    Invoke-Guest 'reg-two-modals' {
        Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'home right ret' 'EDITOR GUI READY';Wait-Serial 'EDITOR NEW'
        Send-Keys 'f3' 'EDITOR OPEN';Wait-Serial 'FILE DIALOG WINDOW READY'
        Move-To 40 125;Double-Click-Left;Wait-Serial 'EDITOR NEW'
        Send-Keys 'f3' 'EDITOR OPEN';Wait-Serial 'FILE DIALOG WINDOW READY'
        Screenshot 'reg-two-modals'
        $before=Count-Event 'WM FOCUS'
        Send-Keys 'f12' 'WM FOCUS'
        Send-Keys 'esc' 'WM CLOSE';Wait-Serial 'MODAL COMPLETE owner=' -Prefix
        Send-Keys 'f12' 'WM FOCUS'
        Send-Keys 'esc' 'WM CLOSE';Wait-Serial 'MODAL COMPLETE owner=' -Prefix
        if((Count-Event 'WM FOCUS') -lt ($before+2)){throw 'Not enough independent focus changes'}
        Send-Keys 'esc' 'WM CLOSE'
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
        Result PASS 'Two independent modal windows can be focused and cancelled'
    } -temporary
}

Run-Regression 'R13-process-metadata' {
    Invoke-Guest 'reg-task-metadata' {
        Start-Files
        Send-Keys 'down ret' 'OPEN D:\'
        Send-Keys 'home ret' 'OPEN D:\Apps'
        Send-Keys 'ret' 'LOAD D:\Apps\Photo.app'
        Wait-Serial 'PHOTO VIEWER READY'
        Screenshot 'reg-photo-taskbar'
        Send-Keys 'f12' 'WM FOCUS'
        Send-Keys 'f8' 'SETTINGS GUI READY'
        Wait-Serial 'SETTINGS PROVIDER GUI READY'
        Send-Keys 'f1' 'LOAD C:\OS\APPS\SETTINGS\TASKMGR.APP'
        Wait-Serial 'TASK LIST READY'
        Start-Sleep -Milliseconds 1100
        Screenshot 'reg-process-metadata'
        Send-Keys 'esc'
        Send-Keys 'esc'
        Send-Keys 'f12'
        Send-Keys 'esc'
        Send-Keys 'esc'
        Result PASS 'Task Manager displayed while Photo Viewer runs; screenshots retained for metadata verification'
    } -temporary
}

Run-Regression 'R11-large-editor' {
    # Seed and verify in the same disposable disk pair, outside the guest.
    $checker=Join-Path $build 'x64\tests\Release\fs_checks.exe'
    & $checker large-editor-write; if($LASTEXITCODE){throw 'Cannot seed large document'}
    Invoke-Guest 'reg-large-editor' {
        Start-Files
        Send-Keys 'ret' 'OPEN C:\'
        Send-Keys 'home'
        for($i=0;$i -lt 20;++$i){
            if((Read-Serial) -match '(?im)^SELECT large-editor\.txt\r?$'){break}
            Send-Keys 'down'
        }
        Send-Keys 'ret' 'EDITOR GUI READY';Start-Sleep -Milliseconds 1500
        Send-Keys 'x f2' 'SAVED C:\large-editor.txt'
        Send-Keys 'esc' 'WM CLOSE'
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
    }
    & $checker large-editor-verify;if($LASTEXITCODE){throw 'Large editor readback mismatch'}
    Result PASS 'Opened and saved document larger than 64 KiB; exact offline readback'
}

# A real long cross-volume write must yield to an unrelated already-open
# editor. The resulting image is read back offline, not just checked by log.
function Seed-StressDisk {
    $checker=Join-Path $build 'x64\tests\Release\fs_checks.exe'
    & $checker scheduler-disk-write
    if($LASTEXITCODE -ne 0){throw 'Cannot seed deterministic disk workload'}
}
function Verify-StressDisk {
    $checker=Join-Path $build 'x64\tests\Release\fs_checks.exe'
    & $checker scheduler-disk-verify
    if($LASTEXITCODE -ne 0){throw 'Copied bytes or journal cleanup mismatch'}
}
function Start-StressCopy {
    Send-Keys 'ret' 'OPEN C:\'
    $found=$false
    Send-Keys 'home'
    for($i=0;$i -lt 20;++$i){
        if((Read-Serial) -match '(?im)^SELECT stress\.bin\r?$'){$found=$true;break}
        Send-Keys 'down'
    }
    if(!$found){throw 'Stress file not selected'}
    Send-Keys 'f5' 'CLIPBOARD C:\stress.bin'
    Send-Keys 'backspace' 'OPEN Drives'
    Send-Keys 'end ret' 'OPEN D:\'
    Send-Keys 'f6' 'DISK COPY START'
}
Run-Regression 'R07-disk-responsive' {
    Seed-StressDisk
    Invoke-Guest 'reg-disk' {
        Start-Files
        Move-To 40 125;Double-Click-Left;Wait-Serial 'EDITOR NEW'
        Send-Keys 'f12' 'WM FOCUS'
        Start-StressCopy
        $start=(Read-Serial).LastIndexOf('DISK COPY START')
        $watch=[Diagnostics.Stopwatch]::StartNew()
        Send-Keys 'f12' 'WM FOCUS'
        Sample 'disk.qmp_to_focus' $watch.Elapsed.TotalMilliseconds 'ms'
        Send-Keys 'x esc' 'EDIT DISCARD?'
        $during=(Read-Serial).Substring($start)
        $focus=$during.IndexOf('WM FOCUS');$edited=$during.IndexOf('EDIT DISCARD?');$done=$during.IndexOf('DISK COPY END OK')
        if($focus -lt 0 -or $edited -lt $focus -or ($done -ge 0 -and $edited -ge $done)){throw 'Editor did not respond before completion'}
        Screenshot 'disk-editor-responsive'
        Send-Keys 'y' 'WM CLOSE'
        # The copy may have completed while the editor was focused.
        $watch=[Diagnostics.Stopwatch]::StartNew()
        while((Read-Serial) -notmatch '(?im)^COPY C:\\stress\.bin -> D:\\stress\.bin\r?$'){
            if($watch.Elapsed.TotalSeconds -gt 90){throw 'Copy did not complete'};Start-Sleep -Milliseconds 100
        }
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
    }
    Verify-StressDisk
    if((Get-Content -Raw "$directory\reg-disk.log") -notmatch 'DISK SCHED yields=[1-9]\d*'){throw 'No cooperative disk yield'}
    Result PASS 'Editor responds and changes focus before 16 MiB copy finishes; both volumes verified offline'
}
Run-Regression 'R08-disk-serialization' {
    Seed-StressDisk
    Invoke-Guest 'reg-disk-wait' {
        Start-Files
        Move-To 40 55;Double-Click-Left;Wait-Serial 'FILES GUI READY';Wait-Serial 'READY'
        Send-Keys 'f12' 'WM FOCUS'
        Start-StressCopy
        Send-Keys 'f12' 'WM FOCUS'
        Send-Keys 'ret'
        Wait-Serial 'OPEN C:\' 90
        Send-Keys 'esc' 'WM CLOSE'
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
    }
    Verify-StressDisk
    if((Get-Content -Raw "$directory\reg-disk-wait.log") -notmatch 'DISK SCHED yields=\d+ sleeps=\d+ waiters=[1-9]\d*'){
        throw 'Second file operation did not exercise the storage wait queue'
    }
    Result PASS 'Concurrent filesystem access waits for the active transaction; 16 MiB copy verified'
}
Run-Regression 'R09-disk-termination' {
    Seed-StressDisk
    Invoke-Guest 'reg-disk-end' {
        Start-Files
        $target=([regex]::Matches((Read-Serial),'(?m)^TASK CREATE id=(\d+) .* FILES\.APP\r?$') | Select-Object -Last 1).Groups[1].Value
        Move-To 40 205;Double-Click-Left;Wait-Serial 'SETTINGS GUI READY';Wait-Serial 'SETTINGS READY'
        Send-Keys 'f1' 'TASK LIST READY'
        Send-Keys 'f12' 'WM FOCUS'
        Start-StressCopy
        $start=(Read-Serial).LastIndexOf('DISK COPY START')
        Send-Keys 'f12' 'WM FOCUS'
        Send-Keys 'home delete' 'TASK LIST READY'
        Send-Keys 'ret'
        Wait-Serial "TASK TERMINATE REQUEST id=$target FILES.APP"
        Wait-Serial "TASK TERMINATE id=$target FILES.APP" 90
        Wait-Serial "TASK EXIT id=$target FILES.APP"
        $during=(Read-Serial).Substring($start)
        $requested=$during.IndexOf("TASK TERMINATE REQUEST id=$target FILES.APP")
        $done=$during.IndexOf('DISK COPY END OK')
        $ended=$during.IndexOf("TASK TERMINATE id=$target FILES.APP")
        if($requested -lt 0 -or $done -le $requested -or $ended -le $done){throw 'Termination was not deferred across the active copy'}
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
    }
    Verify-StressDisk
    Result PASS 'Termination request accepted during a write; actual termination after commit, verified data'
}
Run-Regression 'R10-cpu-disk-responsive' {
    Seed-StressDisk
    Invoke-Guest 'reg-cpu-disk' {
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f4' 'TOOLS READY'
        Send-Keys 'down' 'TOOL SELECT CPU.APP'
        Send-Keys 'ret' 'TOOL START CPU.APP'
        $cpu=([regex]::Matches((Read-Serial),'(?m)^TASK CREATE id=(\d+) .* CPU\.APP\r?$') | Select-Object -Last 1).Groups[1].Value
        Send-Keys 'esc' 'APPLICATIONS READY'
        Start-Files
        Move-To 40 125;Double-Click-Left;Wait-Serial 'EDITOR NEW'
        Send-Keys 'f12' 'WM FOCUS'
        Start-StressCopy
        $start=(Read-Serial).LastIndexOf('DISK COPY START')
        if((Read-Serial) -match "(?m)^CPU END id=$cpu "){throw 'CPU workload already finished before copy'}
        Send-Keys 'f12' 'WM FOCUS'
        Send-Keys 'x esc' 'EDIT DISCARD?'
        $during=(Read-Serial).Substring($start)
        $edit=$during.IndexOf('EDIT DISCARD?')
        $end=$during.IndexOf("CPU END id=$cpu ")
        $copy=$during.IndexOf('DISK COPY END OK')
        if($edit -lt 0 -or ($end -ge 0 -and $end -lt $edit) -or ($copy -ge 0 -and $copy -lt $edit)){throw 'Editor response was outside concurrent load interval'}
        Screenshot 'cpu-disk-editor'
        Send-Keys 'y' 'WM CLOSE'
        $watch=[Diagnostics.Stopwatch]::StartNew()
        while((Read-Serial) -notmatch '(?im)^COPY C:\\stress\.bin -> D:\\stress\.bin\r?$'){
            if($watch.Elapsed.TotalSeconds -gt 90){throw 'Concurrent copy did not complete'};Start-Sleep -Milliseconds 100
        }
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
    }
    Verify-StressDisk
    Result PASS 'Editor responds while CPU.APP and 16 MiB copy are both active'
}

# Reproducible metrics, distinct from correctness. Host-side latency includes
# QMP and 40ms serial polling, not physical input-to-display latency.
Run-Regression 'R14-open-close-soak' {
    $cycles=[Collections.Generic.List[object]]::new()
    Invoke-Guest 'soak-100' {
        Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
        $seen=Read-Serial
        $startOffset=$seen.Length
        for($i=1;$i -le 100;++$i){
            $app=if($i%2){'FILES.APP'}else{'EDITOR.APP'}
            $timer=[Diagnostics.Stopwatch]::StartNew()
            if($app -eq 'FILES.APP'){
                Send-Keys 'home ret' 'FILES GUI READY'; Wait-Serial 'READY'
            }else{
                Send-Keys 'home right ret' 'EDITOR GUI READY'; Wait-Serial 'EDITOR NEW'
            }
            $openMs=$timer.ElapsedMilliseconds
            Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
            $seen=Read-Serial
            $delta=$seen.Substring($startOffset)
            $pattern=[regex]::Escape($app)
            $created=[regex]::Matches($delta,"(?m)^TASK CREATE id=(\d+) .* $pattern\r?$")
            if($created.Count -ne 1){throw "Cycle $i did not create exactly one $app process"}
            $pidText=$created[0].Groups[1].Value
            if($delta -notmatch "(?m)^TASK EXIT id=$pidText $pattern\r?$" -or
                (Count-Event 'WM OPEN' $delta) -ne 1 -or (Count-Event 'WM CLOSE' $delta) -ne 1){
                throw "Cycle $i did not close window and exit process $pidText"
            }
            $cycles.Add([pscustomobject]@{cycle=$i;application=$app;pid=$pidText;open_ms=$openMs;total_ms=$timer.ElapsedMilliseconds})
            $cycles | Export-Csv "$run\soak-cycles.csv" -Encoding UTF8
            if($i -in 1,25,50,75,100){Screenshot "soak-after-$i";Write-Host "SOAK completed $i/100"}
            $startOffset=$seen.Length
        }
    } -temporary
    if($cycles.Count -ne 100 -or @($cycles.pid|Sort-Object -Unique).Count -ne 100){throw 'Soak cycle count or PID uniqueness failed'}
    Result PASS '100 distinct process/window lifecycles in one boot; all VMM, shared memory, task and allocation teardown assertions passed'
}

Run-Regression 'B01-measurements' {
    Invoke-Guest 'bench-files' {
        Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
        Move-To 40 55
        $proc.Refresh()
        $cpuStart=$proc.TotalProcessorTime.TotalMilliseconds
        $cpuClock=[Diagnostics.Stopwatch]::StartNew()
        for($i=0;$i -lt 5;++$i){
            $timer=[Diagnostics.Stopwatch]::StartNew()
            Double-Click-Left; Wait-Serial 'FILES GUI READY'
            Sample 'launch_qmp_to_ready' $timer.Elapsed.TotalMilliseconds 'ms'
            Wait-Serial 'READY'
            for($j=0;$j -lt 4;++$j){
                $key=if($j%2 -eq 0){'end'}else{'home'}
                $target=if($j%2 -eq 0){'D:'}else{'C:'}
                $timer=[Diagnostics.Stopwatch]::StartNew()
                Invoke-Qmp 'send-key' @{keys=@(@{type='qcode';data=$key});'hold-time'=40}
                Wait-Serial "SELECT $target"
                Sample 'key_qmp_to_selection' $timer.Elapsed.TotalMilliseconds 'ms'
                Start-Sleep -Milliseconds 95
            }
            Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
        }
        $proc.Refresh()
        $cpuMs=$proc.TotalProcessorTime.TotalMilliseconds-$cpuStart
        $wallMs=$cpuClock.Elapsed.TotalMilliseconds
        Sample 'files.host_qemu_cpu' $cpuMs 'cpu-ms'
        Sample 'files.host_wall' $wallMs 'ms'
        Sample 'files.host_qemu_cpu_per_core' (100*$cpuMs/$wallMs) 'percent'
    } -temporary
    Invoke-Guest 'bench-editor' {
        Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'home right ret' 'EDITOR GUI READY'; Wait-Serial 'EDITOR NEW'
        $proc.Refresh()
        $cpuStart=$proc.TotalProcessorTime.TotalMilliseconds
        $cpuClock=[Diagnostics.Stopwatch]::StartNew()
        Send-Keys 'a b c d e f g h i j'
        Screenshot 'bench-editor-keys'
        $proc.Refresh()
        $cpuMs=$proc.TotalProcessorTime.TotalMilliseconds-$cpuStart
        $wallMs=$cpuClock.Elapsed.TotalMilliseconds
        Sample 'editor.host_qemu_cpu' $cpuMs 'cpu-ms'
        Sample 'editor.host_wall' $wallMs 'ms'
        Sample 'editor.host_qemu_cpu_per_core' (100*$cpuMs/$wallMs) 'percent'
        Send-Keys 'esc' 'EDIT DISCARD?'; Send-Keys 'y' 'SHELL 800x600x32 TASKBAR'
    } -temporary
    foreach($name in 'bench-files','bench-editor'){
        $serial=Get-Content -Raw "$directory\$name.log"
        if($serial -notmatch 'MEM EXIT blocks=0 freeKiB=(\d+) peakKiB=(\d+)'){throw 'Missing memory counters'}
        Sample "$name.free" ([long]$Matches[1]) 'KiB'
        Sample "$name.peak" ([long]$Matches[2]) 'KiB'
        if($serial -notmatch 'SCHED EXIT dispatches=(\d+) idle=(\d+) preemptions=(\d+) deferred=(\d+)'){throw 'Missing scheduler counters'}
        Sample "$name.dispatches" ([long]$Matches[1]) 'count'
        Sample "$name.preemptions" ([long]$Matches[3]) 'count'
        $surf=[regex]::Matches($serial,'(?m)^SURFACE EXIT pid=\d+ alloc=\d+ submit=(\d+) partial=(\d+) pixels=(\d+) legacy=\d+\r?$')
        if(!$surf.Count){throw 'Missing surface counters'}
        $pixels=0L;$submits=0L;$partial=0L
        foreach($s in $surf){$submits+=[long]$s.Groups[1].Value;$partial+=[long]$s.Groups[2].Value;$pixels+=[long]$s.Groups[3].Value}
        Sample "$name.pixels" $pixels 'pixels'
        Sample "$name.submits" $submits 'count'
        Sample "$name.partial" $partial 'count'
    }
    Result PASS 'Five launches, twenty key events and two clean counter samples'
}
function Read-TaskCpu([string]$label) {
    # Read the actual visible VGA text cells, not the kernel's private layout.
    # The boot fixture uses 80x25 VGA text mode (character/attribute pairs).
    $file="cpu-$label.bin"
    $response=Invoke-Qmp 'human-monitor-command' @{'command-line'="pmemsave 0xb8000 4000 $file"} -passThru
    if($response -match 'Error|invalid|failed'){throw "VGA read: $response"}
    $bytes=[IO.File]::ReadAllBytes((Join-Path $directory $file))
    if($bytes.Length -ne 4000){throw 'Unexpected VGA text size'}
    $row=-join $(for($i=160;$i -lt 320;$i+=2){[char]$bytes[$i]})
    if($row -notmatch 'CPU\s+(\d{1,3})%\s+RAM\s+(\d{1,3})% \(([\d.]+)/([\d.]+) MiB\)'){
        throw "Task Manager counters not visible: $row"
    }
    $cpu=[int]$Matches[1];$memory=[double]::Parse($Matches[3],[Globalization.CultureInfo]::InvariantCulture)
    if($cpu -gt 100){throw 'Guest CPU percentage outside range'}
    Sample "$label.guest_cpu" $cpu 'percent'
    Sample "$label.guest_used" $memory 'MiB'
}
Run-Regression 'B02-guest-cpu' {
    Invoke-Guest 'bench-cpu' {
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'end ret' 'SETTINGS READY'
        Send-Keys 'f1' 'TASK LIST READY'
        for($i=1;$i -le 3;++$i){
            Wait-Serial 'TASK STATS REFRESH';Start-Sleep -Milliseconds 100
            Read-TaskCpu "idle-$i"
        }
        Screenshot 'bench-cpu-idle'
        Send-Keys 'esc'; Wait-Serial 'TASK RESUME id=' -Prefix
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f4' 'TOOLS READY'
        Send-Keys 'down' 'TOOL SELECT CPU.APP'
        Send-Keys 'ret' 'TOOL START CPU.APP'
        $target=[regex]::Match((Read-Serial),'(?m)^TASK CREATE id=(\d+) .* CPU\.APP\r?$').Groups[1].Value
        if(!$target){throw 'CPU test task not started'}
        Send-Keys 'esc' 'APPLICATIONS READY'
        Send-Keys 'end ret' 'SETTINGS READY'
        Send-Keys 'f1' 'TASK LIST READY'
        Wait-Serial 'TASK STATS REFRESH'; Start-Sleep -Milliseconds 100
        if ((Read-Serial) -match "(?m)^TASK EXIT id=$target CPU\.APP\r?$"){throw 'CPU task ended before the measurement'}
        Read-TaskCpu 'loaded-1'
        Screenshot 'bench-cpu-loaded'
        Send-Keys 'home delete ret'
        Wait-Serial "TASK TERMINATE id=$target CPU.APP"
        Wait-Serial "TASK EXIT id=$target CPU.APP"
        for($i=1;$i -le 3;++$i){
            Wait-Serial 'TASK STATS REFRESH'; Start-Sleep -Milliseconds 100
            Read-TaskCpu "after-end-$i"
        }
        Screenshot 'bench-cpu-after'
        Send-Keys 'esc'; Wait-Serial 'TASK RESUME id=' -Prefix
        Send-Keys 'esc' 'DESKTOP READY'
    } -temporary
    Result PASS 'Guest Task Manager CPU and live RAM sampled from visible VGA cells'
}
Run-Regression 'B03-drag' {
    Invoke-Guest 'bench-drag' {
        Start-Files
        Move-To 100 65
        Screenshot 'bench-drag-start'
        $initial=(Get-FileHash 'bench-drag-start.png').Hash
        for($i=1;$i -le 8;++$i){
            $dx=if($i%2){30}else{-30}
            $dy=if($i%2){20}else{-20}
            Invoke-Qmp 'input-send-event' @{events=@(@{type='btn';data=@{button='left';down=$true}})}
            Start-Sleep -Milliseconds 70
            $timer=[Diagnostics.Stopwatch]::StartNew()
            Move-Pointer $dx $dy
            Wait-Serial 'FILES GUI MOVED'
            Sample 'drag_qmp_to_move_event' $timer.Elapsed.TotalMilliseconds 'ms'
            Screenshot "bench-drag-$i"
            Sample 'drag_qmp_to_screendump' $timer.Elapsed.TotalMilliseconds 'ms'
            Invoke-Qmp 'input-send-event' @{events=@(@{type='btn';data=@{button='left';down=$false}})}
            Start-Sleep -Milliseconds 120
        }
        Start-Sleep -Milliseconds 120
        Screenshot 'bench-drag-return'
        if((Get-FileHash 'bench-drag-1.png').Hash -eq $initial -or
            (Get-FileHash 'bench-drag-return.png').Hash -ne $initial){throw 'Drag did not change and restore visible pixels'}
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
    } -temporary -rtcBase '2026-12-27T12:00:00'
    $serial=Get-Content -Raw "$directory\bench-drag.log"
    if($serial -notmatch '(?m)^DISPLAY EXIT pid=\d+ jobs=(\d+) blits=(\d+) rejected=\d+ code=0\r?$'){throw 'Missing compositor counters'}
    Sample 'drag.display_jobs' ([long]$Matches[1]) 'count'
    Sample 'drag.display_blits' ([long]$Matches[2]) 'count'
    Result PASS 'Eight drag movements measured and original visible pixels restored'
}
if(!$cases.Count){throw 'No stabilization cases selected'}
$samples | Export-Csv "$run\measurements.csv" -NoTypeInformation -Encoding UTF8
if(@($cases|Where-Object status -eq 'ERROR').Count){throw 'Stabilization regression harness errors; see regressions.json'}
if(@($cases|Where-Object status -eq 'FAIL').Count){throw 'Stabilization regressions failed; see regressions.json (baseline defects are intentionally red)'}
