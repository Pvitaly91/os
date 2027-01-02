# Shared by the builder and launcher. Only use a new, private build tree.
. "$PSScriptRoot\modules.ps1"
function Assert-PlainPath([string]$Path,[bool]$Folder) {
    $item=Get-Item -LiteralPath $Path -Force
    if ($item.PSIsContainer -ne $Folder -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw "Expected a plain local file or directory: $Path"
    }
}
function Find-SystemBuild([string]$Project,[string]$Marker,[string]$BuildRoot) {
    $parent=if ($BuildRoot) { $BuildRoot } else { Join-Path $Project 'build' }
    if (!(Test-Path -LiteralPath $parent)) { return }
    Assert-PlainPath $parent $true
    $complete=foreach ($item in Get-ChildItem -LiteralPath $parent -Directory -Filter 'system-*') {
        if ($item.Name -cnotmatch '^system-[0-9a-f]{12}$') { continue }
        Assert-PlainPath $item.FullName $true
        $mark=Join-Path $item.FullName $Marker
        if (Test-Path -LiteralPath $mark -PathType Leaf) {
            Assert-PlainPath $mark $false
            if ([IO.File]::ReadAllText($mark) -cin @(if($Marker -ne 'modules-host-layout3.ok'){'OS-MODULES-v33-layout3';'OS-MODULES-v34-layout3'};'OS-MODULES-v36-dynamic1';'OS-MODULES-v37-pnp1','OS-MODULES-v38-resources1','OS-MODULES-v38-filetypes1','OS-MODULES-v38-uifx1','OS-MODULES-v38-icons1','OS-MODULES-v38-svg1')) { Get-Item -LiteralPath $mark }
        }
    }
    $last=$complete | Sort-Object LastWriteTimeUtc -Descending | Select-Object -First 1
    if ($last) { return $last.DirectoryName }
}
function Get-SystemArtifacts([string]$Build,[switch]$HddOnly) {
    $names=@('guest\kernel.bin','guest\diskboot.bin','guest\version.txt','guest\os.iso',
            'x64\Release\mkimages.exe','x64\tests\Release\fs_checks.exe','x64\tests\Release\exfat_check.exe')
    if(Test-Path -LiteralPath "$Build\guest\BOOTX64.EFI" -PathType Leaf){$names+='guest\BOOTX64.EFI'}
    if (Test-Path -LiteralPath "$Build\guest\SETTINGS.CFG" -PathType Leaf) { $names+='guest\SETTINGS.CFG' }
    foreach($cfg in 'display.cfg','mouse.cfg','keyboard.cfg','sysinfo.cfg','other.cfg','taskmgr.cfg','assoc.cfg','apps.cfg','drivers.cfg') {if(Test-Path -LiteralPath "$Build\guest\$cfg" -PathType Leaf){$names+="guest\$cfg"}}
    if(Select-String -LiteralPath "$Build\guest\version.txt" -SimpleMatch 'Icon resources: SVG 1.0' -Quiet){
        foreach($name in Get-UiIconNames){$names+="guest\icons\$name"}
    }
    foreach ($spec in Get-ModuleSpecs) {
        if($spec.Name -ceq 'FMTSVG.LIB' -and (Test-PreSvgBuild "$Build\guest")){continue}
        if($spec.Name -ceq 'UIFX.LIB' -and (Test-PreUiFxBuild "$Build\guest")){continue}
        # An already published pre-association build has neither artifact.
        # New builds still require both files and verify them against hashes.
        if($spec.Name -ceq 'ASSOC.APP' -and !(Test-Path -LiteralPath "$Build\guest\assoc.cfg") -and
            (Test-Path -LiteralPath "$Build\artifacts.sha256") -and
            !(Select-String -LiteralPath "$Build\artifacts.sha256" -Pattern '  guest\\ASSOC\.APP$' -Quiet)){continue}
        if($spec.Name -ceq 'DIALOG.APP' -and !(Test-Path -LiteralPath "$Build\guest\DIALOG.APP") -and !(Select-String -LiteralPath "$Build\artifacts.sha256" -Pattern '  guest\\DIALOG\.APP$' -Quiet -ErrorAction SilentlyContinue)){continue}
        if($spec.Name -ceq 'CLIPBRD.APP' -and (Test-PreClipboardBuild "$Build\guest")){continue}
        if($spec.Name -ceq 'SYSTEM.LIB' -and (Test-PreSystemLibBuild "$Build\guest")){continue}
        if($spec.Name -ceq 'CLIPBRD.LIB' -and (Test-PreClipboardLibBuild "$Build\guest")){continue}
        if($spec.Name -ceq 'FILEOPS.APP' -and (Test-PreFileOpsBuild "$Build\guest")){continue}
        if($spec.Name -ceq 'TRANSFER.APP' -and (Test-PreTransferBuild "$Build\guest")){continue}
        if($spec.Name -ceq 'RECYCLE.APP' -and (Test-PreRecycleBuild "$Build\guest")){continue}
        if($spec.Name -ceq 'APPMGR.APP' -and (Test-PreAppManagerBuild "$Build\guest")){continue}
        if($spec.Name -ceq 'SEARCH.APP' -and (Test-PreSearchBuild "$Build\guest")){continue}
        if($spec.Name -ceq 'DEVICES.APP' -and (Test-PreDeviceBuild "$Build\guest")){continue}
        if($spec.Name -ceq 'POWER.APP' -and (Test-PreModuleBuild "$Build\guest" 'POWER.APP' 33)){continue}
        if($spec.Name -ceq 'UHCI.DRV' -and (Test-PreUhciBuild "$Build\guest")){continue}
        if($spec.Name -ceq 'OHCI.DRV' -and (Test-PreOhciBuild "$Build\guest")){continue}
        if($spec.Name -ceq 'EHCI.DRV' -and (Test-PreEhciBuild "$Build\guest")){continue}
        if($spec.Name -ceq 'XHCI.DRV' -and (Test-PreXhciBuild "$Build\guest")){continue}
        $names+="guest\$($spec.Name)"
    }
    if(Test-Path -LiteralPath "$Build\guest\PHOTO.APP" -PathType Leaf) {
        foreach($name in 'PHOTO.APP','Lake.bmp','Mountain-lake.png','Wildflowers.jpg') { $names+="guest\$name" }
    }
    foreach ($fixture in 'TASKBAR.APP','DISPLAY.APP','WINMGR.APP','DIALOG.APP','EDITOR.APP','PREVIEW.APP') { if (Test-Path -LiteralPath "$Build\test-services\$fixture" -PathType Leaf) { $names+="test-services\$fixture" } }
    foreach ($name in $names) {
        if ($HddOnly -and $name -eq 'guest\os.iso') { continue }
        $path=$Build
        foreach ($part in $name.Split('\')) {
            $path=Join-Path $path $part
            Assert-PlainPath $path ($path -ne "$Build\$name")
        }
        "$((Get-FileHash -Algorithm SHA256 -LiteralPath $path).Hash)  $name"
    }
}
function Assert-Images([string]$Directory,[switch]$Single,[switch]$Gpt) {
    Assert-PlainPath $Directory $true
    $marker=Join-Path $Directory '.os-pair'
    Assert-PlainPath $marker $false
    $expectedMarker=if($Gpt){'OS-MODULES-GPT-ESP-v1'}else{'OS-MODULES-SFD-v1'}
    if ([IO.File]::ReadAllText($marker) -cne $expectedMarker) { throw 'Not the requested modular system image pair' }
    foreach ($d in 'C','D') {
        if ($Single -and $d -eq 'D') { continue }
        $path="$Directory\$d.img"
        Assert-PlainPath $path $false
        $expected=if ($d -eq 'C') { if($Gpt){194MB}else{128MB} } else { 256MB }
        if ((Get-Item -LiteralPath $path).Length -ne $expected) { throw "Unexpected size of $path" }
    }
}
function New-SystemPair([string]$Build,[string]$Parent,[string]$Leaf,[switch]$Gpt) {
    if ($Leaf -cnotmatch '^(disks|disks-uefi|seed|fresh-[a-f0-9]{12})$') { throw 'Bad new pair name' }
    Assert-PlainPath $Parent $true
    $target=Join-Path $Parent $Leaf
    if (Test-Path -LiteralPath $target) { throw "Refusing to reuse $target" }
    Push-Location -LiteralPath $Parent
    try {
        $profile=if ($Leaf -eq 'seed' -and ($env:OS_QEMU_PHOTO -eq '1' -or $env:OS_QEMU_ASSOC -eq '1' -or $env:OS_QEMU_ASSOC_ICONS -eq '1' -or $env:OS_QEMU_FILE_DIALOG -eq '1' -or $env:OS_QEMU_STABILIZATION -eq '1' -or $env:OS_QEMU_STOCK_GROUP -in @('context-menu','app-registry','launcher-grid','formats'))) { 'system-photo-test' } elseif ($Leaf -eq 'seed' -and (Test-Path -LiteralPath "$Build\guest\SETTINGS.CFG")) { 'system-test' } else { 'system' }
        if($Gpt){$profile=if($Leaf -eq 'seed'){'system-gpt-test'}else{'system-gpt'}}
        & "$Build\x64\Release\mkimages.exe" $profile $Leaf "$Build\guest"
        if ($LASTEXITCODE) { throw "System pair creation failed ($LASTEXITCODE)" }
        Assert-PlainPath $target $true
        $pairMarker=if($Gpt){'OS-MODULES-GPT-ESP-v1'}else{'OS-MODULES-SFD-v1'}
        [IO.File]::WriteAllText("$target\.os-pair",$pairMarker)
        Assert-Images $target -Gpt:$Gpt
        if($Gpt){
            & "$Build\x64\Release\mkimages.exe" verify-gpt $target "$Build\guest" | Tee-Object -FilePath "$target\prepared.log"
            if($LASTEXITCODE){throw 'GPT/ESP image readback failed'}
            return
        }
        Push-Location -LiteralPath $target
        try {
            & "$Build\x64\tests\Release\fs_checks.exe" system "$Build\guest"
            if ($LASTEXITCODE) { throw 'System files failed FatFs readback' }
            & "$PSScriptRoot\verify-system.ps1" -Directory $target -Guest "$Build\guest" |
                Tee-Object -FilePath "$target\prepared.log"
        } finally { Pop-Location }
    } finally { Pop-Location }
}



