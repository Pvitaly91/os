[CmdletBinding()]
param([switch]$Fresh,[switch]$Test,[switch]$NoBuild,[switch]$Iso,[switch]$IdeTrace,
      [ValidateRange(2,4096)][int]$RamMiB=64,[string]$TestRoot,[string]$BuildRoot,[string]$SystemBuild)
$ErrorActionPreference='Stop'
if (($Fresh -and $Test) -or ($Iso -and ($Fresh -or $Test))) {
    throw 'Choose one mode: standard HDD, -Fresh, -Test or -Iso'
}
$root=Split-Path -Parent $PSScriptRoot
. "$PSScriptRoot\system.ps1"
$marker=if ($IdeTrace) { 'modules-trace.ok' } else { 'modules.ok' }
if ($BuildRoot) { $BuildRoot=(Resolve-Path -LiteralPath $BuildRoot -ErrorAction Stop).ProviderPath; Assert-PlainPath $BuildRoot $true }
if ($SystemBuild) {
    if ($BuildRoot -or !$Test -or !$NoBuild) { throw '-SystemBuild requires -Test -NoBuild and excludes -BuildRoot' }
    $build=(Resolve-Path -LiteralPath $SystemBuild -ErrorAction Stop).ProviderPath
    Assert-PlainPath $build $true
    Assert-PlainPath "$build\$marker" $false
} else { $build=Find-SystemBuild $root $marker $BuildRoot }
# A normal second launch keeps the same disk. Only a new explicit build
# publishes another set; old versions and their data remain in place.
if (!$build -and !$NoBuild) {
    & "$PSScriptRoot\build.ps1" -IdeTrace:$IdeTrace -BuildRoot $BuildRoot
    $build=Find-SystemBuild $root $marker $BuildRoot
}
if (!$build) { throw 'No modular build yet. Run tools\build.ps1 in the approved build environment first.' }
Assert-PlainPath "$build\artifacts.sha256" $false
$expected=@(Get-Content -LiteralPath "$build\artifacts.sha256")
$testIso=$Test -and (Test-Path -LiteralPath "$build\guest\os.iso")
$hddOnly=!$Iso -and !$testIso
if ($hddOnly) { $expected=@($expected | Where-Object { !$_.EndsWith('  guest\os.iso') }) }
$actual=@(Get-SystemArtifacts $build -HddOnly:$hddOnly)
if (($expected -join '|') -cne ($actual -join '|')) { throw 'Build artifacts changed. Refusing mixed builds.' }
$maker="$build\x64\Release\mkimages.exe"
$guest="$build\guest"
$isoPath="$guest\os.iso"
$id=[Guid]::NewGuid().ToString('N').Substring(0,12)
if ($Fresh) {
    New-SystemPair $build $build "fresh-$id"
    Write-Host "New separate pair: $build\fresh-$id"
    return
}
$qemu="$root\.tools\qemu\qemu-system-i386.exe"
if (!(Test-Path -LiteralPath $qemu)) {
    $found=Get-Command qemu-system-i386.exe -CommandType Application -ErrorAction SilentlyContinue
    if ($found) { $qemu=$found.Source }
    elseif (Test-Path -LiteralPath "$env:ProgramFiles\qemu\qemu-system-i386.exe") {
        $qemu="$env:ProgramFiles\qemu\qemu-system-i386.exe"
    } else { throw 'QEMU i386 missing. See README.md for the portable layout.' }
}
$firmware=Join-Path (Split-Path -Parent $qemu) 'share'
foreach ($file in 'bios-256k.bin','vgabios-stdvga.bin') {
    if (!(Test-Path -LiteralPath "$firmware\$file")) { throw "Firmware missing: $firmware\$file" }
}
function Get-VMOptions([bool]$single,[string]$log,[int]$ramMiB=64,[bool]$bootIso=[bool]$Iso) {
    $opts=@('-machine','pc,accel=tcg','-cpu','qemu32','-smp','1','-m',("$ramMiB"+"M"),
        '-nic','none','-vga','std','-rtc','base=localtime','-no-reboot','-boot')
    if ($bootIso) {
        $opts+=@('order=d','-drive',("file="+$isoPath.Replace(',',',,').Replace('\','/')+
            ',format=raw,media=cdrom,if=ide,index=2,readonly=on'))
    } else {
        $opts+=@('order=c')
    }
    $opts+=@('-drive','file=C.img,format=raw,if=ide,index=0','-serial',"file:$log")
    if (!$single) { $opts+=@('-drive','file=D.img,format=raw,if=ide,index=1') }
    return $opts
}
if ($TestRoot -and !$Test) { throw '-TestRoot requires -Test' }
if ($Test) {
    # The extended PSDrive.Free property can be absent in Windows PowerShell 5.1.
    $testParent=$build
    if ($TestRoot) { $testParent=(Resolve-Path -LiteralPath $TestRoot -ErrorAction Stop).ProviderPath; Assert-PlainPath $testParent $true }
    $driveInfo=[IO.DriveInfo]::new([IO.Path]::GetPathRoot($testParent))
    if (!$driveInfo.IsReady -or $driveInfo.AvailableFreeSpace -lt 3GB) {
        throw 'Insufficient space for test images and evidence'
    }
    $run=(New-Item -ItemType Directory -Path "$testParent\accept-$id").FullName
    New-SystemPair $build $run 'seed'
    $directory=(New-Item -ItemType Directory -Path "$run\disks").FullName
    foreach ($f in 'C.img','D.img','.os-pair') {
        [IO.File]::Copy("$run\seed\$f","$directory\$f",$false)
    }
    Assert-Images $directory
    Write-Host "QEMU acceptance files: $directory"
    Push-Location -LiteralPath $directory
    try {
        & "$root\tests\qemu.ps1"
        [IO.File]::WriteAllText("$run\result.txt","PASS rc=0 $(Get-Date -Format o)")
    } catch {
        [IO.File]::WriteAllText("$run\result.txt","FAIL rc=1 $(Get-Date -Format o) $($_.Exception.Message)")
        throw
    } finally { Pop-Location }
    return
}
$directory="$build\disks"
Assert-PlainPath $directory $true
$single=!(Test-Path -LiteralPath "$directory\D.img")
Assert-Images $directory -Single:$single
if ($single) { Write-Host 'No D.img. Starting with C only.' }
Write-Host "System disk: $directory\C.img"
Push-Location -LiteralPath $directory
try {
    $opts=(Get-VMOptions $single "serial-$id.log" $RamMiB)+@('-display','sdl','-monitor','none')
    & $qemu @opts
    if ($LASTEXITCODE) { throw "QEMU exited with $LASTEXITCODE" }
} finally { Pop-Location }
