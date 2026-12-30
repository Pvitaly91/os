param([Parameter(Mandatory=$true)][string]$IsoPath,[Parameter(Mandatory=$true)][string]$OutputImage)
$ErrorActionPreference='Stop'
$root=Split-Path -Parent $PSScriptRoot
. "$PSScriptRoot\system.ps1"
$iso=(Resolve-Path -LiteralPath $IsoPath -ErrorAction Stop).ProviderPath
Assert-PlainPath $iso $false
if([IO.Path]::GetExtension($iso) -ine '.iso'){throw 'Expected an ISO file'}
$parent=(Resolve-Path -LiteralPath (Split-Path -Parent $OutputImage) -ErrorAction Stop).ProviderPath
Assert-PlainPath $parent $true
$out=Join-Path $parent ([IO.Path]::GetFileName($OutputImage))
if(Test-Path -LiteralPath $out){throw 'Refusing to overwrite an existing image'}
# Confirm this really is an ISO9660 volume descriptor (not an arbitrary archive).
$stream=[IO.File]::OpenRead($iso)
try {
    $header=[byte[]]::new(7);$stream.Position=16*2048
    if($stream.Read($header,0,7) -ne 7 -or [Text.Encoding]::ASCII.GetString($header,1,5) -cne 'CD001'){throw 'ISO9660 image required'}
} finally {$stream.Dispose()}
$tar=(Get-Command tar.exe -CommandType Application -ErrorAction Stop).Source
$listing=@(& $tar -tf $iso)
if($LASTEXITCODE){throw 'Cannot list ISO files'}
foreach($name in $listing){
    if($name -match '(^/|\\|:|(^|/)\.\.(/|$)|[\x00-\x1f])'){throw 'Unsafe ISO entry path'}
}
$toolRoot=Join-Path $root 'build\usb-import-tool'
[void][IO.Directory]::CreateDirectory($toolRoot)
$vswhere=Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs=& $vswhere -latest -products '*' -version '[17.0,18.0)' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if(!$vs){throw 'Visual Studio C++ toolchain required to build the USB import tool'}
$cmake=Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
if(!(Test-Path -LiteralPath $cmake)){$cmake=(Get-Command cmake.exe -ErrorAction Stop).Source}
& $cmake -S $root -B $toolRoot -G 'Visual Studio 17 2022' -A x64 -DBUILD_TESTING=OFF | Out-Host
if($LASTEXITCODE){throw 'USB tool configuration failed'}
& $cmake --build $toolRoot --config Release --target mkusb -- /m:1 /nr:false | Out-Host
if($LASTEXITCODE){throw 'USB tool build failed'}
$stage=Join-Path $parent ('iso-stage-'+[Guid]::NewGuid().ToString('N'))
[void][IO.Directory]::CreateDirectory($stage)
try {
    # bsdtar's default secure extraction rejects escaping paths/symlinks.
    & $tar -xf $iso -C $stage --no-same-owner --no-same-permissions
    if($LASTEXITCODE){throw 'ISO extraction failed'}
    foreach($item in Get-ChildItem -LiteralPath $stage -Force -Recurse){
        if($item.Attributes -band [IO.FileAttributes]::ReparsePoint){throw 'ISO contains a link or reparse point'}
    }
    & "$toolRoot\Release\mkusb.exe" $stage $out | Out-Host
    if($LASTEXITCODE){throw 'USB image creation or verification failed; do not attach partial image'}
    Assert-PlainPath $out $false
    Write-Host "USB image ready: $out"
} finally {
    $resolved=(Resolve-Path -LiteralPath $stage).ProviderPath
    if($resolved.StartsWith($parent+[IO.Path]::DirectorySeparatorChar,[StringComparison]::OrdinalIgnoreCase) -and
       (Split-Path -Leaf $resolved) -match '^iso-stage-[0-9a-f]{32}$'){
        Remove-Item -LiteralPath $resolved -Recurse -Force
    }
}
