# Dot-sourced by uifx-qemu.ps1. Persist changes only inside the test disk pair.
Invoke-Guest "fx-$env:OS_UIFX_CASE-seed" {
    Send-Keys 'esc' 'DESKTOP READY'
    Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
    Enable-UiProfile
} -ramMiB 64
Assert-UiMaps "fx-$env:OS_UIFX_CASE-seed" $false

if($env:OS_UIFX_CASE -eq 'modes'){
    . "$PSScriptRoot\window-edges-qemu.ps1"
    Invoke-Guest 'fx-modes' {
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
        Open-UiFiles
        Send-Keys 'ret' 'OPEN C:\'
        Move-To 251 205
        Double-Click-Left
        Wait-Serial 'FILES DOUBLE CLICK'
        Wait-Serial 'EDITOR GUI READY'
        Screenshot 'fx-double'
        Send-Keys 'esc' 'WM CLOSE'
        Send-Keys 'backspace home' 'OPEN Drives'
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
        foreach($size in @(@(1024,768),@(640,480))){
            $w,$h=$size
            $ready="SHELL $($w)x$($h)x32 TASKBAR"
            Send-Keys 'f6' $ready
            Open-UiFiles
            Send-Keys 'ret' 'OPEN C:\'
            Send-Keys 'down'
            Wait-Serial 'UIFX FILES END'
            Check-Desktop "fx-files-$w" $w $h
            Send-Keys 'backspace home' 'OPEN Drives'
            Send-Keys 'esc' $ready
            Open-UiOther
            Check-Desktop "fx-other-$w" $w $h
            Send-Keys 'esc' $ready
        }
        Send-Keys 'f6' 'SHELL 320x200x8 TASKBAR'
        $pos=(Read-Serial).Length
        Send-Keys 'right ret' 'EDITOR TEXT READY'
        Wait-Serial 'EDITOR NEW'
        Check-Desktop 'fx-compact' 320 200
        if((Read-Serial).Substring($pos) -match 'LIB MAP .* slot=11 '){throw 'UIFX in projected Editor'}
        Send-Keys 'esc' 'SHELL 320x200x8 TASKBAR'
        Send-Keys 'esc' 'DESKTOP READY'
    } -ramMiB 64
    Assert-UiMaps 'fx-modes' $true
    Record-Result 'PASS Enhanced off-screen windows, Applications, double click, 1024, 640 and projected Editor'
    return
}

if($env:OS_UIFX_CASE -eq 'low'){
    Invoke-Guest 'fx-low' {
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
        Open-UiFiles
        Send-Keys 'down' 'SELECT D:'
        Send-Keys 'home ret' 'OPEN C:\'
        Screenshot 'low-files'
        Send-Keys 'backspace home' 'OPEN Drives'
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'end ret' 'SETTINGS READY'
        Send-Keys 'home down down down down ret' 'SETTINGS PROVIDER TEXT READY'
        Send-Keys '8' 'UI NEXT BASIC'
        Screenshot 'low-text-recovery'
        Send-Keys 'esc'
        Wait-Serial 'TASK RESUME id=' -Prefix
        Send-Keys 'esc' 'DESKTOP READY'
    } -ramMiB 3 -cpuCount 1
    $trace=[IO.File]::ReadAllText("$directory\fx-low.log")
    if($trace -notmatch 'UI BOOT ENHANCED' -or
       [regex]::Matches($trace,'UIFX FALLBACK BASIC memory').Count -ne 1 -or
       $trace -match 'LIB MAP pid=\d+ slot=11 |UI TIMER START|UIFX FILES'){
        throw 'Low-memory fallback failed or attempted to activate effects'
    }
    Invoke-Guest 'fx-low-restored' {
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
        Open-UiFiles
        Screenshot 'low-restored'
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
    } -ramMiB 64
    Assert-UiMaps 'fx-low-restored' $false
    Record-Result 'PASS 3 MiB Enhanced fallback, text recovery and cold boot into Basic'
    return
}

Invoke-Guest 'fx-repeat' {
    Send-Keys 'esc' 'DESKTOP READY'
    Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
    foreach($cycle in 1..20){
        $begin=(Read-Serial).Length
        Open-UiFiles
        if($cycle%5 -eq 1){
            Move-To 100 65
            Drag-Window 12 12 'FILES GUI MOVED'
            Drag-Window -12 -12 'FILES GUI MOVED'
            Move-To 62 56
            Drag-Window 12 12 'FILES GUI RESIZED'
            Drag-Window -12 -12 'FILES GUI RESIZED'
            Move-To 14 510
        }
        Send-Keys 'home down' 'SELECT D:'
        Send-Keys 'up' 'SELECT C:'
        Wait-Serial 'UIFX FILES END'
        if($cycle -in 1,11,20){Screenshot "repeat-$cycle"}
        # Stop a second transition by closing the window before its deadline.
        Send-Keys 'down' 'SELECT D:'
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
        $sample=(Read-Serial).Substring($begin)
        if($sample -notmatch 'UIFX FILES FRAME' -or
           $sample -notmatch 'LIB UNMAP pid=\d+ slot=11 ' -or
           $sample -notmatch 'SURFACE EXIT pid=\d+ alloc=\d+ submit=\d+ partial=[1-9]\d* pixels=\d+ legacy=0' -or
           [regex]::Matches($sample,'UI TIMER START').Count -ne [regex]::Matches($sample,'UI TIMER STOP').Count){
            throw "Incomplete teardown or missing partial redraw in Files cycle $cycle"
        }
        if($cycle -in 10,20){
            Open-UiOther
            $theme=if($cycle -eq 10){'AURORA'}else{'DUSK'}
            Send-Keys '6' "THEME NOW $theme"
            Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
        }
    }
} -ramMiB 64
Assert-UiMaps 'fx-repeat' $true
Record-Result 'PASS 20 Files launches across Dusk and Aurora, move, resize, animation cancellation and teardown'
