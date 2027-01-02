# Run through vm.ps1 -Test with OS_UIFX_CASE=icons and -UiMetrics build.
# Each case is a separately copied FAT32 fixture; the installed image is untouched.
$directory="$run\seed"
foreach($kind in 'default','custom','invalid','missing'){
    $leaf="icon-$kind"
    Push-Location -LiteralPath "$run\seed"
    try {
        & $maker uifx-failure $leaf $leaf
        if($LASTEXITCODE){throw "Cannot create $leaf"}
        $directory=Join-Path "$run\seed" $leaf
        Set-Location -LiteralPath $directory
        Invoke-Guest $leaf {
            Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
            Open-UiFiles
            Start-Sleep -Milliseconds 300
            Screenshot 'drives'
            Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
        } -single $true -ramMiB 64
        $trace=[IO.File]::ReadAllText("$directory\$leaf.log")
        if($trace -notmatch 'UI BOOT ENHANCED' -or $trace -notmatch 'UI ICON disk SVG' -or $trace -match 'UIFX FALLBACK'){throw "SVG runtime unavailable: $kind"}
        Record-Result "PASS $leaf runtime SVG without profile fallback"
    } finally {Pop-Location}
}
$directory="$run\seed"
# Drive list region excludes clock/cursor. Valid disk SVG must visibly override
# the compiled fallback; malformed and missing SVG must reproduce default.
Compare-UiRegion 'icon-default\drives' 'icon-custom\drives' 190 140 550 125 20
Compare-UiRegion 'icon-default\drives' 'icon-invalid\drives' 190 140 550 125 0
Compare-UiRegion 'icon-default\drives' 'icon-missing\drives' 190 140 550 125 0
Record-Result 'PASS disk icon override, malformed and missing resource fallback'
