# Read-only, independent of FatFs. Only our unpartitioned 128 MiB FAT32 fixture
# with one 512-byte sector per cluster is supported. The FileTypes directory
# also requires one validated VFAT long-name entry.
[CmdletBinding()]
param([Parameter(Mandatory)][string]$Directory,
      [Parameter(Mandatory)][string]$Guest,
      [switch]$Missing,[switch]$NoManager,[switch]$NoConio,[switch]$NoTui,[switch]$NoEditor,[switch]$NoDisplay,[switch]$NoWm,[string]$ServiceFixture,[string]$ProbeRootSfn)
$ErrorActionPreference='Stop'
. "$PSScriptRoot\modules.ps1"
$path=Join-Path $Directory 'C.img'
foreach ($part in $Directory,$path) {
    if ((Get-Item -LiteralPath $part).Attributes -band [IO.FileAttributes]::ReparsePoint) { throw "Linked path: $part" }
}
if ((Get-Item -LiteralPath $path).Length -ne 128MB) { throw 'Unexpected C.img size' }
function Get-BytesHash([byte[]]$bytes) {
    $sha=[Security.Cryptography.SHA256]::Create()
    try { return [BitConverter]::ToString($sha.ComputeHash($bytes)).Replace('-','') }
    finally { $sha.Dispose() }
}
function Read-Sectors([long]$Lba,[int]$Count=1) {
    if ($Lba -lt 0 -or $Count -lt 1 -or $Lba+$Count -gt 262144) { throw 'Sector range' }
    $s.Position=$Lba*512
    $data=[byte[]]::new($Count*512)
    $pos=0
    while ($pos -lt $data.Length) {
        $n=$s.Read($data,$pos,$data.Length-$pos)
        if (!$n) { throw 'Short image read' }
        $pos+=$n
    }
    return ,$data
}
function Read-Cluster([long]$Cl) {
    if ($Cl -lt 2 -or $Cl -gt $maxCluster -or !$used.Add($Cl)) {
        throw "Invalid, shared or repeated cluster $Cl"
    }
    return ,(Read-Sectors ($heap+$Cl-2))
}
function Get-NextCluster([long]$Cl) {
    return ([BitConverter]::ToUInt32($fat,[int]($Cl*4)) -band 0x0fffffff)
}
# FileTypes needs exactly one LFN entry. Keep the rest of the verifier's
# short-name checks unchanged, and authenticate the LFN against its SFN.
function Get-SingleLongName([byte[]]$Long,[byte[]]$Short) {
    if(!$Long -or $Long[0] -ne 0x41 -or $Long[11] -ne 0x0f -or
        $Long[12] -ne 0 -or [BitConverter]::ToUInt16($Long,26) -ne 0){return ''}
    $checksum=0
    for($j=0;$j -lt 11;++$j){
        $checksum=((($checksum -band 1)*128+($checksum -shr 1)+$Short[$j]) -band 0xff)
    }
    if($Long[13] -ne $checksum){return ''}
    $chars=foreach($offset in 1,3,5,7,9,14,16,18,20,22,24,28,30){[char][BitConverter]::ToUInt16($Long,$offset)}
    $name=-join $chars
    $end=$name.IndexOf([char]0)
    if($end -ge 0){$name=$name.Substring(0,$end)}
    return $name
}
function Get-ShortEntries([long]$First) {
    $count=0;$lfn=$null
    for ($cl=$First;$cl -lt 0x0ffffff8;$cl=(Get-NextCluster $cl)) {
        if (++$count -gt 128) { throw 'Directory too large for BIOS loader' }
        $b=Read-Cluster $cl
        for ($i=0;$i -lt 512;$i+=32) {
            if (!$b[$i]) { return }
            $attr=$b[$i+11]
            if($b[$i] -eq 0xe5){$lfn=$null;continue}
            if($attr -eq 0x0f){$lfn=if($b[$i] -eq 0x41){[byte[]]$b[$i..($i+31)]}else{$null};continue}
            if(($attr -band 8) -or $b[$i] -eq 46){$lfn=$null;continue}
            $longName=Get-SingleLongName $lfn ([byte[]]$b[$i..($i+10)])
            $lfn=$null
            [pscustomobject]@{
                LongName=$longName
                SFN=[Text.Encoding]::ASCII.GetString($b,$i,11)
                Attr=$attr
                First=(([long][BitConverter]::ToUInt16($b,$i+20)*65536+
                        [BitConverter]::ToUInt16($b,$i+26)) -band 0x0fffffff)
                Size=[BitConverter]::ToUInt32($b,$i+28)
            }
        }
    }
}
function Compare-SystemFile([string]$Short,[string]$Name,[int]$Attrs,[object[]]$Entries) {
    $entry=@($Entries | Where-Object SFN -CEQ $Short)
    if ($entry.Count -ne 1) { throw "Missing or duplicate $Name" }
    $entry=$entry[0]
    $expected=if($ServiceFixture -and [IO.Path]::GetFileName($ServiceFixture) -ceq $Name){ Get-Item -LiteralPath $ServiceFixture }else{ Get-Item -LiteralPath "$Guest\$Name" }
    $limit=if ($Name -eq 'kernel.bin') { 128MB } elseif ($Name -like '*.DRV') { 128MB } elseif ($Name -like '*.APP') { 0x18000 } else { 0x10000 }
    if ($entry.Attr -ne $Attrs -or !$entry.Size -or $entry.Size -gt $limit -or
        $entry.Size -ne $expected.Length) { throw "Type, flags or size: $Name" }
    $bytes=[byte[]]::new($entry.Size)
    $cl=$entry.First
    for ($i=0;$i -lt $bytes.Length;$i+=512) {
        $block=Read-Cluster $cl
        [Array]::Copy($block,0,$bytes,$i,[Math]::Min(512,$bytes.Length-$i))
        $cl=Get-NextCluster $cl
    }
    if ($cl -lt 0x0ffffff8) { throw "No EOC: $Name" }
    $hash=Get-BytesHash $bytes
    if ($hash -cne (Get-FileHash -LiteralPath $expected.FullName -Algorithm SHA256).Hash) {
        throw "SHA-256 mismatch: $Name"
    }
    "FAT32 active SFN [$Short] attr=0x$('{0:X2}' -f $entry.Attr) size=$($entry.Size) SHA256=$hash"
}
$s=[IO.File]::Open($path,'Open','Read','Read')
try {
    $vbr=Read-Sectors 0
    if ([BitConverter]::ToUInt16($vbr,11) -ne 512 -or $vbr[13] -ne 1 -or
        [BitConverter]::ToUInt16($vbr,14) -ne 32 -or $vbr[16] -ne 1 -or
        [BitConverter]::ToUInt32($vbr,28) -ne 0 -or [BitConverter]::ToUInt32($vbr,32) -ne 262144 -or
        [BitConverter]::ToUInt16($vbr,48) -ne 1 -or [BitConverter]::ToUInt16($vbr,50) -ne 6 -or
        [BitConverter]::ToUInt16($vbr,510) -ne 0xaa55 -or
        (Get-BytesHash $vbr) -cne (Get-BytesHash (Read-Sectors 6))) { throw 'VBR or backup' }
    foreach ($lba in 1,7) {
        $info=Read-Sectors $lba
        if ([BitConverter]::ToUInt32($info,0) -ne 0x41615252 -or
            [BitConverter]::ToUInt32($info,484) -ne 0x61417272 -or
            [BitConverter]::ToUInt16($info,510) -ne 0xaa55) { throw "FSInfo $lba" }
    }
    $boot=[IO.File]::ReadAllBytes("$Guest\diskboot.bin")
    if ($boot.Length -ne 2560) { throw 'Bootstrap length' }
    [Array]::Copy($vbr,3,$boot,3,87)
    if ((Get-BytesHash $boot) -cne (Get-BytesHash ([byte[]]($vbr+(Read-Sectors 8 4))))) {
        throw 'VBR code or second stage mismatch'
    }
    $fatSize=[BitConverter]::ToUInt32($vbr,36)
    if ($fatSize -lt 2048 -or $fatSize -gt 4096) { throw 'FAT length' }
    $fat=Read-Sectors 32 $fatSize
    $heap=32+$fatSize
    $maxCluster=262145-$heap
    $used=[Collections.Generic.HashSet[long]]::new()
    $rootEntries=@(Get-ShortEntries ([BitConverter]::ToUInt32($vbr,44)))
    if ($ProbeRootSfn) {
        if ($ProbeRootSfn.Length -ne 11) { throw 'Probe requires exact 11-byte SFN' }
        $entry=@($rootEntries | Where-Object SFN -CEQ $ProbeRootSfn)
        if ($entry.Count -ne 1 -or ($entry[0].Attr -band 0x18) -or $entry[0].Size -gt 65536) { throw 'Invalid root probe file' }
        $bytes=[byte[]]::new($entry[0].Size)
        $cl=$entry[0].First
        for ($i=0;$i -lt $bytes.Length;$i+=512) {
            $block=Read-Cluster $cl
            [Array]::Copy($block,0,$bytes,$i,[Math]::Min(512,$bytes.Length-$i))
            $cl=Get-NextCluster $cl
        }
        if ($bytes.Length -and $cl -lt 0x0ffffff8) { throw 'Root probe chain too long' }
        "ROOT PROBE HEX=$([BitConverter]::ToString($bytes)) SHA256=$(Get-BytesHash $bytes)"
        return
    }
    if(Test-Path -LiteralPath "$Guest\BOOTX64.EFI" -PathType Leaf){
        $efi=@($rootEntries | Where-Object SFN -CEQ 'EFI        ')
        if($efi.Count -ne 1 -or $efi[0].Attr -ne 0x10){throw 'Invalid EFI directory'}
        $bootDir=@((Get-ShortEntries $efi[0].First) | Where-Object SFN -CEQ 'BOOT       ')
        if($bootDir.Count -ne 1 -or $bootDir[0].Attr -ne 0x10){throw 'Invalid EFI boot directory'}
        Compare-SystemFile 'BOOTX64 EFI' 'BOOTX64.EFI' 0x27 @(Get-ShortEntries $bootDir[0].First)
    }
    $os=@($rootEntries | Where-Object SFN -CEQ 'OS         ')
    if ($os.Count -ne 1 -or $os[0].Attr -ne 0x16) { throw 'Missing, duplicate or unexpected OS directory' }
    $osFiles=@(Get-ShortEntries $os[0].First)
    $cfg=@($osFiles | Where-Object SFN -CEQ 'SETTINGSCFG')
    $configDir=@($osFiles | Where-Object SFN -CEQ 'CONFIGS    ')
    $iconDir=@($osFiles | Where-Object SFN -CEQ 'ICONS      ')
    $hasIcons=Select-String -LiteralPath "$Guest\version.txt" -SimpleMatch 'Icon resources: SVG 1.0' -Quiet
    if($iconDir.Count -ne [int]$hasIcons){throw 'Missing or unexpected icon directory'}
    if($hasIcons){
        if($iconDir[0].Attr -ne 0x14){throw 'Invalid icon directory attributes'}
        $icons=@(Get-ShortEntries $iconDir[0].First)
        $names=@(Get-UiIconNames)
        if($icons.Count -ne $names.Count){throw 'Unexpected icon count'}
        foreach($name in $names){
            $parts=$name.ToUpperInvariant().Split('.')
            Compare-SystemFile ($parts[0].PadRight(8)+$parts[1]) "icons\$name" 0x20 $icons
        }
        'PASS editable SVG icon catalog'
    }
    if ($cfg.Count -gt 1 -or $configDir.Count -gt 1 -or $osFiles.Count -ne (7+$cfg.Count+$configDir.Count+$iconDir.Count)) { throw 'Unexpected system entries' }
    if ($configDir.Count) {
        if ($configDir[0].Attr -ne 0x14 -and $configDir[0].Attr -ne 0x10) { throw 'Invalid OS\CONFIGS directory' }
        $configFiles=@(Get-ShortEntries $configDir[0].First)
        $cfg=@($configFiles | Where-Object SFN -CEQ 'SETTINGSCFG')
        if ($cfg.Count -ne 1 -or $configFiles.Count -notin 1,7,8,9,10) { throw 'Unexpected OS\CONFIGS entries' }
    } elseif (Test-Path -LiteralPath "$Guest\SETTINGS.CFG") { throw 'Missing OS\CONFIGS directory' }
    if ($cfg.Count) {
        if ($cfg[0].Attr -ne 0x20 -or $cfg[0].Size -lt 1 -or $cfg[0].Size -ge 4096) { throw 'Invalid settings entry' }
        $cfgData=[byte[]]::new($cfg[0].Size);$cl=$cfg[0].First
        for($i=0;$i -lt $cfgData.Length;$i+=512){$block=Read-Cluster $cl;[Array]::Copy($block,0,$cfgData,$i,[Math]::Min(512,$cfgData.Length-$i));$cl=Get-NextCluster $cl}
        if ($cl -lt 0x0ffffff8) { throw 'Invalid settings cluster chain' }
        $cfgText=[Text.Encoding]::ASCII.GetString($cfgData,0,$cfg[0].Size)
        if($cfgText -cmatch '\AVersion=2\r?\n') {
            if($configFiles.Count -notin 7,8,9,10){throw 'Missing independent configuration files'}
            $values=@{}
            $rules=@{
                DISPLAY='\AVersion=1\r?\nWidth=\d+\r?\nHeight=\d+\r?\nFormat=[0-2]\r?\n\z';
                MOUSE='\AVersion=1\r?\nMouseSpeed=[12]\r?\n\z';
                KEYBOARD='\AVersion=1\r?\nLayout=US\r?\n\z';
                SYSINFO='\AVersion=1\r?\nMemoryUnit=MiB\r?\n\z';
                OTHER='\AVersion=1\r?\nAccent=[0-2]\r?\nStartGraphics=[01]\r?\n(?:StartupTheme=[01]\r?\n)?(?:EnhancedUI=[01]\r?\n)?\z';
                TASKMGR='\AVersion=1\r?\nRefreshMs=\d+\r?\n\z'
            }
            foreach($name in 'DISPLAY','MOUSE','KEYBOARD','SYSINFO','OTHER','TASKMGR'){
                $short=$name.PadRight(8)+'CFG';$entry=@($configFiles|Where-Object SFN -CEQ $short)
                if($entry.Count -ne 1 -or $entry[0].Attr -ne 0x20 -or $entry[0].Size -lt 1 -or $entry[0].Size -gt 128){throw "Invalid config $name"}
                $block=Read-Cluster $entry[0].First
                if((Get-NextCluster $entry[0].First) -lt 0x0ffffff8){throw "Invalid config chain $name"}
                $part=[Text.Encoding]::ASCII.GetString($block,0,$entry[0].Size)
                if($part -cnotmatch $rules[$name]){throw "Invalid config contents $name"}
                "PROVIDER CONFIG $name.CFG "+($part.Trim() -replace '\r?\n',' ')
                foreach($line in ($part -split '\r?\n')){if($line -match '^(\w+)=(.*)$'){$values[$Matches[1]]=$Matches[2]}}
            }
            if(Test-Path -LiteralPath "$Guest\assoc.cfg"){
                $entry=@($configFiles|Where-Object SFN -CEQ 'ASSOC   CFG')
                if($entry.Count -ne 1 -or $entry[0].Attr -ne 0x20 -or $entry[0].Size -lt 10 -or $entry[0].Size -ge 4096){throw 'Invalid association config entry'}
                $assocData=[byte[]]::new($entry[0].Size);$cl=$entry[0].First
                for($i=0;$i -lt $assocData.Length;$i+=512){$block=Read-Cluster $cl;[Array]::Copy($block,0,$assocData,$i,[Math]::Min(512,$assocData.Length-$i));$cl=Get-NextCluster $cl}
                if($cl -lt 0x0ffffff8){throw 'Invalid association cluster chain'}
                $assocText=[Text.Encoding]::UTF8.GetString($assocData)
                if($assocText -cnotmatch '\AVersion=1\r?\n(?:[.A-Za-z0-9_-]+=[A-Za-z]:\\[^\r\n]+\.[Aa][Pp][Pp]\r?\n)*\z'){throw 'Invalid association config format'}
                "ASSOCIATION CONFIG "+($assocText.Trim() -replace '\r?\n',' ')
            }
            if(Test-Path -LiteralPath "$Guest\apps.cfg"){
                $entry=@($configFiles|Where-Object SFN -CEQ 'APPS    CFG')
                if($entry.Count -ne 1 -or $entry[0].Attr -ne 0x20 -or $entry[0].Size -lt 10 -or $entry[0].Size -ge 8192){throw 'Invalid application registry entry'}
                $data=[byte[]]::new($entry[0].Size);$cl=$entry[0].First
                for($i=0;$i -lt $data.Length;$i+=512){$block=Read-Cluster $cl;[Array]::Copy($block,0,$data,$i,[Math]::Min(512,$data.Length-$i));$cl=Get-NextCluster $cl}
                if($cl -lt 0x0ffffff8){throw 'Invalid application registry cluster chain'}
                $raw=[Text.Encoding]::UTF8.GetString($data)
                if($raw -cnotmatch '\AVersion=1\n(?:[A-Za-z]:\\[^\r\n]+\.[Aa][Pp][Pp]\n)*\z'){throw 'Invalid application registry format'}
                "APPLICATION REGISTRY "+($raw.Trim() -replace '\n',' ')
            }
            if(Test-Path -LiteralPath "$Guest\drivers.cfg"){
                $entry=@($configFiles|Where-Object SFN -CEQ 'DRIVERS CFG')
                if($entry.Count -ne 1 -or $entry[0].Attr -ne 0x20 -or $entry[0].Size -lt 10 -or $entry[0].Size -gt 511){throw 'Invalid driver config entry'}
                $blk=Read-Cluster $entry[0].First
                if((Get-NextCluster $entry[0].First) -lt 0x0ffffff8){throw 'Invalid driver config chain'}
                $raw=[Text.Encoding]::ASCII.GetString($blk,0,$entry[0].Size)
                if($raw -cnotmatch '\AVersion=1\r?\n(?:[A-Z0-9_]{1,8}\.DRV=[01]\r?\n)+\z'){throw 'Invalid driver policy'}
                $expected=@(Get-ModuleSpecs | Where-Object Role -EQ Driver | ForEach-Object Name)
                $names=@($raw -split '\r?\n' | Where-Object {$_ -match '\.DRV='} | ForEach-Object {($_ -split '=')[0]})
                if($names.Count -ne $expected.Count -or (Compare-Object ($names|Sort-Object -Unique) ($expected|Sort-Object -Unique))){throw 'Driver policy catalog mismatch'}
                "DRIVER CONFIG "+($raw.Trim() -replace '\r?\n',' ')
            }
            "SETTINGS CATALOG "+($cfgText.Trim() -replace '\r?\n',' ')
            "SETTINGS CONFIG Version=1 Accent=$($values.Accent) MouseSpeed=$($values.MouseSpeed) StartGraphics=$($values.StartGraphics) Width=$($values.Width) Height=$($values.Height) Format=$($values.Format) "+(($cfgText -replace '\AVersion=2\r?\n','').Trim() -replace '\r?\n',' ')
        } else {
            if ($cfgText -cnotmatch '\AVersion=1\r?\nAccent=[0-2]\r?\nMouseSpeed=[12]\r?\nStartGraphics=[01]\r?\nWidth=\d+\r?\nHeight=\d+\r?\nFormat=[0-2]\r?\n(?:StartupTheme=[01]\r?\n)?(?:EnhancedUI=[01]\r?\n)?(?:\z|\r?\n?\[Section\.)') { throw 'Invalid settings configuration' }
            "SETTINGS CONFIG "+($cfgText.Trim() -replace '\r?\n',' ')
        }
    }
    $kernel=if ($Missing) { 'KERNEL  OFF' } else { 'KERNEL  BIN' }
    Compare-SystemFile $kernel 'kernel.bin' 0x27 $osFiles
    Compare-SystemFile 'VERSION TXT' 'version.txt' 0x25 $osFiles
    $preClipboard=Test-PreClipboardBuild $Guest
    $preClipboardLib=Test-PreClipboardLibBuild $Guest
    $preFileOps=Test-PreFileOpsBuild $Guest
    $modules=@(Get-ModuleSpecs | Where-Object { ($_.Name -cne 'ASSOC.APP' -or (Test-Path -LiteralPath "$Guest\assoc.cfg")) -and
        ($_.Name -cne 'CLIPBRD.APP' -or !$preClipboard) -and
        ($_.Name -cne 'FMTSVG.LIB' -or !(Test-PreSvgBuild $Guest)) -and
        ($_.Name -cne 'UIFX.LIB' -or !(Test-PreUiFxBuild $Guest)) -and
        ($_.Name -cne 'SYSTEM.LIB' -or !(Test-PreSystemLibBuild $Guest)) -and
        ($_.Name -cne 'CLIPBRD.LIB' -or !$preClipboardLib) -and
        ($_.Name -cne 'FILEOPS.APP' -or !$preFileOps) -and ($_.Name -cne 'TRANSFER.APP' -or !(Test-PreTransferBuild $Guest)) -and ($_.Name -cne 'RECYCLE.APP' -or !(Test-PreRecycleBuild $Guest)) -and ($_.Name -cne 'SEARCH.APP' -or !(Test-PreSearchBuild $Guest)) -and ($_.Name -cne 'APPMGR.APP' -or !(Test-PreAppManagerBuild $Guest)) -and ($_.Name -cne 'DEVICES.APP' -or !(Test-PreDeviceBuild $Guest)) })
    # Previous immutable builds installed the same format images in LIBS.
    # Require the nested directory when the current version advertises it.
    $nestedFormats=Select-String -LiteralPath "$Guest\version.txt" -SimpleMatch 'File types folder: LIBS\FileTypes' -Quiet
    if(!$nestedFormats){foreach($item in $modules){if($item.Folder -ceq 'FILETYPES'){$item.Folder='LIBS'}}}
    foreach ($folder in 'DRIVERS','APPS','SYSTEM','TOOLS','LIBS') {
        $entry=@($osFiles | Where-Object SFN -CEQ ($folder.PadRight(11)))
        if ($entry.Count -ne 1 -or $entry[0].Attr -ne 0x14) { throw "Invalid OS\$folder" }
        $children=@(Get-ShortEntries $entry[0].First)
        $expectedModules=@($modules | Where-Object { $_.Folder -ceq $folder })
        if ($folder -ceq 'APPS') {
            $settingsDir=@($children | Where-Object SFN -CEQ 'SETTINGS   ')
            if($settingsDir.Count -ne 1 -or $settingsDir[0].Attr -ne 0x14){throw 'Missing settings provider directory'}
            $providers=@(Get-ShortEntries $settingsDir[0].First);$expectedProviders=@($modules | Where-Object Folder -CEQ SETTINGS)
            if($providers.Count -ne $expectedProviders.Count){throw 'Unexpected settings provider entries'}
            foreach($provider in $expectedProviders){$parts=$provider.Name.Split('.');Compare-SystemFile ($parts[0].PadRight(8)+$parts[1]) $provider.Name 0x25 $providers}
            $children=@($children | Where-Object SFN -CNE 'SETTINGS   ')
        }
        if($folder -ceq 'LIBS' -and $nestedFormats){
            $formatDir=@($children|Where-Object LongName -CEQ 'FileTypes')
            if($formatDir.Count -ne 1 -or $formatDir[0].Attr -ne 0x14){throw 'Invalid OS\Libs\FileTypes directory'}
            $formats=@(Get-ShortEntries $formatDir[0].First)
            $expectedFormats=@($modules|Where-Object Folder -CEQ FILETYPES)
            if($formats.Count -ne $expectedFormats.Count){throw 'Unexpected FileTypes entries'}
            foreach($item in $expectedFormats){
                $parts=$item.Name.Split('.')
                Compare-SystemFile ($parts[0].PadRight(8)+$parts[1]) $item.Name 0x25 $formats
            }
            $children=@($children|Where-Object SFN -CNE $formatDir[0].SFN)
            'PASS OS\Libs\FileTypes long name, system attributes and format library contents'
        }
        if ($children.Count -ne $expectedModules.Count) { throw "Unexpected OS\$folder entries" }
        foreach ($item in $expectedModules) {
            $parts=$item.Name.Split('.')
            $short=$parts[0].PadRight(8)+$parts[1]
            if ($NoManager -and $item.Name -ceq 'FILES.APP') { $short='FILES   OFF' }
            if ($NoDisplay -and $item.Name -ceq 'DISPLAY.APP') { $short='DISPLAY OFF' }
            if ($NoWm -and $item.Name -ceq 'WINMGR.APP') { $short='WINMGR  OFF' }
            if ($NoEditor -and $item.Name -ceq 'EDITOR.APP') { $short='EDITOR  OFF' }
            if ($NoConio -and $item.Name -ceq 'CONIO.LIB') { $short='CONIO   OFF' }
            if ($NoTui -and $item.Name -ceq 'TUI.LIB') { $short='TUI     OFF' }
            Compare-SystemFile $short $item.Name 0x25 $children
        }
    }
    "PASS independent system volume, missing kernel=$([bool]$Missing) missing manager=$([bool]$NoManager) missing editor=$([bool]$NoEditor) missing conio=$([bool]$NoConio) missing tui=$([bool]$NoTui)"
} finally { $s.Dispose() }


