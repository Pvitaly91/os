# The same finite registry is compiled into the kernel and host tools.
function Get-ModuleSpecs {
    $seen=@{}
    foreach ($line in Get-Content -LiteralPath "$PSScriptRoot\..\src\core\modules.def") {
        if ($line -match '^\s*(//.*)?$') { continue }
        if ($line -cnotmatch '^OS_MODULE\((\d+), (\w+), "([A-Z0-9]{1,8}\.(?:DRV|APP|LIB))", (Driver|Program|Panel|Library), (0x[0-9a-f]+), (DRIVERS|LIBS|APPS|SYSTEM|TOOLS|SETTINGS|FILETYPES)\)$') {
            throw "Bad module declaration: $line"
        }
        $name=$Matches[3]
        $role=$Matches[4]
        $address=$Matches[5]
        $folder=$Matches[6]
        if (($role -eq 'Driver' -and $folder -cne 'DRIVERS') -or ($role -eq 'Library' -and $folder -notin 'LIBS','FILETYPES') -or ($role -in 'Program','Panel' -and $folder -notin 'APPS','SYSTEM','TOOLS','SETTINGS')) { throw "Invalid install folder: $name / $folder" }
        if ($seen.ContainsKey($name)) { throw "Duplicate module $name" }
        $seen[$name]=$true
        $stem=[IO.Path]::GetFileNameWithoutExtension($name).ToLowerInvariant()
        if ($name -ceq 'FILES.APP') { $stem='manager' }
        $entry=if ($role -eq 'Driver') { 'driver_main' } elseif ($role -eq 'Panel') { 'panel_main' } elseif ($role -eq 'Library') { "$($stem)_main" } else { 'app_main' }
        $source=if ($role -eq 'Driver') { "platform/x86/drivers/$stem.c" } elseif ($role -eq 'Library') { "src/libs/$stem.c" } else { "src/apps/$stem.cpp" }
        if ($name -ceq 'SYSTEM.LIB') { $source='src/libs/system_lib.cpp'; $stem='system_lib'; $entry='system_main' }
        if ($name -ceq 'FORMAT.LIB' -or $name -cmatch '^FMT(TXT|BMP|PNG|JPEG|SVG)\.LIB$') {
            if ($name -cne 'FORMAT.LIB') { $stem='format_'+$stem.Substring(3) }
            $source="src/libs/$stem.cpp"
            $entry="$($stem)_main"
        }
        if ($name -ceq 'GUI.LIB') { $source='src/libs/gui.cpp' }
        if ($name -ceq 'CLIPBRD.LIB') { $source='src/libs/clipbrd_lib.cpp'; $stem='clipbrd_lib'; $entry='clipbrd_main' }
        [pscustomobject]@{ Name=$name; Role=$role; Folder=$folder; Base=$address; Stem=$stem; Source=$source; Entry=$entry }
    }
    if (!$seen.Count) { throw 'Empty module registry' }
}

# Published pre-clipboard images remain usable for baseline comparisons.
# Never make the new module optional while creating a new manifest.
function Test-PreModuleBuild([string]$Guest,[string]$Name,[int]$Abi) {
    $manifest=Join-Path (Split-Path -Parent $Guest) 'artifacts.sha256'
    $version=Join-Path $Guest 'version.txt'
    if (!(Test-Path -LiteralPath $manifest -PathType Leaf) -or
        !(Test-Path -LiteralPath $version -PathType Leaf)) { return $false }
    $match=[regex]::Match([IO.File]::ReadAllText($version),'(?i)syscall ABI (\d+)')
    return $match.Success -and [int]$match.Groups[1].Value -lt $Abi -and
        !(Select-String -LiteralPath $manifest -Pattern ('  guest\\'+[regex]::Escape($Name)+'$') -Quiet) -and
        !(Test-Path -LiteralPath (Join-Path $Guest $Name))
}
# Old immutable manifests did not advertise SYSTEM.LIB. A new manifest with
# the API marker must contain it (absence is a build integrity failure).
function Test-PreUiFxBuild([string]$Guest) {
    $manifest=Join-Path (Split-Path -Parent $Guest) 'artifacts.sha256'
    $version=Join-Path $Guest 'version.txt'
    return (Test-Path -LiteralPath $manifest -PathType Leaf) -and (Test-Path -LiteralPath $version -PathType Leaf) -and
        !(Select-String -LiteralPath $version -Pattern '^Optional renderer: UIFX' -Quiet) -and
        !(Select-String -LiteralPath $manifest -SimpleMatch '  guest\UIFX.LIB' -Quiet) -and
        !(Test-Path -LiteralPath (Join-Path $Guest 'UIFX.LIB'))
}
function Test-PreSystemLibBuild([string]$Guest) {
    $manifest=Join-Path (Split-Path -Parent $Guest) 'artifacts.sha256'
    $version=Join-Path $Guest 'version.txt'
    return (Test-Path -LiteralPath $manifest -PathType Leaf) -and (Test-Path -LiteralPath $version -PathType Leaf) -and
        !(Select-String -LiteralPath $version -Pattern '^Unified System API:' -Quiet) -and
        !(Select-String -LiteralPath $manifest -Pattern '  guest\\SYSTEM\.LIB$' -Quiet) -and
        !(Test-Path -LiteralPath (Join-Path $Guest 'SYSTEM.LIB'))
}
function Test-PreClipboardBuild([string]$Guest) { Test-PreModuleBuild $Guest 'CLIPBRD.APP' 25 }
function Test-PreClipboardLibBuild([string]$Guest) { Test-PreModuleBuild $Guest 'CLIPBRD.LIB' 26 }

function Test-PreFileOpsBuild([string]$Guest) { Test-PreModuleBuild $Guest 'FILEOPS.APP' 27 }
function Test-PreRecycleBuild([string]$Guest) {
    $manifest=Join-Path (Split-Path -Parent $Guest) 'artifacts.sha256'
    $version=Join-Path $Guest 'version.txt'
    if(!(Test-Path -LiteralPath $manifest) -or !(Test-Path -LiteralPath $version)){return $false}
    return !(Select-String -LiteralPath $version -Pattern 'Recycle Bin Manager: 1.0' -Quiet) -and
        !(Select-String -LiteralPath $manifest -Pattern '  guest\\RECYCLE\.APP$' -Quiet) -and
        !(Test-Path -LiteralPath (Join-Path $Guest 'RECYCLE.APP'))
}
function Test-PreTransferBuild([string]$Guest) {
    $manifest=Join-Path (Split-Path -Parent $Guest) 'artifacts.sha256'
    $version=Join-Path $Guest 'version.txt'
    return (Test-Path -LiteralPath $manifest) -and (Test-Path -LiteralPath $version) -and
        !(Select-String -LiteralPath $version -Pattern '^File Transfer Manager:' -Quiet) -and
        !(Select-String -LiteralPath $manifest -Pattern '  guest\\TRANSFER\.APP$' -Quiet) -and
        !(Test-Path -LiteralPath (Join-Path $Guest 'TRANSFER.APP'))
}

function Test-PreSearchBuild([string]$Guest) {
    $manifest=Join-Path (Split-Path -Parent $Guest) 'artifacts.sha256'
    $version=Join-Path $Guest 'version.txt'
    return (Test-Path -LiteralPath $manifest) -and (Test-Path -LiteralPath $version) -and
        !(Select-String -LiteralPath $version -Pattern '^File Search API:' -Quiet) -and
        !(Select-String -LiteralPath $manifest -Pattern '  guest\\SEARCH\.APP$' -Quiet) -and
        !(Test-Path -LiteralPath (Join-Path $Guest 'SEARCH.APP'))
}
function Test-PreAppManagerBuild([string]$Guest) {
    $manifest=Join-Path (Split-Path -Parent $Guest) 'artifacts.sha256'
    $version=Join-Path $Guest 'version.txt'
    return (Test-Path -LiteralPath $manifest) -and (Test-Path -LiteralPath $version) -and
        !(Select-String -LiteralPath $version -Pattern '^Application Registry:' -Quiet) -and
        !(Select-String -LiteralPath $manifest -Pattern '  guest\\APPMGR\.APP$' -Quiet) -and
        !(Test-Path -LiteralPath (Join-Path $Guest 'APPMGR.APP'))
}

function Test-PreDeviceBuild([string]$Guest) { Test-PreModuleBuild $Guest 'DEVICES.APP' 29 }

# Preserve published pre-UHCI builds for regression comparisons; new images
# must contain the driver and manifest entry.
function Test-PreUhciBuild([string]$Guest) {
    $manifest=Join-Path (Split-Path -Parent $Guest) 'artifacts.sha256'
    $version=Join-Path $Guest 'version.txt'
    return (Test-Path -LiteralPath $manifest) -and (Test-Path -LiteralPath $version) -and
        !(Select-String -LiteralPath $version -Pattern '^UHCI Driver:' -Quiet) -and
        !(Select-String -LiteralPath $manifest -Pattern '  guest\\UHCI\.DRV$' -Quiet) -and
        !(Test-Path -LiteralPath (Join-Path $Guest 'UHCI.DRV'))
}
function Test-PreOhciBuild([string]$Guest) {
    $manifest=Join-Path (Split-Path -Parent $Guest) 'artifacts.sha256'
    $version=Join-Path $Guest 'version.txt'
    return (Test-Path -LiteralPath $manifest) -and (Test-Path -LiteralPath $version) -and
        !(Select-String -LiteralPath $version -Pattern '^OHCI Driver:' -Quiet) -and
        !(Select-String -LiteralPath $manifest -Pattern '  guest\\OHCI\.DRV$' -Quiet) -and
        !(Test-Path -LiteralPath (Join-Path $Guest 'OHCI.DRV'))
}
function Test-PreEhciBuild([string]$Guest) {
    $manifest=Join-Path (Split-Path -Parent $Guest) 'artifacts.sha256'
    $version=Join-Path $Guest 'version.txt'
    return (Test-Path -LiteralPath $manifest) -and (Test-Path -LiteralPath $version) -and
        !(Select-String -LiteralPath $version -Pattern '^EHCI Driver:' -Quiet) -and
        !(Select-String -LiteralPath $manifest -Pattern '  guest\\EHCI\.DRV$' -Quiet) -and
        !(Test-Path -LiteralPath (Join-Path $Guest 'EHCI.DRV'))
}
function Test-PreXhciBuild([string]$Guest) {
    $manifest=Join-Path (Split-Path -Parent $Guest) 'artifacts.sha256'
    $version=Join-Path $Guest 'version.txt'
    return (Test-Path -LiteralPath $manifest) -and (Test-Path -LiteralPath $version) -and
        !(Select-String -LiteralPath $version -Pattern '^xHCI Driver:' -Quiet) -and
        !(Select-String -LiteralPath $manifest -Pattern '  guest\\XHCI\.DRV$' -Quiet) -and
        !(Test-Path -LiteralPath (Join-Path $Guest 'XHCI.DRV'))
}

function Get-UiIconNames {
    $seen=@{}
    foreach($line in Get-Content -LiteralPath "$PSScriptRoot\..\src\core\ui_icons.def"){
        if($line -cnotmatch '^UI_ICON\([A-Z]+, "([a-z]{1,8}\.svg)"\)$'){throw "Bad SVG registry: $line"}
        $name=$Matches[1]
        if($seen.ContainsKey($name)){throw "Duplicate SVG: $name"}
        $seen[$name]=$true
        $name
    }
}

# Older immutable builds predate the SVG image handler.
function Test-PreSvgBuild([string]$Guest) {
    $manifest=Join-Path (Split-Path -Parent $Guest) 'artifacts.sha256'
    $version=Join-Path $Guest 'version.txt'
    return (Test-Path -LiteralPath $manifest -PathType Leaf) -and (Test-Path -LiteralPath $version -PathType Leaf) -and
        !(Select-String -LiteralPath $version -SimpleMatch 'Image format: SVG 1.0' -Quiet) -and
        !(Select-String -LiteralPath $manifest -SimpleMatch '  guest\FMTSVG.LIB' -Quiet) -and
        !(Test-Path -LiteralPath (Join-Path $Guest 'FMTSVG.LIB'))
}
