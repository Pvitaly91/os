# Run only via tools/vm.ps1 -Test. All writes are confined to its private pair.
Add-Type -AssemblyName System.Drawing
function Open-UiOther {
    Send-Keys 'f8' 'SETTINGS GUI READY'
    Wait-Serial 'SETTINGS PROVIDER GUI READY'
    foreach($i in 1..4){Send-Keys 'tab' 'SETTINGS PROVIDER GUI READY'}
    Start-Sleep -Milliseconds 250
}
function Open-UiFiles {
    Send-Keys 'home ret' 'FILES GUI READY'
    Wait-Serial 'READY'
    Start-Sleep -Milliseconds 270
}
function Measure-UiDrag([string]$label) {
    # Same event stream and bounds in each build. This is host response
    # latency (QMP input to guest serial acknowledgement), not VSync.
    $samples=foreach($op in 'MOVED','RESIZED'){
        if($op -eq 'MOVED'){Move-To 100 65}else{Move-To 62 56}
        foreach($n in 1..10){
            $d=if($n%2){12}else{-12}
            Invoke-Qmp 'input-send-event' @{events=@(@{type='btn';data=@{button='left';down=$true}})}
            Start-Sleep -Milliseconds 80
            $sw=[Diagnostics.Stopwatch]::StartNew()
            Move-Pointer $d $d
            while((Read-Serial).IndexOf("FILES GUI $op",$script:offset) -lt 0 -and $sw.ElapsedMilliseconds -lt 3000){Start-Sleep -Milliseconds 1}
            Wait-Serial "FILES GUI $op" 2
            $sw.Stop()
            Invoke-Qmp 'input-send-event' @{events=@(@{type='btn';data=@{button='left';down=$false}})}
            Start-Sleep -Milliseconds 115
            [pscustomobject]@{operation=$op;sample=$n;elapsedUs=[int]($sw.Elapsed.TotalMilliseconds*1000)}
        }
    }
    $samples | Export-Csv "$directory\$label-latency.csv" -NoTypeInformation
}
function Test-UiPass([string]$label) {
    Send-Keys 'esc' 'DESKTOP READY'
    if((Read-Serial) -match 'LIB MAP .* slot=11 '){throw 'UIFX in text mode'}
    Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
    Open-UiFiles
    Screenshot "$label-drives"
    Measure-UiDrag $label
    Move-To 10 500
    Send-Keys 'ret' 'OPEN C:\'
    Send-Keys 'down' 'SELECT Привіт.txt'
    Start-Sleep -Milliseconds 350
    Screenshot "$label-dusk"
    Send-Keys 'backspace home' 'OPEN Drives'
    Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
    Open-UiOther
    Screenshot "$label-other"
    Send-Keys '6' 'THEME NOW AURORA'
    Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
    Open-UiFiles
    Send-Keys 'ret' 'OPEN C:\'
    Send-Keys 'down' 'SELECT Привіт.txt'
    Start-Sleep -Milliseconds 350
    Screenshot "$label-aurora"
    Send-Keys 'backspace home' 'OPEN Drives'
    Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
    Open-UiOther
    Send-Keys '6' 'THEME NOW DUSK'
    Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
}
if($env:OS_UIFX_CASE -eq 'baseline'){
    Invoke-Guest 'uifx-original' { Test-UiPass 'original' } -ramMiB 64
    Record-Result 'PASS baseline rendering and input'
    return
}

if($env:OS_UIFX_CASE -eq 'negative'){
    . "$PSScriptRoot\uifx-failures.ps1"
    return
}
function Assert-UiMaps([string]$label,[bool]$enhanced){
    $trace=[IO.File]::ReadAllText("$directory\$label.log")
    $maps=[regex]::Matches($trace,'(?m)^LIB MAP pid=(\d+) slot=11 code=(\d+) data=(\d+) ro=(\d+) rw=(\d+) users=(\d+)')
    if($enhanced){
        if($trace -notmatch 'UI BOOT ENHANCED' -or $trace -match 'UIFX FALLBACK' -or !$maps.Count){throw 'Enhanced module unavailable'}
        if($trace -notmatch 'LIB MAP pid=\d+ slot=11 .* users=2'){throw 'UIFX was not shared'}
        if($trace -notmatch 'UIFX FILES FRAME' -or $trace -notmatch 'UIFX FILES END'){throw 'Animation incomplete'}
        if([regex]::Matches($trace,'UI TIMER START').Count -ne [regex]::Matches($trace,'UI TIMER STOP').Count){throw 'Animation timer not stopped'}
        $entries=$maps[0].Groups
        Record-Result "UIFX $label mapped=$($maps.Count) firstRO=$($entries[4].Value) privatePerClient=$($entries[5].Value)"
    }elseif($trace -notmatch 'UI BOOT BASIC' -or $maps.Count -or $trace -match 'UIFX FALLBACK|UI TIMER START|UIFX FILES|UI ICON disk SVG'){
        throw 'Basic attempted effects'
    }
}
function Compare-UiRegion([string]$a,[string]$b,[int]$x,[int]$y,[int]$w,[int]$h,[int]$minimum){
    $left=[Drawing.Bitmap]::new("$directory\$a.png")
    $right=[Drawing.Bitmap]::new("$directory\$b.png")
    try {
        $changed=0
        for($i=$x;$i -lt $x+$w;++$i){for($j=$y;$j -lt $y+$h;++$j){
            if($left.GetPixel($i,$j).ToArgb() -ne $right.GetPixel($i,$j).ToArgb()){++$changed}
        }}
        Record-Result "$a vs $b at $x,$y $w x $h -> $changed different pixels"
        if(($minimum -eq 0 -and $changed) -or $changed -lt $minimum){throw "Pixel mismatch $a vs $b"}
    }finally{$left.Dispose();$right.Dispose()}
}
function Enable-UiProfile {
    Open-UiOther
    Send-Keys '8' 'UI NEXT ENHANCED'
    Start-Sleep -Milliseconds 250
    Screenshot 'basic-next-enhanced'
    Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
}
if($env:OS_UIFX_CASE -eq 'icons'){
    . "$PSScriptRoot\uifx-icons.ps1"
    return
}
if($env:OS_UIFX_CASE -in 'stress','low','modes'){
    . "$PSScriptRoot\uifx-stress.ps1"
    return
}
function Test-UiSelection {
    Open-UiFiles
    Move-To 14 510
    Send-Keys 'home'
    Start-Sleep -Milliseconds 260
    Screenshot 'selection-before'
    Invoke-Qmp 'send-key' @{keys=@(@{type='qcode';data='down'});'hold-time'=35}
    Wait-Serial 'UIFX FILES START'
    Wait-Serial 'UIFX FILES FRAME'
    Screenshot 'selection-between'
    Wait-Serial 'UIFX FILES END'
    Start-Sleep -Milliseconds 160
    Screenshot 'selection-after'
    $before=[regex]::Matches((Read-Serial),'UIFX FILES FRAME|UI METRIC pid=\d+ partial').Count
    Start-Sleep -Milliseconds 900
    $after=[regex]::Matches((Read-Serial),'UIFX FILES FRAME|UI METRIC pid=\d+ partial').Count
    if($before -ne $after){throw 'Unexpected redraw while idle'}
    Record-Result "PASS selection idle samples=$before/$after"
    Send-Keys 'up down up down up' 'SELECT C:'
    Start-Sleep -Milliseconds 300
    Send-Keys 'ret' 'OPEN C:\'
    Send-Keys 'down' 'SELECT Привіт.txt'
    Start-Sleep -Milliseconds 290
    Send-Keys 'p' 'FILES PREVIEW ON'
    Wait-Serial 'FILES PREVIEW UTF-8' 18
    Start-Sleep -Milliseconds 220
    Screenshot 'enhanced-preview'
    Send-Keys 'p' 'FILES PREVIEW OFF'
    Send-Keys 'ret' 'EDITOR GUI READY'
    Wait-Serial 'EDIT C:\Привіт.txt'
    Start-Sleep -Milliseconds 300
    Screenshot 'enhanced-editor'
    Send-Keys 'esc' 'WM CLOSE'
    Send-Keys 'home' 'SELECT HELLO.TXT'
    Start-Sleep -Milliseconds 250
    Move-To 245 184
    foreach($down in $true,$false){
        Invoke-Qmp 'input-send-event' @{events=@(@{type='btn';data=@{button='right';down=$down}})}
        Start-Sleep -Milliseconds 60
    }
    Wait-Serial 'FILES CONTEXT MENU OPEN'
    Screenshot 'enhanced-menu'
    Send-Keys 'esc'
    Send-Keys 'home f5' 'CLIPBOARD C:\HELLO.TXT'
    Send-Keys 'backspace down ret' 'OPEN D:\'
    Send-Keys 'f6' 'COPY C:\HELLO.TXT -> D:\HELLO.TXT'
    Send-Keys 'backspace home ret' 'OPEN C:\'
    Send-Keys 'home f2' 'RENAME INPUT'
    Send-Keys 'end backspace backspace backspace x y z ret' 'FILEOPS RENAMED'
    Send-Keys 'backspace home' 'OPEN Drives'
    Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
}
function Test-UiMenu {
    $pos=(Read-Serial).Length
    Move-To 24 585;Click-Left
    Wait-Serial 'APP MENU READY'
    Start-Sleep -Milliseconds 400
    if((Read-Serial).Substring($pos) -match 'TASK CREATE .* FILES\.APP'){throw 'Transient launcher broker'}
    Screenshot 'enhanced-launcher'
    Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
}
function Restore-UiText {
    Send-Keys 'esc' 'DESKTOP READY'
    Send-Keys 'end ret' 'SETTINGS READY'
    Send-Keys 'home down down down down ret' 'SETTINGS PROVIDER TEXT READY'
    Send-Keys '8' 'UI NEXT BASIC'
    Start-Sleep -Milliseconds 150
    Screenshot 'text-next-basic'
    Send-Keys 'esc'
    Wait-Serial 'TASK RESUME id=' -Prefix
    Send-Keys 'esc' 'DESKTOP READY'
}
if($env:OS_UIFX_CASE -eq 'release'){
    $pair='fresh-'+[Guid]::NewGuid().ToString('N').Substring(0,12)
    New-SystemPair $build $run $pair
    $directory=Join-Path $run $pair
    Push-Location -LiteralPath $directory
    try {
        Invoke-Guest 'fx-release-select' {
            Send-Keys 'f9' 'SHELL 1600x900x32 TASKBAR'
            Open-UiOther
            Move-To 1030 500
            Click-Left
            Wait-Serial 'UI NEXT ENHANCED'
            Send-Keys 'esc' 'SHELL 1600x900x32 TASKBAR'
        } -ramMiB 64
        Assert-UiMaps 'fx-release-select' $false
        Invoke-Guest 'fx-release' {
            Send-Keys 'f9' 'SHELL 1600x900x32 TASKBAR'
            Open-UiFiles
            Send-Keys 'down' 'SELECT D:'
            Wait-Serial 'UIFX FILES END'
            Move-To 560 186
            Drag-Window 100 -32 'FILES GUI MOVED'
            Drag-Window 100 -32 'FILES GUI MOVED'
            Drag-Window 100 -32 'FILES GUI MOVED'
            Drag-Window 90 -26 'FILES GUI MOVED'
            Open-UiOther
            Send-Keys '6' 'THEME NOW AURORA'
            Send-Keys 'f1' 'TASK LIST READY'
            Send-Keys 'tab' 'ASSOCIATIONS READY'
            Send-Keys 'tab' 'DEVICES READY'
            # Settings is already placed alongside Files by the host.
            Move-To 24 885
            $pos=(Read-Serial).Length
            Click-Left
            Wait-Serial 'APP MENU READY'
            Start-Sleep -Milliseconds 450
            Check-Desktop 'fx-aurora-desktop' 1600 900
            if((Read-Serial).Substring($pos) -match 'TASK CREATE .* FILES\.APP'){throw 'Transient Files over Settings'}
            Send-Keys 'esc' 'WM CLOSE'
            Send-Keys 'esc' 'WM CLOSE'
            Send-Keys 'esc' 'SHELL 1600x900x32 TASKBAR'
        } -ramMiB 64
        Assert-UiMaps 'fx-release' $true
        Record-Result 'PASS release profile with mouse, overlap and Applications over Aurora'
    } finally {Pop-Location}
    return
}
# Measure identical actions on independent cold boots, excluding profile edits.
Invoke-Guest 'fx-bench-basic' { Test-UiPass 'basic' } -ramMiB 64
Assert-UiMaps 'fx-bench-basic' $false
Invoke-Guest 'fx-basic' {
    Send-Keys 'esc' 'DESKTOP READY'
    Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
    Enable-UiProfile
} -ramMiB 64
Assert-UiMaps 'fx-basic' $false
Invoke-Guest 'fx-bench-enhanced' { Test-UiPass 'enhanced' } -ramMiB 64
Assert-UiMaps 'fx-bench-enhanced' $true
Invoke-Guest 'fx-enhanced' {
    Send-Keys 'esc' 'DESKTOP READY'
    Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
    Test-UiMenu
    Test-UiSelection
    Restore-UiText
} -ramMiB 64
Assert-UiMaps 'fx-enhanced' $true
Invoke-Guest 'fx-restored' {
    Send-Keys 'esc' 'DESKTOP READY'
    Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
    Open-UiFiles
    Screenshot 'restored-drives'
    Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
} -ramMiB 64
Assert-UiMaps 'fx-restored' $false
Compare-UiRegion 'basic-drives' 'restored-drives' 70 87 660 144 0
Compare-UiRegion 'basic-drives' 'enhanced-drives' 70 87 660 144 150
Compare-UiRegion 'basic-dusk' 'enhanced-dusk' 200 193 205 24 15
Compare-UiRegion 'basic-aurora' 'enhanced-aurora' 200 193 205 24 15
Compare-UiRegion 'selection-before' 'selection-between' 200 174 520 45 200
Compare-UiRegion 'selection-between' 'selection-after' 200 174 520 45 200
Record-Result 'PASS Basic -> Enhanced -> Basic across cold boots, interactive Files and animation pixels'
