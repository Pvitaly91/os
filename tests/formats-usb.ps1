# Dot-sourced by formats-qemu.ps1 in an isolated system-photo-test fixture.
# The current guest conservatively reserves overlapping BARs for the QEMU
# AHCI + xHCI pair. Exercise the same USB storage API through EHCI on AHCI.
$usbModel=if($Ahci){'EHCI'}else{'XHCI'}
[IO.File]::Copy("$directory\D.img","$directory\USB-$usbModel.img",$false)
function Assert-UsbPreview([string]$name,[bool]$photo) {
    Start-Sleep -Milliseconds 260
    Screenshot $name
    Add-Type -AssemblyName System.Drawing
    $bitmap=[Drawing.Bitmap]::new("$directory\$name.png")
    try {
        # Interior of the pane's image area in the initial 800x600 layout,
        # below drive information. Check visible output as well as COM1.
        $colors=@{}
        for($y=300;$y -lt 358;$y+=3) {
            for($x=525;$x -lt 590;$x+=3) {
                $colors[$bitmap.GetPixel($x,$y).ToArgb()]=$true
            }
        }
        if(($photo -and $colors.Count -lt 64) -or (!$photo -and $colors.Count -gt 4)){
            throw "Unexpected pane after $name, found $($colors.Count) colors"
        }
        Record-Result "$name / $($colors.Count) colors in preview area"
    } finally { $bitmap.Dispose() }
}
Invoke-Guest 'formats-usb' {
    $script:offset=0
    Wait-Serial 'USB STORAGE MOUNT E' 45 -Prefix
    Send-Keys 'esc' 'DESKTOP READY'
    Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'ret' 'FILES GUI READY'
    Wait-Serial 'DRIVE E: exFAT'
    Wait-Serial 'READY'
    Send-Keys 'end ret' 'OPEN E:\'
    Send-Keys 'end ret' 'OPEN E:\Photos'
    Send-Keys 'p' 'FILES PREVIEW ON'
    Wait-Serial 'FILES PREVIEW BMP' 25
    Assert-UsbPreview 'usb-bmp' $true
    Move-To 737 380
    Drag-Window -120 0 'FILES GUI RESIZED'
    Assert-UsbPreview 'usb-narrow' $false
    Drag-Window 120 0 'FILES GUI RESIZED'
    Assert-UsbPreview 'usb-restored' $true
    if([regex]::Matches((Read-Serial),'(?m)^PREVIEW window=').Count -ne 1){
        throw 'Redecoded an unchanged BMP during resize'
    }
    Record-Result 'PASS mouse resize 680 -> 560 -> 680, pane collapsed and restored with one decode'

    $script:offset=(Read-Serial).Length
    Invoke-Qmp 'device_del' @{id='usb-storage'}
    Wait-Serial 'USB STORAGE DETACH E' 30
    Wait-Serial 'OPEN Drives' 15
    Wait-Serial 'DRIVE D: exFAT'
    Assert-UsbPreview 'usb-detached' $false

    $script:offset=(Read-Serial).Length
    Invoke-Qmp 'device_add' @{driver='usb-storage';id='usb-storage2';drive='usb-disk';bus='storagehost.0';port='1'}
    Wait-Serial 'USB STORAGE MOUNT E' 45 -Prefix
    Wait-Serial 'DRIVE E: exFAT' 15
    Send-Keys 'end ret' 'OPEN E:\'
    Send-Keys 'end ret' 'OPEN E:\Photos'
    Wait-Serial 'FILES PREVIEW BMP' 25
    Send-Keys 'end' 'SELECT Wildflowers.jpg'
    Wait-Serial 'FILES PREVIEW JPEG' 25
    Assert-UsbPreview 'usb-remounted-jpeg' $true
    Invoke-Qmp 'send-key' @{keys=@(@{type='qcode';data='ctrl'},@{type='qcode';data='a'});'hold-time'=60}
    Wait-Serial 'FILES SELECTED 3'
    Start-Sleep -Milliseconds 250
    Screenshot 'usb-selection'
    Send-Keys 'backspace' 'OPEN E:\'
    Send-Keys 'home ret' 'OPEN E:\Apps'
    Start-Sleep -Milliseconds 400
    Screenshot 'usb-program'
    $trace=Read-Serial
    if([regex]::Matches($trace,'(?m)^FILES PREVIEW BMP\r?$').Count -ne 2 -or
       [regex]::Matches($trace,'(?m)^PREVIEW window=').Count -ne 3 -or
       $trace -match '(?m)^TASK START id=\d+ (?:EDITOR|USER)\.APP|^PHOTO OPEN |^EDIT '){
        throw 'Expected a fresh BMP after remount without viewer launch'
    }
    Record-Result 'PASS group, folders and application selection did not start another preview'
    Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'esc' 'DESKTOP READY'
} -storageProfile $usbModel -temporary
Record-Result "PASS $usbModel preview of exFAT USB BMP, visible clear on detach, new BMP and JPEG after remount"
