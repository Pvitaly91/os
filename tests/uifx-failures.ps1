# Dot-sourced by uifx-qemu.ps1 after the normal, verified test seed is ready.
# The seed remains untouched. mkimages creates one exclusive C.img per fault.
Add-Type -AssemblyName System.Drawing
function Test-UiFault([string]$fault,[string]$reason) {
    $leaf="uifx-$fault"
    Push-Location -LiteralPath "$run\seed"
    try {
        & $maker uifx-failure $leaf $fault
        if($LASTEXITCODE){throw "Cannot create $leaf FAT32 fixture"}
        $directory=Join-Path "$run\seed" $leaf
        Set-Location -LiteralPath $directory
        $before=(Get-FileHash -LiteralPath C.img -Algorithm SHA256).Hash
        Record-Result "$leaf C.img before boot $before"
        Invoke-Guest $leaf {
            $trace=Read-Serial
            if($trace -match '(?m)^UIFX FALLBACK|^LIB MAP pid=\d+ slot=11 '){
                throw "Attempted UIFX in text mode on $leaf"
            }
            if($fault -eq 'readonly'){
                if($trace -notmatch '(?m)^UI BOOT BASIC\r?$'){throw 'Expected legacy Basic configuration'}
                Send-Keys 'f8' 'SETTINGS READY'
                Send-Keys 'home down down down down ret' 'SETTINGS PROVIDER TEXT READY'
                Send-Keys '8' 'UI PROFILE SAVE FAILED'
                Start-Sleep -Milliseconds 200
                Screenshot 'other-save-failed'
                Send-Keys 'esc'
                Wait-Serial 'TASK RESUME id=' -Prefix
                Send-Keys 'esc' 'READY'
            } elseif($trace -notmatch '(?m)^UI BOOT ENHANCED\r?$'){
                throw "Expected Enhanced configuration on $leaf"
            }
            Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
            Send-Keys 'home ret' 'FILES GUI READY'
            Wait-Serial 'READY'
            Start-Sleep -Milliseconds 250
            Check-Desktop 'basic-files' 800 600
            Send-Keys 'ret' 'OPEN C:\'
            Send-Keys 'ret' 'EDITOR GUI READY'
            Send-Keys 'esc' 'WM CLOSE'
            Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
        } -single $true -ramMiB 64
        $trace=Get-Content -LiteralPath "$leaf.log" -Raw
        if($trace -match '(?m)^LIB MAP pid=\d+ slot=11 |^UIFX FILES '){
            throw "Unexpected Enhanced rendering on $leaf"
        }
        $failures=[regex]::Matches($trace,'(?m)^UIFX FALLBACK BASIC ([^\r\n]+)\r?$')
        if($fault -eq 'readonly'){
            if($failures.Count -ne 0 -or $trace -match '(?m)^SETTINGS SAVE OK|^UI NEXT ' -or
               $trace -notmatch '(?m)^SETTINGS SAVE Access denied' -or
               (Get-FileHash -LiteralPath C.img -Algorithm SHA256).Hash -cne $before){
                throw 'Read-only Other preferences were saved, reported saved, or modified the disk'
            }
        } else {
            if($failures.Count -ne 1 -or $failures[0].Groups[1].Value -cne $reason){
                throw "Expected one $reason fallback on $leaf"
            }
            # Compare toolbar, path, disk glyphs and rows against Basic in
            # the same mode, excluding the live clock and the mouse cursor.
            $a=[Drawing.Bitmap]::new("$run\seed\uifx-readonly\basic-files.png")
            try {
                $b=[Drawing.Bitmap]::new("$directory\basic-files.png")
                try {
                    for($y=85;$y -lt 265;$y+=2){
                        for($x=45;$x -lt 745;$x+=2){
                            if($a.GetPixel($x,$y).ToArgb() -ne $b.GetPixel($x,$y).ToArgb()){
                                throw "Basic fallback differs from control on $leaf at $x,$y"
                            }
                        }
                    }
                } finally {$b.Dispose()}
            } finally {$a.Dispose()}
        }
        Record-Result "PASS $leaf / Basic Files and Editor, zero UIFX mappings"
    } finally {Pop-Location}
}
Test-UiFault 'readonly' ''
Test-UiFault 'missing' 'missing'
Test-UiFault 'checksum' 'image'
Test-UiFault 'abi' 'ABI'
Record-Result "PASS settings write denial and three UIFX library failures. Evidence in $run\seed\uifx-*"
