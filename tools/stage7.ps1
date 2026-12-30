# Isolated Stage 7 acceptance runner. Requires already-built candidate/baseline.
# Run under Windows PowerShell or PowerShell 7. Each test uses an independent
# PowerShell 7 child with telemetry disabled before startup.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$SystemBuild,
    [Parameter(Mandatory)][string]$TestRoot,
    [string]$BaselineBuild,
    [string[]]$Only,
    [switch]$KeepImages
)
$ErrorActionPreference='Stop'
$root=Split-Path -Parent $PSScriptRoot
$candidate=(Resolve-Path -LiteralPath $SystemBuild).Path
if(!$BaselineBuild){$BaselineBuild=Join-Path $root 'build\stabilization-baseline-022552b63275\system-022552b63275'}
$baseline=(Resolve-Path -LiteralPath $BaselineBuild).Path
if(Test-Path -LiteralPath $TestRoot){throw 'Select a new test root; existing evidence must not be overwritten'}
$testRoot=(New-Item -ItemType Directory -Path $TestRoot).FullName
$pwsh=(Get-Command pwsh -CommandType Application | Select-Object -First 1).Source
$runner=Join-Path $PSScriptRoot 'stabilization.ps1'
$vmRunner=Join-Path $PSScriptRoot 'vm.ps1'
$featureKeys=@('OS_QEMU_STABILIZATION','OS_QEMU_STABILIZATION_CASE','OS_QEMU_STOCK_GROUP',
    'OS_QEMU_ASSOC_ICONS','OS_QEMU_ASSOC','OS_QEMU_FILE_DIALOG','OS_QEMU_PHOTO',
    'OS_QEMU_SETTINGS_MODULAR','OS_QEMU_DESKTOP_SMOKE')
$oldOpt=$env:POWERSHELL_TELEMETRY_OPTOUT
$oldUpdate=$env:POWERSHELL_UPDATECHECK
$failed=0
function Run-Case($profile,$case,$system,$label) {
    if($Only -and $label -notin $Only){return}
    $dir=(New-Item -ItemType Directory -Path (Join-Path $testRoot $label)).FullName
    Write-Host "START $label $(Get-Date -Format o)"
    if($profile -eq 'Feature'){
        $before=@{}
        try{
            foreach($key in $featureKeys){$before[$key]=[Environment]::GetEnvironmentVariable($key,'Process');[Environment]::SetEnvironmentVariable($key,$null,'Process')}
            [Environment]::SetEnvironmentVariable($case,'1','Process')
            & $pwsh -NoProfile -NonInteractive -File $vmRunner -Test -NoBuild -SystemBuild $system -TestRoot $dir *> "$dir\console.log"
            $rc=$LASTEXITCODE
        }finally{
            foreach($key in $featureKeys){[Environment]::SetEnvironmentVariable($key,$before[$key],'Process')}
        }
    }else{
        & $pwsh -NoProfile -NonInteractive -File $runner -Profile $profile -Case $case -SystemBuild $system -TestRoot $dir *> "$dir\console.log"
        $rc=$LASTEXITCODE
    }
    [pscustomobject]@{profile=$profile;case=$case;label=$label;exit=$rc;finished=(Get-Date -Format o)} |
        Export-Csv "$testRoot\suite.csv" -Append -Encoding UTF8
    Write-Host "END $label rc=$rc $(Get-Date -Format o)"
    if($rc -ne 0){++$script:failed;return}
    if(!$KeepImages){
        # Successful private test disks are disposable. Preserve failed disks,
        # every log, manifest, screenshot and benchmark sample, and release disks.
        $prefix=([IO.Path]::GetFullPath($dir)).TrimEnd('\')+'\'
        Get-ChildItem -LiteralPath $dir -Recurse -File -Filter '*.img' | ForEach-Object {
            $resolved=(Resolve-Path -LiteralPath $_.FullName).Path
            if(!$resolved.StartsWith($prefix,[StringComparison]::OrdinalIgnoreCase)){throw 'Unsafe test image path'}
            if($_.Name -in 'C.img','D.img'){Remove-Item -LiteralPath $resolved}
        }
    }
}
try{
    $env:POWERSHELL_TELEMETRY_OPTOUT='1'
    $env:POWERSHELL_UPDATECHECK='Off'
    foreach($case in @('R14-open-close-soak','R01-concurrent-save','R01-boot-recovery','R02-modal-capacity','R02-direct-2','R02-direct-3','R02-child-failure','R03-launch-pressure','R03-init-failure','R04-directory-refresh','R05-modal-focus','R06-portable-shortcut','R07-disk-responsive','R08-disk-serialization','R09-disk-termination','R10-cpu-disk-responsive','R11-large-editor','R12-two-modals','R13-process-metadata')){
        Run-Case 'Regression' $case $candidate $case
    }
    foreach($case in @('compact-windows','display','low-ram','scheduler','ring3','task-manager','preferences','defaults','desktop','many-windows','clock','icons','associations','services','window-api','syscalls','ipc','applications','editor','double-click','windows','cache','storage','desktop-folder','negative','pages')){
        Run-Case 'Stock' $case $candidate "stock-$case"
    }
    Run-Case 'Feature' 'OS_QEMU_ASSOC_ICONS' $candidate 'feature-assoc-icons'
    Run-Case 'Feature' 'OS_QEMU_ASSOC' $candidate 'feature-associations'
    Run-Case 'Feature' 'OS_QEMU_FILE_DIALOG' $candidate 'feature-file-dialog'
    Run-Case 'Feature' 'OS_QEMU_PHOTO' $candidate 'feature-photo'
    Run-Case 'Feature' 'OS_QEMU_SETTINGS_MODULAR' $candidate 'feature-settings-modular'
    foreach($case in @('B01-measurements','B02-guest-cpu','B03-drag')){
        Run-Case 'Benchmark' $case $baseline "baseline-$case"
        Run-Case 'Benchmark' $case $candidate "candidate-$case"
    }
}finally{
    $env:POWERSHELL_TELEMETRY_OPTOUT=$oldOpt
    $env:POWERSHELL_UPDATECHECK=$oldUpdate
}
if(!(Test-Path -LiteralPath "$testRoot\suite.csv")){throw 'No tests were selected'}
Write-Host "STAGE7 SUITE FINISHED failed=$failed"
if($failed){exit 1}
