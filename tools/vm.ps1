[CmdletBinding()]
param([switch]$Fresh,[switch]$Test,[switch]$NoBuild,[switch]$Iso,[switch]$Uefi,[switch]$Pic,[string]$UefiCode,[string]$UefiVarsTemplate,[switch]$IdeTrace,[switch]$Ahci,[switch]$Nvme,[switch]$Uhci,[switch]$Ohci,[switch]$Ehci,[switch]$Xhci,[switch]$UsbHub,[switch]$UsbHid,[switch]$UsbHidOnly,[switch]$UsbStorage,[ValidateSet("UHCI","OHCI","EHCI","XHCI")][string]$UsbStorageController="XHCI",[string]$UsbStorageImage,[switch]$UsbStorageReadOnly,
      [string]$UsbIso,[switch]$UefiLegacy,[ValidateRange(1024,65535)][int]$QmpPort=4444,[ValidateRange(2,4096)][int]$RamMiB=64,[ValidateRange(1,255)][int]$Cores=1,[string]$TestRoot,[string]$BuildRoot,[string]$SystemBuild)
$ErrorActionPreference='Stop'
if($Nvme -and $Ahci){throw 'Choose one boot storage profile: -Nvme or -Ahci'}
if (($Fresh -and $Test) -or ($Iso -and ($Fresh -or $Test))) {
    throw 'Choose one mode: standard HDD, -Fresh, -Test or -Iso'
}
$root=Split-Path -Parent $PSScriptRoot
. "$PSScriptRoot\system.ps1"
. "$PSScriptRoot\uefi-firmware.ps1"
if($Uefi -and ($Iso -or $Fresh)){throw 'UEFI currently supports the FAT32 HDD profile, not ISO or Fresh'}
if($UefiLegacy -and !$Uefi){throw '-UefiLegacy requires -Uefi'}
if(($UefiCode -or $UefiVarsTemplate) -and !$Uefi){throw 'Firmware overrides require -Uefi'}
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
$gptBoot=$Uefi -and !$UefiLegacy -and (Test-Path -LiteralPath "$build\disks-uefi\.os-pair" -PathType Leaf)
if(!$Test -and (Select-String -LiteralPath "$build\guest\version.txt" -Pattern 'USB diagnostics \(QEMU only\)' -Quiet)){throw 'USB diagnostic builds are restricted to -Test; use the release build for interactive OS.'}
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
if($Uefi){
    if(!(Test-Path -LiteralPath "$guest\BOOTX64.EFI")){throw 'This build has no UEFI loader'}
    $qemu=Join-Path (Split-Path -Parent $qemu) 'qemu-system-x86_64.exe'
    if(!(Test-Path -LiteralPath $qemu)){throw 'QEMU x86_64 missing. Extract it from the QEMU distribution.'}
    if(!$UefiCode){$UefiCode=Join-Path $firmware 'edk2-x86_64-code.fd'}
    $UefiCode=(Resolve-Path -LiteralPath $UefiCode -ErrorAction Stop).ProviderPath
    Assert-PlainPath $UefiCode $false
    if($UefiVarsTemplate){$UefiVarsTemplate=(Resolve-Path -LiteralPath $UefiVarsTemplate -ErrorAction Stop).ProviderPath;Assert-PlainPath $UefiVarsTemplate $false}
    $RamMiB=[Math]::Max(128,$RamMiB)
}
function Get-UefiOptions([string]$Log){
    $vars=Join-Path (Get-Location).Path ("vars-"+$Log+".fd")
    New-OvmfVariables $vars $UefiCode $UefiVarsTemplate
    @('-drive',('if=pflash,format=raw,readonly=on,file='+$UefiCode.Replace('\','/').Replace(',',',,')),
      '-drive',('if=pflash,format=raw,file='+$vars.Replace('\','/').Replace(',',',,')))
}
function Get-VMOptions([bool]$single,[string]$log,[int]$ramMiB=64,[bool]$bootIso=[bool]$Iso) {
    $opts=@('-machine','pc,accel=tcg','-cpu','qemu32','-smp',"$Cores",'-m',("$ramMiB"+"M"),
        '-nic','none','-vga','std','-rtc','base=localtime','-no-reboot','-boot')
    if ($Pic) { $opts[[Array]::IndexOf($opts,'-cpu')+1]+=',-apic' }
    if ($bootIso) {
        $opts+=@('order=d','-drive',("file="+$isoPath.Replace(',',',,').Replace('\','/')+
            ',format=raw,media=cdrom,if=ide,index=2,readonly=on'))
    } else {
        $opts+=@('order=c')
    }
    if($Nvme){
        $opts+=@('-device','nvme,id=nvme,serial=OSNVME01','-drive','file=C.img,format=raw,if=none,id=os-c','-device','nvme-ns,drive=os-c,bus=nvme,nsid=1,bootindex=1','-serial',"file:$log")
        if(!$single){$opts+=@('-drive','file=D.img,format=raw,if=none,id=os-d','-device','nvme-ns,drive=os-d,bus=nvme,nsid=7')}
    }elseif($Ahci){
        $opts+=@('-device','ich9-ahci,id=sata','-drive','file=C.img,format=raw,if=none,id=os-c','-device','ide-hd,drive=os-c,bus=sata.0','-serial',"file:$log")
        if(!$single){$opts+=@('-drive','file=D.img,format=raw,if=none,id=os-d','-device','ide-hd,drive=os-d,bus=sata.1')}
    }else{
        $opts+=@('-drive','file=C.img,format=raw,if=ide,index=0','-serial',"file:$log")
        if(!$single){$opts+=@('-drive','file=D.img,format=raw,if=ide,index=1')}
    }
    if($Uefi){
        $opts[[Array]::IndexOf($opts,'-cpu')+1]=$(if ($Pic) {'qemu64,-apic'} else {'qemu64'});$opts+=@(Get-UefiOptions $log)
        # The IA-32 non-PAE kernel cannot map MMIO above 4GiB. Ask OVMF
        # to assign its PCI BARs from the 32-bit aperture for this profile.
        if($Nvme){$opts+=@('-fw_cfg','name=opt/ovmf/X-PciMmio64Mb,string=0')}
    }
    return $opts
}
if ($TestRoot -and !$Test) { throw '-TestRoot requires -Test' }
if (($Uhci -or $Ohci -or $Ehci -or $Xhci -or $UsbHub -or $UsbHid -or $UsbHidOnly -or $UsbStorage) -and ($Test -or $Fresh)) { throw 'USB switches select interactive hardware profiles' }
if(($UsbStorageImage -or $UsbStorageReadOnly) -and !$UsbStorage -and !$UsbIso){throw 'USB storage options require -UsbStorage or -UsbIso'}
if($UsbIso){
    if($Test -or $Fresh -or $UsbStorageImage){throw '-UsbIso requires interactive mode and excludes -UsbStorageImage'}
    $UsbStorage=$true
    $UsbIso=(Resolve-Path -LiteralPath $UsbIso -ErrorAction Stop).ProviderPath
    $imports=Join-Path $build 'usb-imports'
    [void][IO.Directory]::CreateDirectory($imports)
    Assert-PlainPath $imports $true
    $UsbStorageImage=Join-Path $imports "usb-$id.img"
    & "$PSScriptRoot\usb-iso.ps1" -IsoPath $UsbIso -OutputImage $UsbStorageImage
}
if($UsbStorageImage){$UsbStorageImage=(Resolve-Path -LiteralPath $UsbStorageImage).ProviderPath;Assert-PlainPath $UsbStorageImage $false}
if ($Test) {
    if($Nvme){$env:OS_QEMU_STOCK_GROUP='nvme'}elseif($Ahci -and $env:OS_QEMU_STOCK_GROUP -notin @('smp-files','smp-cache','formats','themes','window-edges','uifx')){$env:OS_QEMU_STOCK_GROUP='ahci'}elseif($Uefi -and $env:OS_QEMU_STOCK_GROUP -ne 'smp'){$env:OS_QEMU_STOCK_GROUP='uefi'}
    # The extended PSDrive.Free property can be absent in Windows PowerShell 5.1.
    $testParent=$build
    if ($TestRoot) { $testParent=(Resolve-Path -LiteralPath $TestRoot -ErrorAction Stop).ProviderPath; Assert-PlainPath $testParent $true }
    $driveInfo=[IO.DriveInfo]::new([IO.Path]::GetPathRoot($testParent))
    if (!$driveInfo.IsReady -or $driveInfo.AvailableFreeSpace -lt 3GB) {
        throw 'Insufficient space for test images and evidence'
    }
    $run=(New-Item -ItemType Directory -Path "$testParent\accept-$id").FullName
    New-SystemPair $build $run 'seed' -Gpt:$gptBoot
    $directory=(New-Item -ItemType Directory -Path "$run\disks").FullName
    foreach ($f in 'C.img','D.img','.os-pair') {
        [IO.File]::Copy("$run\seed\$f","$directory\$f",$false)
    }
    Assert-Images $directory -Gpt:$gptBoot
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
$directory=if($gptBoot){"$build\disks-uefi"}else{"$build\disks"}
Assert-PlainPath $directory $true
$single=!(Test-Path -LiteralPath "$directory\D.img")
Assert-Images $directory -Single:$single -Gpt:$gptBoot
if ($single) { Write-Host 'No D.img. Starting with C only.' }
Write-Host "System disk: $directory\C.img"
Push-Location -LiteralPath $directory
try {
    $opts=(Get-VMOptions $single "serial-$id.log" $RamMiB)+@('-display','sdl','-monitor','none')
    if ($Uhci) { $opts+=@('-device','piix3-usb-uhci,id=uhci','-device','usb-hub,bus=uhci.0,port=1') }
    if ($Ohci) { $opts+=@('-device','pci-ohci,id=ohci','-device','usb-hub,bus=ohci.0,port=1') }
    if ($Xhci) { $opts+=@('-device','qemu-xhci,id=xhci','-device','usb-mouse,usb_version=2,bus=xhci.0,port=1','-blockdev','driver=null-co,node-name=xhci-demo,read-only=on,size=16777216','-device','usb-storage,drive=xhci-demo,bus=xhci.0,port=2') }
    if ($UsbHidOnly) {$opts[[Array]::IndexOf($opts,'-machine')+1]='pc,accel=tcg,i8042=off'}
    if ($UsbHid -or $UsbHidOnly) { $opts+=@('-device','qemu-xhci,id=hidhost','-device','usb-hub,id=hidhub,bus=hidhost.0,port=1','-device','usb-kbd,bus=hidhost.0,port=1.1','-device','usb-mouse,bus=hidhost.0,port=1.2') }
    if ($UsbHub) { $opts+=@('-device','qemu-xhci,id=hubhost','-device','usb-hub,id=hub1,bus=hubhost.0,port=1','-device','usb-hub,id=hub2,bus=hubhost.0,port=1.1','-blockdev','driver=null-co,node-name=hub-demo,read-only=on,size=16777216','-device','usb-storage,drive=hub-demo,bus=hubhost.0,port=1.1.2') }
    if ($Ehci) { $opts+=@('-device','usb-ehci,id=ehci','-blockdev','driver=null-co,node-name=ehci-demo,read-only=on,size=16777216','-device','usb-storage,drive=ehci-demo,bus=ehci.0,port=1') }
    if($UsbStorage){
        if(!$UsbStorageImage){
            $UsbStorageImage=Join-Path $directory 'usb-demo.img'
            if(!(Test-Path -LiteralPath $UsbStorageImage)){
                if($single){throw 'Provide -UsbStorageImage when D.img is absent'}
                [IO.File]::Copy("$directory\D.img",$UsbStorageImage,$false)
            }
        }
        Assert-PlainPath $UsbStorageImage $false
        if($UsbStorageImage -ieq "$directory\C.img" -or $UsbStorageImage -ieq "$directory\D.img"){throw 'Do not attach the active IDE image twice'}
        $model=switch($UsbStorageController){'UHCI'{'piix3-usb-uhci'}'OHCI'{'pci-ohci'}'EHCI'{'usb-ehci'}'XHCI'{'qemu-xhci'}}
        # Persistent block nodes survive device_del; only the USB device is removed.
        $file='driver=file,node-name=usb-file,filename='+$UsbStorageImage.Replace('\','/').Replace(',',',,')
        $raw='driver=raw,node-name=usb-disk,file=usb-file'
        if($UsbStorageReadOnly){$file+=',read-only=on';$raw+=',read-only=on'}
        $opts+=@('-device',"$model,id=storagehost",'-blockdev',$file,'-blockdev',$raw,
            '-device','usb-storage,id=usb-storage,drive=usb-disk,bus=storagehost.0,port=1',
            '-qmp',"tcp:127.0.0.1:$QmpPort,server=on,wait=off")
        Write-Host "USB storage image: $UsbStorageImage"
        Write-Host "USB hotplug: tools\usb-hotplug.ps1 -Action Connect|Disconnect|Status -QmpPort $QmpPort (second PowerShell)"
    }
    & $qemu @opts
    if ($LASTEXITCODE) { throw "QEMU exited with $LASTEXITCODE" }
} finally { Pop-Location }
