# Invoked only from the isolated -Test images in the formats acceptance group.
function Start-PreviewFiles {
    Send-Keys 'esc' 'DESKTOP READY'
    Send-Keys 'f9' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'ret' 'FILES GUI READY'
    Wait-Serial 'READY'
    Send-Keys 'f11' 'FILES GUI MAXIMIZED'
    if((Read-Serial) -match '(?m)^TASK START id=\d+ PREVIEW\.APP|^PREVIEW SERVICE READY'){
        throw 'Preview started while disabled'
    }
}
function Stop-PreviewFiles {
    Send-Keys 'p' 'FILES PREVIEW OFF'
    Send-Keys 'backspace' 'OPEN Drives'
    Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
    Send-Keys 'esc' 'DESKTOP READY'
    if((Read-Serial) -match 'PHOTO VIEWER READY|EDITOR GUI READY|PANIC'){
        throw 'Selection launched a document viewer or crashed'
    }
}
function Test-PreviewFailure {
    # Replace PREVIEW.APP only on the disposable single-drive fixture.
    $kind='preview-fault'
    Push-Location -LiteralPath "$run\seed"
    try {
        $fixture=Join-Path $build 'test-services\PREVIEW.APP'
        & $maker service-failure $kind $fixture
        if($LASTEXITCODE){throw 'Could not prepare Preview fault fixture'}
        $directory="$run\seed\$kind"
        Set-Location -LiteralPath $directory
        & "$root\tools\verify-system.ps1" -Directory $directory -Guest $guest -ServiceFixture $fixture | ForEach-Object {Record-Result $_}
        Invoke-Guest $kind {
            Start-PreviewFiles
            Send-Keys 'ret' 'OPEN C:\'
            Send-Keys 'p' 'FILES PREVIEW ON'
            Wait-Serial 'FIXTURE PREVIEW FAULT' 15
            Wait-Serial 'FILES PREVIEW Service unavailable' 15
            Screenshot 'preview-fault-recovered'
            Stop-PreviewFiles
        } -single $true
        & "$root\tools\verify-system.ps1" -Directory $directory -Guest $guest -ServiceFixture $fixture | ForEach-Object {Record-Result $_}
        Record-Result 'PASS Preview fault isolated to one Ring 3 worker. Files navigated back and shut down, no leaked grants or mappings.'
    } finally { Pop-Location }
}
function Test-PreviewLowMemory {
    Invoke-Guest 'preview-low' {
        Start-PreviewFiles
        Send-Keys 'down ret' 'OPEN D:\'
        Send-Keys 'end ret' 'OPEN D:\Photos'
        Send-Keys 'home down' 'SELECT Mountain-lake.png'
        Send-Keys 'p' 'FILES PREVIEW ON'
        Wait-Serial 'FILES PREVIEW Not enough memory' 20
        Screenshot 'preview-low-memory'
        Send-Keys 'p' 'FILES PREVIEW OFF'
        Send-Keys 'backspace backspace home ret' 'OPEN C:\'
        Send-Keys 'p' 'FILES PREVIEW ON'
        Wait-Serial 'FILES PREVIEW UTF-8' 15
        Screenshot 'preview-low-text-recovery'
        $trace=Read-Serial
        $failure=[regex]::Match($trace,'(?m)^PREVIEW window=(\d+) request=\d+ status=5 format=3 bytes=0 peakBytes=(\d+) ')
        if(!$failure.Success -or [int]$failure.Groups[2].Value -gt 4MB -or
           $trace -notmatch ('(?m)^PREVIEW window='+$failure.Groups[1].Value+' request=\d+ status=0 format=1 bytes=82 ')){
            throw 'Expected a bounded PNG allocation failure followed by valid text in the same window'
        }
        Stop-PreviewFiles
    } -ramMiB 6
    Record-Result 'PASS low RAM, bounded failure on PNG and subsequent text preview in the same Files window.'
}
function Test-PreviewLifetime {
    Invoke-Guest 'preview-lifetime' {
        Start-PreviewFiles
        Send-Keys 'down ret' 'OPEN D:\'
        Send-Keys 'end ret' 'OPEN D:\Photos'
        Send-Keys 'p' 'FILES PREVIEW ON'
        Wait-Serial 'FILES PREVIEW BMP' 15
        Send-Keys 'down' 'FILES PREVIEW PNG'
        for($i=0;$i -lt 3;++$i){
            Send-Keys 'up' 'FILES PREVIEW BMP'
            Send-Keys 'down' 'FILES PREVIEW PNG'
        }
        $samples=[regex]::Matches((Read-Serial),'(?m)^PREVIEW window=(\d+) request=\d+ status=0 format=[23] bytes=307200 peakBytes=(\d+) freeBeforeKiB=(\d+) freeAfterKiB=(\d+)\r?$')
        if($samples.Count -ne 8){throw 'Missing complete Preview samples'}
        $free=[int]$samples[1].Groups[4].Value
        foreach($sample in $samples[2..7]){
            if([int]$sample.Groups[2].Value -gt 4MB -or [int]$sample.Groups[3].Value -ne $free -or
                [int]$sample.Groups[4].Value -ne $free){
                throw 'Unexpected Preview budget or retained memory after warmup'
            }
        }
        Record-Result "PASS six warm BMP and PNG decodes retained zero additional pages. Free memory with the service and result live was $free KiB."
        Wait-Serial 'PREVIEW SERVICE EXIT' 18
        Wait-Serial 'LIB FREE slot=9'
        Send-Keys 'f11' 'FILES GUI RESTORED'
        Start-Sleep -Milliseconds 300
        Screenshot 'preview-after-idle-unload'
        if([regex]::Matches((Read-Serial),'(?m)^PREVIEW SERVICE READY\r?$').Count -ne 1){
            throw 'Resize reloaded the idle worker'
        }
        Send-Keys 'down' 'FILES PREVIEW JPEG'
        $starts=[regex]::Matches((Read-Serial),'(?m)^TASK START id=(\d+) PREVIEW\.APP\r?$')
        if($starts.Count -ne 2 -or $starts[0].Groups[1].Value -eq $starts[1].Groups[1].Value){
            throw 'No fresh service session after idle exit'
        }
        $worker=$starts[1].Groups[1].Value
        # Wait until the fresh service has opened the selected PNG handler.
        # Issue close without waiting for a completed image or a UI repaint.
        Send-Keys 'up'
        Wait-Serial "LIB MAP pid=$worker slot=9 " 12 -Prefix
        Send-Keys 'esc' 'SHELL 800x600x32 TASKBAR'
        Send-Keys 'esc' 'DESKTOP READY'
        if((Read-Serial) -match 'PHOTO VIEWER READY|EDITOR GUI READY|PANIC'){
            throw 'Unexpected viewer or crash during idle restart'
        }
    }
    Record-Result 'PASS Preview idle unload, retained image, on-demand restart and close after worker started PNG processing.'
}
if($env:OS_FORMAT_CASE -eq 'fault'){ Test-PreviewFailure; Test-PreviewLifetime }
elseif($env:OS_FORMAT_CASE -eq 'low'){ Test-PreviewLowMemory }
else { throw 'Expected fault or low Preview scenario' }
