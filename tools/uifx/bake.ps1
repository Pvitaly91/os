[CmdletBinding()]
param(
    [string]$Dependencies,
    [string]$FreeTypeDll,
    [string]$Font = 'C:\Windows\Fonts\DejaVuSansMono.ttf',
    [switch]$Fetch,
    [switch]$Update
)
$ErrorActionPreference='Stop'
$root=Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if(!$Dependencies){$Dependencies=Join-Path $root 'build\fx-deps'}
if(!$FreeTypeDll){$FreeTypeDll=Join-Path $root '.tools\qemu\libfreetype-6.dll'}
$FreeTypeDll=(Resolve-Path -LiteralPath $FreeTypeDll).Path
$Font=(Resolve-Path -LiteralPath $Font).Path
if((Get-FileHash $Font).Hash -ne 'B4A6C3E4FAAB8773F4FF761D56451646409F29ABEDD68F05D38C2DF667D3C582'){throw 'Unexpected DejaVuSansMono.ttf'}
if((Get-FileHash $FreeTypeDll).Hash -ne 'C890A2B7CB1465B1B221124276E2E62F3930352FF6103E8F165FC184D68B989F'){throw 'Unexpected FreeType DLL'}
$required=@(
    @('sammycage/plutovg', 'e37550c3e921957a62b369d9315897c5695ab050'),
    @('sammycage/plutosvg','fd8a080b3d0bccc41f1ae708d3785e7f08398a58'),
    @('warrenm/AHEasing', '82d85f7183e207bf4405d427a723a8a85406ddf4')
)
if($Fetch){
    [void][IO.Directory]::CreateDirectory($Dependencies)
    foreach($pin in $required){
        $repo,$rev=$pin
        $dst=Join-Path $Dependencies $repo.Split('/')[1]
        if(!(Test-Path -LiteralPath $dst)){
            & git clone --no-checkout "https://github.com/$repo.git" $dst
            if($LASTEXITCODE){throw "Cannot fetch $repo"}
            & git -C $dst checkout --detach $rev
            if($LASTEXITCODE){throw "Cannot checkout $repo"}
        }
        if((& git -C $dst rev-parse HEAD) -ne $rev -or (& git -C $dst status --porcelain)){throw "Unexpected state in $dst"}
    }
}
$Dependencies=(Resolve-Path -LiteralPath $Dependencies).Path
# Verify source bytes even for offline checkouts. Windows Git may convert LF to CRLF.
$hash=[Security.Cryptography.SHA256]::Create()
try{
    foreach($line in (Get-Content -LiteralPath "$PSScriptRoot\dependencies.sha256")){
        if($line -notmatch '^([a-f0-9]{64})  ([a-z0-9_./-]+)$'){throw 'Invalid source manifest'}
        $path=Join-Path $Dependencies $Matches[2]
        $bytes=[Text.Encoding]::UTF8.GetBytes([IO.File]::ReadAllText($path).Replace("`r`n","`n"))
        $actual=[BitConverter]::ToString($hash.ComputeHash($bytes)).Replace('-','')
        if($actual -ne $Matches[1]){throw "Unexpected source contents in $path"}
    }
} finally {$hash.Dispose()}
$vg=Join-Path $Dependencies 'plutovg'
$svg=Join-Path $Dependencies 'plutosvg'
$ah=Join-Path $Dependencies 'AHEasing\AHEasing'
$out=Join-Path $root 'build\ui-bake'
[void][IO.Directory]::CreateDirectory($out)
$target=Join-Path $root 'src\graphics\uifx_assets.h'
$vswhere=Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs=& $vswhere -latest -products * -version '[17.0,18.0)' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if(!$vs){throw 'Visual Studio 2022 C++ tools required'}
$vc=(Get-ChildItem "$vs\VC\Tools\MSVC" -Directory | Sort-Object {[version]$_.Name} -Descending | Select-Object -First 1).FullName
$sdk=Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10'
$version=(Get-ChildItem "$sdk\Include" -Directory | Sort-Object {[version]$_.Name} -Descending | Select-Object -First 1).Name
$include=$env:INCLUDE
$lib=$env:LIB
Push-Location $out
try{
    $env:INCLUDE="$vc\include;$sdk\Include\$version\ucrt;$sdk\Include\$version\shared;$sdk\Include\$version\um"
    $env:LIB="$vc\lib\x64;$sdk\Lib\$version\ucrt\x64;$sdk\Lib\$version\um\x64"
    $sources=@(Get-ChildItem "$vg\source\plutovg-*.c" -File | Sort-Object Name | Select-Object -ExpandProperty FullName)
    if($sources.Count -ne 11){throw 'Check pinned PlutoVG sources'}
    & "$vc\bin\Hostx64\x64\cl.exe" /nologo /std:c11 /O2 /MT /utf-8 /D_CRT_SECURE_NO_WARNINGS /D_USE_MATH_DEFINES /DUIFX_FT_DLL /DPLUTOVG_BUILD_STATIC /DPLUTOSVG_BUILD_STATIC /DPLUTOVG_DISABLE_IMAGE_WRITE /DPLUTOVG_DISABLE_FONT_FACE_CACHE_LOAD "/I$vg\include" "/I$vg\source" "/I$svg\source" "/I$ah" "/Fe:$out\bake.exe" "$PSScriptRoot\bake.c" "$ah\easing.c" "$svg\source\plutosvg.c" @sources
    if($LASTEXITCODE){throw 'UIFX host tool failed to compile'}
    Set-Location $PSScriptRoot
    foreach($name in @('first.h','repeat.h')){
        & "$out\bake.exe" $Font "$out\$name" $FreeTypeDll
        if($LASTEXITCODE){throw 'UIFX bake failed'}
    }
    $digest=(Get-FileHash "$out\first.h").Hash
    if((Get-FileHash "$out\repeat.h").Hash -ne $digest){throw 'UIFX regeneration is not deterministic'}
    if($Update){Copy-Item -LiteralPath "$out\first.h" -Destination $target}
    if((Get-FileHash -LiteralPath $target).Hash -ne $digest){throw 'Committed atlas mismatch. Use -Update for intentional changes.'}
    Write-Host "PASS UIFX two bakes + checked-in header SHA256=$digest"
} finally {
    $env:INCLUDE=$include
    $env:LIB=$lib
    Pop-Location
}
