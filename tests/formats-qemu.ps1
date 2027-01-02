# Loaded by qemu.ps1 in a private system-photo-test pair. No host drive access.
if($env:OS_FORMAT_CASE -in 'fault','low'){
    . "$PSScriptRoot\formats-fault.ps1"
    return
}
if($env:OS_FORMAT_CASE -eq 'usb'){
    . "$PSScriptRoot\formats-usb.ps1"
    return
}
function Start-FormatsFiles {
    Send-Keys 'esc' 'DESKTOP READY'
    Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'ret' 'FILES GUI READY'
    Wait-Serial 'READY'
}
function Wait-Preview([string]$kind,[string]$shot) {
    Wait-Serial "FILES PREVIEW $kind" 18
    Start-Sleep -Milliseconds 180
    if($shot){Screenshot $shot}
}
function Send-FormatChord([string]$key,[string]$expected) {
    Invoke-Qmp 'send-key' @{keys=@(@{type='qcode';data='ctrl'},@{type='qcode';data=$key});'hold-time'=60}
    Wait-Serial $expected 12
    Start-Sleep -Milliseconds 125
}
function Assert-FormatSharing([string]$trace,[int]$slot) {
    $maps=[regex]::Matches($trace,('(?m)^LIB MAP pid=(\d+) slot='+$slot+' code=(\d+) '))
    $owners=@($maps|ForEach-Object {$_.Groups[1].Value}|Sort-Object -Unique)
    if($owners.Count -lt 2){throw "Expected multiple clients of slot $slot"}
    foreach($owner in $owners){
        if($trace -notmatch "(?m)^USER CALL id=$owner cpl=3\r?$"){throw "No Ring 3 marker for PID $owner"}
    }
}
if($env:OS_FORMAT_CASE -eq 'svg'){
    Invoke-Guest 'formats-svg' {
        Start-FormatsFiles
        Send-Keys 'ret' 'OPEN C:\'
        Send-Keys 'home down down down ret' 'OPEN C:\OS'
        Send-Keys 'end ret' 'OPEN C:\OS\Icons'
        Send-Keys 'home'
        Send-Keys 'p' 'FILES PREVIEW ON'
        Wait-Preview 'SVG' 'svg-preview'
        Send-Keys 'ret' 'PHOTO OPEN C:\OS\Icons\drive.svg'
        Wait-Serial 'PHOTO VIEWER READY'
        if((Read-Serial) -notmatch 'PHOTO SVG RENDER 258x258'){throw 'SVG fit used native pixels instead of re-rendering'}
        Screenshot 'svg-photo'
        Send-Keys 'f2' 'PHOTO SVG RENDER 24x24'
        Send-Keys 'f2' 'PHOTO SVG RENDER 258x258'
        Send-Keys 'right' 'PHOTO OPEN C:\OS\Icons\folder.svg'
        Screenshot 'svg-next'
        Assert-FormatSharing (Read-Serial) 12
        Send-Keys 'esc' 'PHOTO VIEWER CLOSED'
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'esc' 'DESKTOP READY'
    } -ramMiB 64 -temporary
    Record-Result 'PASS SVG preview, default association, Photo open/next and shared Ring 3 decoder'
    return
}
if(!$env:OS_FORMAT_CASE -or $env:OS_FORMAT_CASE -eq 'panel'){
    Invoke-Guest 'formats-panel' {
        Start-FormatsFiles
        Send-Keys 'ret' 'OPEN C:\'
        Send-Keys 'down' 'SELECT Привіт.txt'
        Start-Sleep -Milliseconds 400
        Screenshot '01-before'
        if((Read-Serial) -match 'PREVIEW\.APP|^PREVIEW |LIB MAP pid=\d+ slot=(?:6|7|8|9|10|12) '){throw 'Preview started with the panel disabled'}
        Send-Keys 'p' 'FILES PREVIEW ON'
        Wait-Preview 'UTF-8' '02-ukrainian'
        Send-Keys 'f11' 'FILES GUI MAXIMIZED'
        Start-Sleep -Milliseconds 350
        Screenshot '03-maximized'
        if([regex]::Matches((Read-Serial),'(?m)^PREVIEW window=').Count -ne 1){throw 'Unexpected re-decode on resize'}
        Send-Keys 'backspace down ret' 'OPEN D:\'
        Send-Keys 'end ret' 'OPEN D:\Photos'
        Wait-Preview 'BMP' '04-bmp'
        Send-Keys 'down' 'SELECT Mountain-lake.png'
        Wait-Preview 'PNG' '05-png'
        Send-Keys 'down' 'SELECT Wildflowers.jpg'
        Wait-Preview 'JPEG' '06-jpeg'
        Send-Keys 'home down up end home down up down end'
        Wait-Preview 'JPEG' '07-rapid'
        if((Read-Serial) -match '(?m)^TASK START id=\d+ (?:EDITOR|USER)\.APP|^PHOTO OPEN |^EDIT '){throw 'Selection launched a viewer'}
        Send-Keys 'ret' 'PHOTO OPEN D:\Photos\Wildflowers.jpg'
        Wait-Serial 'PHOTO VIEWER READY'
        Send-FormatChord 'c' 'PHOTO IMAGE COPY PASS'
        Send-FormatChord 'v' 'PHOTO IMAGE PASTE PASS'
        Screenshot '08-photo-clipboard'
        Assert-FormatSharing (Read-Serial) 10
        Assert-FormatSharing (Read-Serial) 8
        Send-Keys 'esc' 'PHOTO VIEWER CLOSED'
        Start-Sleep -Milliseconds 300
        Send-Keys 'backspace backspace home ret' 'OPEN C:\'
        Wait-Preview 'UTF-8' ''
        Send-Keys 'ret' 'EDITOR GUI READY'
        Wait-Serial 'EDIT C:\HELLO.TXT'
        Send-Keys 'left backspace x f2' 'SAVED C:\HELLO.TXT'
        Assert-FormatSharing (Read-Serial) 7
        Send-Keys 'esc' 'WM CLOSE'
        Wait-Preview 'UTF-8' '09-after-save'
        $same=[regex]::Matches((Read-Serial),'(?m)^PREVIEW window=\d+ request=\d+ status=0 format=1 bytes=82 ')
        if($same.Count -lt 2){throw 'No new result after same-length replacement'}
        Send-Keys 'p' 'FILES PREVIEW OFF'
        Start-Sleep -Milliseconds 300
        Screenshot '10-disabled'
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'esc' 'DESKTOP READY'
    } -ramMiB 64 -temporary
    Record-Result 'PASS Files panel, resize, fast selection, no autolaunch, Photo disk and clipboard, Editor save and Ring 3 consumers'
}
if(!$env:OS_FORMAT_CASE -or $env:OS_FORMAT_CASE -eq 'dual'){
    Invoke-Guest 'formats-dual' {
        Start-FormatsFiles
        Send-Keys 'ret down' 'SELECT Привіт.txt'
        Move-To 565 131;Click-Left
        Wait-Serial 'FILES PREVIEW ON'
        Wait-Preview 'UTF-8' '11-first'
        Move-To 40 55;Double-Click-Left;Wait-Serial 'FILES GUI READY';Wait-Serial 'READY'
        Send-Keys 'down ret' 'OPEN D:\'
        Send-Keys 'end ret' 'OPEN D:\Photos'
        Start-Sleep -Milliseconds 350
        Screenshot '12-second-off'
        if([regex]::Matches((Read-Serial),'(?m)^PREVIEW window=').Count -ne 1){throw 'Second window inherited preview'}
        Send-Keys 'p' 'FILES PREVIEW ON'
        Wait-Preview 'BMP' '13-second-on'
        $ids=@([regex]::Matches((Read-Serial),'(?m)^PREVIEW window=(\d+) ')|ForEach-Object {$_.Groups[1].Value}|Sort-Object -Unique)
        if($ids.Count -ne 2){throw 'Missing independent window sessions'}
        Send-Keys 'f11' 'FILES GUI MAXIMIZED'
        Move-To 245 157;Click-Left
        Wait-Preview 'PNG' '14-single-click'
        Send-Keys 'end esc' 'WM CLOSE'
        Start-Sleep -Milliseconds 450
        Screenshot '15-first-again'
        if((Read-Serial) -match 'PHOTO VIEWER READY|EDITOR GUI READY'){throw 'Unexpected child'}
        Send-Keys 'p' 'FILES PREVIEW OFF'
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'esc' 'DESKTOP READY'
    }
    Record-Result 'PASS mouse toggle, two Files sessions, single click, close with preview pending and focus return'
}
if($env:OS_FORMAT_CASE -eq 'drop'){
    Invoke-Guest 'formats-drop' {
        Start-FormatsFiles
        Send-Keys 'down ret' 'OPEN D:\'
        Send-Keys 'end ret' 'OPEN D:\Photos'
        Send-Keys 'p' 'FILES PREVIEW ON'
        Wait-Preview 'BMP' ''
        Move-To 245 184
        Double-Click-Left
        Wait-Serial 'FILES DOUBLE CLICK'
        Wait-Serial 'PHOTO OPEN D:\Photos\Lake.bmp'
        Wait-Serial 'PHOTO VIEWER READY'
        Send-Keys 'f2'
        Start-Sleep -Milliseconds 250
        Screenshot '31-actual'
        Send-Keys 'right'
        Start-Sleep -Milliseconds 250
        Screenshot '32-pan'
        Add-Type -AssemblyName System.Drawing
        $a=[Drawing.Bitmap]::new("$directory\31-actual.png")
        $b=[Drawing.Bitmap]::new("$directory\32-pan.png")
        try {
            $changed=0
            for($y=230;$y -lt 375;$y+=5){
                for($x=210;$x -lt 430;$x+=5){
                    $color=$b.GetPixel($x,$y).ToArgb()
                    if($color -ne $a.GetPixel(($x+32),$y).ToArgb()){throw 'Photo pan mismatch'}
                    if($color -ne $a.GetPixel($x,$y).ToArgb()){++$changed}
                }
            }
            if($changed -lt 500){throw 'No visible pan'}
        } finally {$a.Dispose();$b.Dispose()}
        # Leave a strip of Photo visible to the right of the normal Files window.
        Move-To 235 95
        Drag-Window 96 90 'WM MOVED'
        Move-To 330 185
        Drag-Window 96 0 'WM MOVED'
        Move-To 245 228
        Start-Sleep -Milliseconds 100
        Screenshot '33-arranged'
        Invoke-Qmp 'input-send-event' @{events=@(@{type='btn';data=@{button='left';down=$true}})}
        Wait-Serial 'DRAG ARMED'
        Start-Sleep -Milliseconds 80
        Move-To 765 330
        Wait-Serial 'DRAG START'
        Invoke-Qmp 'input-send-event' @{events=@(@{type='btn';data=@{button='left';down=$false}})}
        Wait-Serial 'DRAG DROP WINDOW'
        Wait-Serial 'PHOTO OPEN D:\Photos\Wildflowers.jpg'
        Wait-Serial 'PHOTO DROP OPEN'
        Start-Sleep -Milliseconds 300
        Screenshot '34-drop'
        # Files obscures this strip when it gets focus at drag start. The drop
        # must restore the frame as well as the pixels of the new document.
        $a=[Drawing.Bitmap]::new("$directory\33-arranged.png")
        $b=[Drawing.Bitmap]::new("$directory\34-drop.png")
        try {
            for($y=176;$y -lt 196;$y+=2){
                for($x=315;$x -lt 490;$x+=3){
                    if($b.GetPixel($x,$y).ToArgb() -ne $a.GetPixel($x,$y).ToArgb()){
                        throw 'Photo title bar was not restored on drop'
                    }
                }
            }
        } finally {$a.Dispose();$b.Dispose()}
        Move-To 766 375
        Click-Left
        Start-Sleep -Milliseconds 150
        Send-Keys 'esc' 'PHOTO VIEWER CLOSED'
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'esc' 'DESKTOP READY'
    } -temporary
    Record-Result 'PASS double click with preview, Photo actual size, 32 pixel pan and JPEG drop from Files'
}
if($env:OS_FORMAT_CASE -eq 'offline'){
    Invoke-Guest 'formats-copy' {
        Send-Keys 'down ret' 'OPEN D:\'
        Send-Keys 'end ret' 'OPEN D:\Photos'
        Send-Keys 'f5' 'CLIPBOARD D:\Photos\Lake.bmp'
        Send-Keys 'backspace backspace home ret' 'OPEN C:\'
        Send-Keys 'f6' 'COPY D:\Photos\Lake.bmp -> C:\Lake.bmp'
    }
    Invoke-Guest 'formats-offline' {
        Start-FormatsFiles
        Send-Keys 'ret end' 'SELECT Lake.bmp'
        Send-Keys 'p' 'FILES PREVIEW ON'
        Wait-Preview 'BMP' '16-no-photo'
        if((Read-Serial) -match 'PHOTO VIEWER READY|EDITOR GUI READY'){throw 'Unexpected child'}
        Send-Keys 'p' 'FILES PREVIEW OFF'
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'esc' 'DESKTOP READY'
    } -single $true
    Record-Result 'PASS C:\Lake.bmp after a cold start without D: or Photo.app'
}
if(!$env:OS_FORMAT_CASE -or $env:OS_FORMAT_CASE -eq 'changes'){
    Invoke-Guest 'formats-changes' {
        Start-FormatsFiles
        Send-Keys 'ret' 'OPEN C:\'
        Send-Keys 'p' 'FILES PREVIEW ON'
        Wait-Preview 'UTF-8' '17-original'
        Send-Keys 'f2' 'RENAME INPUT'
        Send-Keys 'end backspace backspace backspace x y z ret' 'FILEOPS RENAMED'
        Start-Sleep -Milliseconds 550
        Screenshot '18-renamed'
        Send-Keys 'end' 'SELECT HELLO.xyz'
        Wait-Preview 'UTF-8' '18-select-unknown'
        Send-Keys 'ret' 'OPEN WITH C:\HELLO.xyz'
        Wait-Serial 'OPEN WITH READY'
        Screenshot '19-open-with'
        Send-Keys 'ret' 'OPEN WITH ONCE C:\OS\Apps\editor.app'
        Wait-Serial 'EDIT C:\HELLO.xyz'
        Send-Keys 'esc' 'WM CLOSE'
        Start-Sleep -Milliseconds 350
        Send-FormatChord 'z' 'FILEOPS UNDO COMPLETE'
        Start-Sleep -Milliseconds 450
        Send-FormatChord 'y' 'FILEOPS REDO COMPLETE'
        Start-Sleep -Milliseconds 450
        Send-FormatChord 'z' 'FILEOPS UNDO COMPLETE'
        Start-Sleep -Milliseconds 450
        Send-Keys 'home' 'SELECT HELLO.TXT'
        Start-Sleep -Milliseconds 500
        Screenshot '20-undo'
        Send-Keys 'delete' 'DELETE CONFIRM'
        Send-Keys 'y' 'FILEOPS DELETE COMPLETE'
        Start-Sleep -Milliseconds 600
        Screenshot '21-deleted'
        Send-FormatChord 'z' 'FILEOPS UNDO COMPLETE'
        Start-Sleep -Milliseconds 600
        Screenshot '22-restored'
        Send-Keys 'p' 'FILES PREVIEW OFF'
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'esc' 'DESKTOP READY'
    } -temporary
    Record-Result 'PASS rename, Open With once, undo, redo, delete, restore'
}
if(!$env:OS_FORMAT_CASE -or $env:OS_FORMAT_CASE -eq 'access'){
    Invoke-Guest 'formats-policy' {
        Send-Keys 'esc' 'DESKTOP READY'
        Send-Keys 'f4' 'TOOLS READY'
        Send-Keys 'end up ret' 'SYSCALL TEXT READY'
        Send-Keys 'f4' 'PREVIEW ACCESS DENIED PASS'
        Wait-Serial 'IPC CHECK PASS' 15
        if((Read-Serial) -match 'PREVIEW\.APP|LIB MAP pid=\d+ slot=(?:6|7|8|9|10|12) '){throw 'Unauthorized client loaded preview'}
        Send-Keys 'esc' 'DESKTOP READY'
    }
    Record-Result 'PASS unauthorized connection, endpoint registration, send, reply and call rejected'
}
if(!$env:OS_FORMAT_CASE -or $env:OS_FORMAT_CASE -eq 'release'){
    $leaf='fresh-'+[Guid]::NewGuid().ToString('N').Substring(0,12)
    New-SystemPair $build $run $leaf
    $original=$directory
    $directory=Join-Path $run $leaf
    Push-Location -LiteralPath $directory
    try {
        Invoke-Guest 'formats-release' {
            Send-Keys 'esc' 'DESKTOP READY'
            Send-Keys 'f9' 'SHELL 1600x900x32 TASKBAR'
            Send-Keys 'home ret' 'FILES GUI READY'
            Wait-Serial 'READY'
            Send-Keys 'down ret' 'OPEN D:\'
            Send-Keys 'end ret' 'OPEN D:\Photos'
            Send-Keys 'p' 'FILES PREVIEW ON'
            Wait-Preview 'BMP' '23-release'
            Send-Keys 'down'
            Wait-Preview 'PNG' '24-release-png'
            Send-Keys 'end'
            Wait-Preview 'JPEG' '25-release-jpeg'
            Send-Keys 'esc' 'SHELL 1600x900x32 TASKBAR'
            Send-Keys 'esc' 'DESKTOP READY'
        } -ramMiB 64
    } finally {Pop-Location;$directory=$original}
    Record-Result 'PASS release defaults, three images on the standard interactive disk profile'
}
if(!$env:OS_FORMAT_CASE -or $env:OS_FORMAT_CASE -eq 'metadata'){
    Invoke-Guest 'formats-metadata' {
        Start-FormatsFiles
        Send-Keys 'ret' 'OPEN C:\'
        Send-Keys 'end ret' 'OPEN C:\Desktop'
        Send-Keys 'p' 'FILES PREVIEW ON'
        Start-Sleep -Milliseconds 500
        Screenshot '26-shortcut'
        Send-Keys 'backspace home down down down ret' 'OPEN C:\OS'
        Wait-Preview 'Unknown format' '27-unknown'
        Send-Keys 'home down down ret' 'OPEN C:\OS\Drivers'
        Start-Sleep -Milliseconds 400
        Screenshot '28-driver'
        if(Test-Path -LiteralPath "$guest\icons"){Send-Keys 'backspace end up up ret' 'OPEN C:\OS\Libs'}else{Send-Keys 'backspace end up ret' 'OPEN C:\OS\Libs'}
        if(Select-String -LiteralPath "$guest\version.txt" -SimpleMatch 'File types folder: LIBS\FileTypes' -Quiet){
            Send-Keys 'home down' 'SELECT conio.lib'
            Start-Sleep -Milliseconds 400
            Screenshot '29-library'
            Send-Keys 'home ret' 'OPEN C:\OS\Libs\FileTypes'
            if(Test-Path -LiteralPath "$guest\FMTSVG.LIB"){Send-Keys 'end' 'SELECT fmtsvg.lib'}else{Send-Keys 'end' 'SELECT fmtjpeg.lib'}
            Send-Keys 'home' 'SELECT format.lib'
            Start-Sleep -Milliseconds 350
            Screenshot '35-filetypes'
        }else{
            Start-Sleep -Milliseconds 400
            Screenshot '29-library'
        }
        if([regex]::Matches((Read-Serial),'(?m)^PREVIEW window=').Count -ne 1 -or
            (Read-Serial) -match '(?m)^TASK START id=\d+ (?:EDITOR|USER)\.APP|^EDIT '){throw 'Unexpected shortcut or code preview'}
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'esc' 'DESKTOP READY'
    } -temporary
    Record-Result 'PASS shortcut, driver, library metadata only, FileTypes directory and unknown binary'
}
if(!$env:OS_FORMAT_CASE -or $env:OS_FORMAT_CASE -eq 'photo'){
    Invoke-Guest 'formats-photo' {
        Start-FormatsFiles
        Send-Keys 'down ret' 'OPEN D:\'
        Send-Keys 'home ret' 'OPEN D:\Apps'
        Send-Keys 'ret' 'PHOTO OPEN D:\Photos\Lake.bmp'
        Wait-Serial 'PHOTO VIEWER READY'
        Send-Keys 'f3' 'PHOTO FILE DIALOG'
        Wait-Serial 'FILE DIALOG WINDOW READY'
        Send-Keys 'down down ret' 'PHOTO OPEN D:\Photos\Mountain-lake.png'
        Send-Keys 'right' 'PHOTO OPEN D:\Photos\Wildflowers.jpg'
        Send-Keys 'f11' 'PHOTO RESIZED'
        Start-Sleep -Milliseconds 250
        Screenshot '30-full-photo'
        Send-Keys 'esc' 'PHOTO VIEWER CLOSED'
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'esc' 'DESKTOP READY'
        if((Read-Serial) -match 'PREVIEW\.APP|PHOTO DECODE REJECTED'){throw 'Unexpected decoding or service launch'}
    } -temporary
    Record-Result 'PASS Photo full images, open dialog, next image, resize with Files preview disabled'
}
