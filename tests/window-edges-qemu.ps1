# Loaded by qemu.ps1. Exercise the actual pixels and the independent task
# lifecycle, including the first launch from an empty desktop.
Add-Type -AssemblyName System.Drawing
function Assert-EdgePixels([string]$before,[string]$after,[int]$x,[int]$y,[int]$w,[int]$h,[bool]$changed) {
    $a=[Drawing.Bitmap]::new("$directory\$before.png")
    try {
        $b=[Drawing.Bitmap]::new("$directory\$after.png")
        try {
            $different=0;$total=0
            for($j=$y;$j -lt $y+$h;$j+=3){for($i=$x;$i -lt $x+$w;$i+=3){
                ++$total;if($a.GetPixel($i,$j) -ne $b.GetPixel($i,$j)){++$different}
            }}
            if(($changed -and $different -lt $total/2) -or (!$changed -and $different -gt 0)){
                throw "Window clipping mismatch $before -> $after ($different/$total)"
            }
        } finally {$b.Dispose()}
    } finally {$a.Dispose()}
}
function Launcher-WithoutBroker {
    $start=(Read-Serial).Length
    Move-To 24 585;Click-Left;Wait-Serial 'APP MENU READY'
    Start-Sleep -Milliseconds 400
    $trace=(Read-Serial).Substring($start)
    if($trace -match '(?m)^TASK CREATE .* FILES\.APP\r?$'){throw 'Transient Files launcher was created'}
    if([regex]::Matches($trace,'(?m)^WM OPEN\r?$').Count -ne 1){throw 'Expected exactly one new Applications window'}
}
function Drag-ToEdge([int]$x,[int]$y,[int]$dx,[int]$dy,[int]$steps){
    Move-To $x $y
    Invoke-Qmp 'input-send-event' @{events=@(@{type='btn';data=@{button='left';down=$true}})}
    Start-Sleep -Milliseconds 80
    for($i=0;$i -lt $steps;++$i){Move-Pointer $dx $dy;Start-Sleep -Milliseconds 55}
    Wait-Serial 'WM MOVED'
    Invoke-Qmp 'input-send-event' @{events=@(@{type='btn';data=@{button='left';down=$false}})}
    Start-Sleep -Milliseconds 220
}
Invoke-Guest 'window-edges' {
    Send-Keys 'esc' 'DESKTOP READY'
    Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
    Screenshot 'edge-desktop'
    Launcher-WithoutBroker
    Screenshot 'edge-first-launcher'
    Assert-EdgePixels 'edge-desktop' 'edge-first-launcher' 160 55 490 120 $false
    Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'ret' 'FILES GUI READY';Wait-Serial 'READY'
    Screenshot 'edge-centered'
    Drag-ToEdge 100 65 -120 -120 2
    Move-To 760 100
    Screenshot 'edge-left-top'
    Assert-EdgePixels 'edge-desktop' 'edge-left-top' 0 0 30 90 $true
    Send-Keys 'down' 'SELECT D:'
    Drag-ToEdge 80 10 120 100 5
    Move-To 20 100
    Screenshot 'edge-right-bottom'
    Assert-EdgePixels 'edge-desktop' 'edge-right-bottom' 775 530 22 25 $true
    Assert-EdgePixels 'edge-desktop' 'edge-right-bottom' 300 570 200 5 $false
    Send-Keys 'f11';Start-Sleep -Milliseconds 220
    Screenshot 'edge-maximized'
    Send-Keys 'f11';Start-Sleep -Milliseconds 220
    Screenshot 'edge-restored'
    Assert-EdgePixels 'edge-right-bottom' 'edge-restored' 775 530 22 25 $false
    Launcher-WithoutBroker
    Screenshot 'edge-with-files-launcher'
    Send-Keys 'esc' 'WM CLOSE'
    Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
} -ramMiB 64
Record-Result 'PASS partial off-screen movement, redraw, maximize/restore, taskbar clipping and direct Applications on empty and occupied desktop'
