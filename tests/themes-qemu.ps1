# Loaded by qemu.ps1. Use one private production-profile pair across cold boots.
# Both seeds start in text. The production graphics mode is 1600x900.
Add-Type -AssemblyName System.Drawing
function Open-ThemeSettings {
    Send-Keys 'f8' 'SETTINGS GUI READY'
    Wait-Serial 'SETTINGS PROVIDER GUI READY'
    foreach($i in 1..4){Send-Keys 'tab' 'SETTINGS PROVIDER GUI READY'}
}
function Assert-ThemeBoot([string]$expected) {
    $trace=Read-Serial
    if($trace -notmatch "(?m)^THEME BOOT $expected\r?$" -or
       $trace -notmatch '(?m)^SETTINGS CONFIG LOAD other\.cfg\r?$' -or
       $trace -match '(?m)^SETTINGS CONFIG DEFAULT other\.cfg\r?$'){
        throw "Expected the saved $expected theme from other.cfg"
    }
}
function Assert-ThemeWrites([string]$logName,[int]$expected,[int]$startup) {
    $trace=Get-Content -LiteralPath "$directory\$logName.log" -Raw
    if([regex]::Matches($trace,'(?m)^SETTINGS CONFIG WRITE other\.cfg\r?$').Count -ne $expected -or
       [regex]::Matches($trace,'(?m)^SETTINGS SAVE OK\r?$').Count -ne $expected){
        throw "Expected $expected successful settings writes in $logName"
    }
    $saved=@(& "$root\tools\verify-system.ps1" -Directory $directory -Guest $guest)
    if($saved -cnotcontains "PROVIDER CONFIG OTHER.CFG Version=1 Accent=0 StartGraphics=0 StartupTheme=$startup EnhancedUI=0"){
        throw "Unexpected other.cfg on the FAT32 volume after $logName"
    }
}
function Compare-ThemeScreens([string]$before,[string]$after,[switch]$Settings,[switch]$Files,[switch]$Changed) {
    # Sample the upper part of the Settings window, above both selectors,
    # or the desktop without its icons and live clock. Ignore cursor-sized noise.
    $left,$top,$right,$bottom=if($Settings){450,182,1150,390}elseif($Files){840,90,1520,515}else{120,20,1550,850}
    $a=[Drawing.Bitmap]::new("$directory\$before.png")
    try {
        $b=[Drawing.Bitmap]::new("$directory\$after.png")
        try {
            $different=0;$total=0
            for($y=$top;$y -lt $bottom;$y+=9){
                for($x=$left;$x -lt $right;$x+=11){
                    ++$total
                    if($a.GetPixel($x,$y).ToArgb() -ne $b.GetPixel($x,$y).ToArgb()){++$different}
                }
            }
            if(($Changed -and $different*10 -lt $total) -or (!$Changed -and $different*100 -gt $total)){
                throw "Unexpected theme change $before -> $after (different samples $different/$total)"
            }
        } finally {$b.Dispose()}
    } finally {$a.Dispose()}
}
function Save-ThemeScreen([string]$shot,[switch]$Aurora) {
    # The guest reports the choice before the draw and present calls.
    Start-Sleep -Milliseconds 450
    Check-Desktop $shot 1600 900
    # The taskbar is a separate Ring 3 service. Check unused space on its
    # strip independently so a rejected theme query cannot pass unnoticed.
    $b=[Drawing.Bitmap]::new("$directory\$shot.png")
    try {
        $rgb=$b.GetPixel(1100,$b.Height-29).ToArgb() -band 0xffffff
        if($aurora -and $rgb -ne 0x203047){throw "Expected Aurora taskbar in $shot, got $rgb"}
        if(!$aurora -and $rgb -notin 0x1f4054,0x1b3849){throw "Expected Dusk taskbar in $shot, got $rgb"}
    } finally {$b.Dispose()}
}

$pair='fresh-'+[Guid]::NewGuid().ToString('N').Substring(0,12)
New-SystemPair $build $run $pair
$directory=Join-Path $run $pair
Push-Location -LiteralPath $directory
try {
    Record-Result "Theme screenshots and serial logs: $directory"
    Invoke-Guest 'theme-select' {
        Assert-ThemeBoot 'DUSK'
        Send-Keys 'f9' 'SHELL 1600x900x32 TASKBAR'
        Save-ThemeScreen '01-dusk-desktop'
        Open-ThemeSettings
        Save-ThemeScreen '02-dusk-other'
        Send-Keys '6' 'THEME NOW AURORA'
        Save-ThemeScreen '03-aurora-other' -Aurora
        Compare-ThemeScreens '02-dusk-other' '03-aurora-other' -Settings -Changed
        if((Read-Serial) -match 'SETTINGS CONFIG WRITE'){throw 'A session-only change reached the disk'}
        # The default 760x520 Settings window starts at (420,174).
        Move-To 1030 458
        Click-Left
        Wait-Serial 'THEME STARTUP AURORA'
        Save-ThemeScreen '04-both-aurora' -Aurora
        Send-Keys 'esc' 'SHELL 1600x900x32 TASKBAR'
        Save-ThemeScreen '05-aurora-desktop' -Aurora
        Compare-ThemeScreens '01-dusk-desktop' '05-aurora-desktop' -Changed
        Send-Keys 'home ret' 'FILES GUI READY'
        Wait-Serial 'READY'
        Save-ThemeScreen '06-aurora-files' -Aurora
        Send-Keys 'esc' 'SHELL 1600x900x32 TASKBAR'
        Move-To 24 885
        Click-Left
        Wait-Serial 'APP MENU READY'
        Save-ThemeScreen '07-aurora-launcher' -Aurora
        Send-Keys 'esc' 'SHELL 1600x900x32 TASKBAR'
        Open-ThemeSettings
        Send-Keys '6' 'THEME NOW DUSK'
        Save-ThemeScreen '08-dusk-now-aurora-startup'
        Compare-ThemeScreens '02-dusk-other' '08-dusk-now-aurora-startup' -Settings
        Send-Keys 'esc' 'SHELL 1600x900x32 TASKBAR'
    } -ramMiB 64
    Assert-ThemeWrites 'theme-select' 1 1

    Invoke-Guest 'theme-reboot' {
        Assert-ThemeBoot 'AURORA'
        Send-Keys 'f9' 'SHELL 1600x900x32 TASKBAR'
        Save-ThemeScreen '09-aurora-boot' -Aurora
        Compare-ThemeScreens '05-aurora-desktop' '09-aurora-boot'
        Open-ThemeSettings
        Send-Keys '7' 'THEME STARTUP DUSK'
        Save-ThemeScreen '10-aurora-now-dusk-startup' -Aurora
        Compare-ThemeScreens '03-aurora-other' '10-aurora-now-dusk-startup' -Settings
        Send-Keys 'esc' 'SHELL 1600x900x32 TASKBAR'
        Save-ThemeScreen '11-still-aurora' -Aurora
        Compare-ThemeScreens '09-aurora-boot' '11-still-aurora'
    } -ramMiB 64
    Assert-ThemeWrites 'theme-reboot' 1 0

    Invoke-Guest 'theme-restored' {
        Assert-ThemeBoot 'DUSK'
        Send-Keys 'f9' 'SHELL 1600x900x32 TASKBAR'
        Save-ThemeScreen '12-restored-dusk'
        Compare-ThemeScreens '01-dusk-desktop' '12-restored-dusk'
        # Keep Files visible beside the hosted Settings window during a live switch.
        Send-Keys 'home ret' 'FILES GUI READY'
        Wait-Serial 'READY'
        Move-To 560 186
        Drag-Window 100 -32 'FILES GUI MOVED'
        Drag-Window 100 -32 'FILES GUI MOVED'
        Drag-Window 100 -32 'FILES GUI MOVED'
        Drag-Window 90 -26 'FILES GUI MOVED'
        Open-ThemeSettings
        Save-ThemeScreen '13-dusk-pair'
        Send-Keys '6' 'THEME NOW AURORA'
        Save-ThemeScreen '14-aurora-pair' -Aurora
        Compare-ThemeScreens '13-dusk-pair' '14-aurora-pair' -Files -Changed
        Send-Keys 'f1' 'TASK LIST READY'
        Send-Keys 'tab' 'ASSOCIATIONS READY'
        Send-Keys 'tab' 'DEVICES READY'
        Save-ThemeScreen '15-aurora-devices' -Aurora
        Move-To 24 885
        Click-Left
        Wait-Serial 'APP MENU READY'
        Save-ThemeScreen '16-aurora-desktop-apps' -Aurora
        Send-Keys 'esc' 'WM CLOSE'
        Send-Keys 'esc' 'WM CLOSE'
        Send-Keys 'esc' 'SHELL 1600x900x32 TASKBAR'
    } -ramMiB 64
    Assert-ThemeWrites 'theme-restored' 0 0
    Record-Result 'PASS live theme change, mouse and keyboard selection, independent startup theme, restored across three cold boots'
} finally {Pop-Location}
