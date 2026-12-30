# Run only prepared images. Default points to the immutable baseline artifacts;
# -SystemBuild selects an explicitly published candidate for comparison.
[CmdletBinding()]
param(
    [ValidateSet('Stock','Regression','Benchmark')][string]$Profile='Regression',
    [string[]]$Case,
    [string]$SystemBuild,
    [string]$TestRoot
)
$ErrorActionPreference='Stop'
$root=Split-Path -Parent $PSScriptRoot
if(!$SystemBuild){$SystemBuild="$root\build\stabilization-baseline-022552b63275\system-022552b63275"}
if(!$TestRoot){$TestRoot="$root\build\stabilization-runs"}
if(!(Test-Path -LiteralPath $TestRoot)){New-Item -ItemType Directory -Path $TestRoot | Out-Null}
if($Profile -eq 'Stock' -and $Case.Count -gt 1){throw 'Select one stock group per run; omit -Case for all groups'}
$keys=@('OS_QEMU_STABILIZATION','OS_QEMU_STABILIZATION_CASE','OS_QEMU_STOCK_GROUP',
    'OS_QEMU_ASSOC_ICONS','OS_QEMU_ASSOC','OS_QEMU_FILE_DIALOG','OS_QEMU_PHOTO','OS_QEMU_SETTINGS_MODULAR','OS_QEMU_DESKTOP_SMOKE')
$old=@{}
try {
    foreach($k in $keys){$old[$k]=[Environment]::GetEnvironmentVariable($k,'Process');[Environment]::SetEnvironmentVariable($k,$null,'Process')}
    switch($Profile) {
        'Stock' {
            if($Case){$env:OS_QEMU_STOCK_GROUP=$Case[0]}
        }
        'Regression' {
            $env:OS_QEMU_STABILIZATION='1'
            if(!$Case){
                $Case=@('R01-concurrent-save','R02-modal-capacity','R02-direct-2','R02-direct-3','R03-launch-pressure','R04-directory-refresh','R05-modal-focus','R06-portable-shortcut')
                if((Test-Path -LiteralPath "$SystemBuild\test-services\DIALOG.APP") -and (Test-Path -LiteralPath "$SystemBuild\test-services\EDITOR.APP")){
                    $Case+=@('R02-child-failure','R03-init-failure')
                }
            }
            if(@($Case|Where-Object {$_ -notmatch '^R(?:0[1-9]|1[0-9])-'}).Count){throw 'Select regression IDs only'}
            $env:OS_QEMU_STABILIZATION_CASE=$Case -join ','
        }
        'Benchmark' {
            $env:OS_QEMU_STABILIZATION='1'
            if(!$Case){$Case=@('B01-measurements','B02-guest-cpu','B03-drag')}
            if(@($Case|Where-Object {$_ -notin 'B01-measurements','B02-guest-cpu','B03-drag'}).Count){throw 'Unknown benchmark ID'}
            $env:OS_QEMU_STABILIZATION_CASE=$Case -join ','
        }
    }
    & "$PSScriptRoot\vm.ps1" -Test -NoBuild -SystemBuild $SystemBuild -TestRoot $TestRoot
} finally {
    foreach($k in $keys){[Environment]::SetEnvironmentVariable($k,$old[$k],'Process')}
}
