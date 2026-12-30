# Regression for kernel larger than the former 224 KiB conventional slot.
# Only a private copy of the PE header is modified, and all artifacts are
# repacked and independently read back by the ordinary system image tools.
param([Parameter(Mandatory=$true)][string]$Build)
$ErrorActionPreference='Stop'
$root=Split-Path -Parent $PSScriptRoot
. "$root/tools/system.ps1"
$build=(Resolve-Path -LiteralPath $Build).ProviderPath
if([IO.File]::ReadAllText("$build/modules.ok") -cnotin @('OS-MODULES-v36-dynamic1','OS-MODULES-v37-pnp1','OS-MODULES-v38-resources1')){throw 'New dynamic loader build required'}
$run=(New-Item -ItemType Directory (Join-Path $build "large-kernel-$([Guid]::NewGuid().ToString('N').Substring(0,12))")).FullName
& compact.exe /C /I /Q $run | Out-Null
$fixture=(New-Item -ItemType Directory "$run/fixture").FullName
Copy-Item -LiteralPath "$build/guest" -Destination "$fixture/guest" -Recurse
Copy-Item -LiteralPath "$build/x64" -Destination "$fixture/x64" -Recurse
$guest="$fixture/guest"
$maker="$fixture/x64/Release/mkimages.exe"
$pack="$fixture/x64/Release/mkiso.exe"
$isoPath="$guest/os.iso"
$pe=[IO.File]::ReadAllBytes("$guest/kernel.exe")
$nt=[BitConverter]::ToUInt32($pe,0x3c)
if([BitConverter]::ToUInt32($pe,$nt) -ne 0x4550){throw 'Expected a PE image'}
$at=$nt+24+56
$old=[BitConverter]::ToUInt32($pe,$at)
[Array]::Copy([BitConverter]::GetBytes([uint32]($old+128KB)),0,$pe,$at,4)
[IO.File]::WriteAllBytes("$guest/kernel-padded.exe",$pe)
& $pack "$guest/boot.obj" "$guest/kernel-padded.exe" $isoPath "$guest/diskboot.obj" "$guest/diskboot.bin" "$guest/kernel.bin"
if($LASTEXITCODE -or (Get-Item "$guest/kernel.bin").Length -le 224KB){throw 'Padding fixture creation failed'}
$qemu="$root/.tools/qemu/qemu-system-i386.exe"
if(!(Test-Path -LiteralPath $qemu)){$qemu=(Get-Command qemu-system-i386.exe -ErrorAction SilentlyContinue).Source}
if(!$qemu){$qemu="$env:ProgramFiles/qemu/qemu-system-i386.exe"}
$firmware=Join-Path (Split-Path -Parent $qemu) 'share'
$def=Get-Content -Raw "$root/tools/vm.ps1"
$start=$def.IndexOf('function Get-VMOptions')
$end=$def.IndexOf('if ($TestRoot -and !$Test)', $start)
. ([scriptblock]::Create($def.Substring($start,$end-$start)))
$directory="$run/seed"
$oldGroup=$env:OS_QEMU_STOCK_GROUP
$oldLarge=$env:OS_QEMU_LARGE_KERNEL
try {
    $env:OS_QEMU_STOCK_GROUP='dynamic-loader'
    $env:OS_QEMU_LARGE_KERNEL='1'
    New-SystemPair $fixture $run seed *> "$run/prepare.log"
    $directory=(Resolve-Path -LiteralPath $directory).ProviderPath
    Push-Location -LiteralPath $directory
    try { & "$root/tests/qemu.ps1" *> "$run/test.log" } finally { Pop-Location }
    Write-Host "PASS oversized kernel / $run"
} finally {
    $env:OS_QEMU_STOCK_GROUP=$oldGroup
    $env:OS_QEMU_LARGE_KERNEL=$oldLarge
}
