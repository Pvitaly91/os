# Use the two acceptance ...\disks directories from OS_UIFX_CASE=baseline and normal.
param([Parameter(Mandatory)][string]$Baseline,[Parameter(Mandatory)][string]$Current)
$ErrorActionPreference='Stop'
Add-Type -AssemblyName System.Drawing
function Show-Samples($kind,$samples) {
    $s=@($samples | Sort-Object)
    if(!$s.Count){return}
    "$kind n=$($s.Count) p50=$($s[[Math]::Ceiling(.50*$s.Count)-1]) p95=$($s[[Math]::Ceiling(.95*$s.Count)-1]) max=$($s[-1]) us"
}
foreach($label in 'original','basic','enhanced'){
    $base=if($label -eq 'original'){$Baseline}else{$Current}
    $log=if($label -eq 'original'){'uifx-original'}else{"fx-bench-$label"}
    $trace=Get-Content -Raw -LiteralPath "$base\$log.log"
    $submits=$partials=$pixels=0
    foreach($m in [regex]::Matches($trace,'(?m)^SURFACE EXIT pid=\d+ alloc=\d+ submit=(\d+) partial=(\d+) pixels=(\d+)')){
        $submits+=[int]$m.Groups[1].Value
        $partials+=[int]$m.Groups[2].Value
        $pixels+=[long]$m.Groups[3].Value
    }
    if(!$submits -or $trace -notmatch 'MEM EXIT blocks=0 freeKiB=(\d+) peakKiB=(\d+)'){throw "Incomplete $log"}
    "$label submit=$submits partial=$partials pixels=$pixels freeKiB=$($Matches[1]) peakKiB=$($Matches[2])"
    Import-Csv -LiteralPath "$base\$label-latency.csv" | Group-Object operation | ForEach-Object {
        Show-Samples "host $($_.Name)" ($_.Group | ForEach-Object {[int]$_.elapsedUs})
    }
    foreach($op in 'move','resize','paint','partial'){
        Show-Samples "guest $op" ([regex]::Matches($trace,"UI METRIC pid=\d+ $op us=(\d+)")|ForEach-Object {[int]$_.Groups[1].Value})
    }
}
foreach($view in 'drives','dusk','aurora'){
    $a=[Drawing.Bitmap]::new("$Baseline\original-$view.png")
    $b=[Drawing.Bitmap]::new("$Current\basic-$view.png")
    try {
        $diff=0
        for($y=87;$y -lt 467;++$y){for($x=70;$x -lt 730;++$x){
            if($a.GetPixel($x,$y).ToArgb() -ne $b.GetPixel($x,$y).ToArgb()){++$diff}
        }}
        "original vs basic $view region 70,87 660x380 different=$diff"
        if($diff){throw "Basic visual regression in $view"}
    } finally {$a.Dispose();$b.Dispose()}
    if($view -eq 'drives'){continue}
    $c=[Drawing.Bitmap]::new("$Current\enhanced-$view.png")
    try {
        # Six Cyrillic cells of the selected name, excluding its icon and extension.
        $colors=@{}
        foreach($i in 0..5){
            $ink=0
            foreach($x in (233+9*$i)..(241+9*$i)){foreach($y in 199..212){
                $p=$c.GetPixel($x,$y)
                $colors[$p.ToArgb()]=$true
                if($p.R -lt 115 -and $p.G -lt 135 -and $p.B -lt 150){++$ink}
            }}
            if($ink -lt 3){throw "Missing text in $view cell $i"}
        }
        "$view Cyrillic cells colors=$($colors.Count)"
        if($colors.Count -lt 12){throw 'No intermediate coverage'}
    } finally {$c.Dispose()}
}
