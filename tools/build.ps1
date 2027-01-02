param([switch]$HostOnly, [switch]$Test32, [switch]$GuestOnly, [switch]$IdeTrace,[switch]$UsbDiagnostics,[string]$BuildRoot,[switch]$UiMetrics)
$ErrorActionPreference = 'Stop'
function Run-Tool([string]$exe, [string[]]$arguments) {
    & $exe @arguments
    if ($LASTEXITCODE -ne 0) { throw "$exe exited with $LASTEXITCODE" }
}
$root = Split-Path -Parent $PSScriptRoot
. "$PSScriptRoot\system.ps1"
if ($UsbDiagnostics -and (!$GuestOnly -or !$BuildRoot)) { throw 'UsbDiagnostics requires GuestOnly and a separate explicit BuildRoot' }
if ($GuestOnly -and ($HostOnly -or $Test32)) { throw 'GuestOnly requires an existing host build' }
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (!(Test-Path -LiteralPath $vswhere)) { throw 'Visual Studio 2022 with Desktop development with C++ required' }
$vs = & $vswhere -latest -products * -version '[17.0,18.0)' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$vs) { throw 'MSVC v143 x86/x64 tools missing' }
$cmake = Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
if (!(Test-Path -LiteralPath $cmake)) { $cmake = (Get-Command cmake.exe -ErrorAction Stop).Source }
$ctest = Join-Path (Split-Path $cmake) 'ctest.exe'
Push-Location $root
try {
    if ($BuildRoot) {
        $parent=(Resolve-Path -LiteralPath $BuildRoot -ErrorAction Stop).ProviderPath
    } else {
        $parent="$root\build"
        if (!(Test-Path -LiteralPath $parent)) { New-Item -ItemType Directory $parent | Out-Null }
    }
    Assert-PlainPath $parent $true
    $id=[Guid]::NewGuid().ToString('N').Substring(0,12)
    $rel=if ($BuildRoot) { (Join-Path $parent "system-$id").Replace('\','/') } else { "build/system-$id" }
    $build=(New-Item -ItemType Directory -Path $rel).FullName
    Write-Host "New output: $build"
    if (!$GuestOnly) {
        $archs = @('x64')
        if ($Test32) { $archs += 'Win32' }
        foreach ($arch in $archs) {
            Run-Tool $cmake @('-S','.','-B',"$rel/$arch",'-G','Visual Studio 17 2022','-A',$arch,'-DBUILD_TESTING=ON')
            Run-Tool $cmake @('--build',"$rel/$arch",'--config','Release','--','/m:1','/nr:false')
            Run-Tool $ctest @('--test-dir',"$rel/$arch",'-C','Release','--output-on-failure')
        }
        [IO.File]::WriteAllText("$build\modules-host-layout3.ok",'OS-MODULES-v38-svg1')
    } else {
        $previous=Find-SystemBuild $root 'modules-host-layout3.ok' $BuildRoot
        if (!$previous -and $BuildRoot) { $previous=Find-SystemBuild $root 'modules-host-layout3.ok' }
        if (!$previous -or [IO.File]::ReadAllText("$previous\modules-host-layout3.ok") -cne 'OS-MODULES-v38-svg1') {
            throw 'Run a full system build first to obtain the FileTypes-aware image and verification tools.'
        }
        foreach ($name in 'Release\mkiso.exe','Release\mkimages.exe','tests\Release\fs_checks.exe','tests\Release\exfat_check.exe') {
            $target="$build\x64\$name"
            [void][IO.Directory]::CreateDirectory((Split-Path -Parent $target))
            [IO.File]::Copy("$previous\x64\$name",$target,$false)
        }
    }
    if ($HostOnly) { return }
    $toolset = Get-ChildItem "$vs\VC\Tools\MSVC" -Directory | Where-Object {
        Test-Path -LiteralPath "$($_.FullName)\bin\Hostx64\x86\ml.exe"
    } | Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1
    if (!$toolset) { throw 'x86 assembler not found' }
    $bin = Join-Path $toolset.FullName 'bin\Hostx64\x86'
    $out = "$rel/guest"
    New-Item -ItemType Directory -Path $out -Force | Out-Null
    $flags = @('/nologo','/c','/X','/U_WIN32','/GS-','/Gs262144','/Zl','/O1','/Oi-',
               '/arch:IA32','/utf-8','/Iplatform/x86/include','/Iplatform/x86',
               '/Isrc','/Ithird_party/fatfs',"/Fo$out/")
    $c = @('third_party/fatfs/ff.c','third_party/fatfs/ffunicode.c','src/storage/diskio.c','src/storage/block_io.c','src/storage/metadata_lock.c','src/storage/wal3.c',
           'platform/x86/ata.c','platform/x86/machine.c','platform/x86/runtime.c','src/libs/gdi_backend.c')
    $cpp = @('src/fs/files.cpp','src/fs/path.cpp','src/fs/fat.cpp','src/core/session.cpp','src/core/memory.cpp','src/core/hal.cpp','src/core/kernel_boot.cpp','platform/x86/boot_info.cpp','platform/x86/clock_runtime.cpp','platform/x86/physical.cpp','platform/x86/kernel.cpp','src/libs/gui_backend.cpp')
    $cpp+='src/storage/partition.cpp'
    $modules=@(Get-ModuleSpecs)
    $cpp+='platform/x86/interrupts.cpp','platform/x86/apic_runtime.cpp','platform/x86/smp_runtime.cpp','platform/x86/device_runtime.cpp','platform/x86/ahci.cpp','platform/x86/nvme.cpp','platform/x86/power_runtime.cpp'
    $cpp+='platform/x86/task_runtime.cpp'
    $cpp+='platform/x86/virtual.cpp'
    $cpp+='platform/x86/syscalls.cpp'
    $cpp+='platform/x86/window_runtime.cpp','platform/x86/surface_runtime.cpp'
    $cpp+='platform/x86/document_runtime.cpp'
    $cpp+='platform/x86/ipc_runtime.cpp'
    $cpp+='platform/x86/shared_runtime.cpp'
    $cpp+='platform/x86/sync_runtime.cpp'
    $cpp+='platform/x86/application_runtime.cpp'
    $cpp+='platform/x86/library_runtime.cpp'
    $driverSources=@('platform/x86/font.c','src/graphics/raster.c','src/graphics/console.c') + @($modules | Where-Object Role -EQ Driver | ForEach-Object Source)
    $librarySources=@($modules | Where-Object { $_.Role -eq 'Library' -and $_.Source -like '*.c' } | ForEach-Object Source)
    $appSources=@($modules | Where-Object { $_.Source -like '*.cpp' } | ForEach-Object Source)
    if ($UiMetrics) { $flags += '/DOS_UI_METRICS' }
    if ($UsbDiagnostics) { $flags += '/DOS_USB_TRANSFER_DIAGNOSTICS' }
    if ($IdeTrace) {
        $flags += '/DOS_IDE_TRACE'
        $c += 'platform/x86/ide_trace.c'
    }
    Run-Tool "$bin\ml.exe" @('/nologo','/c','/coff','/Iplatform/x86',"/Fo$out/boot.obj",'platform/x86/boot.asm')
    Run-Tool "$bin\ml.exe" @('/nologo','/c','/coff','/Iplatform/x86',"/Fo$out/diskboot.obj",'platform/x86/diskboot.asm')
    Run-Tool "$bin\ml.exe" @('/nologo','/c','/coff',"/Fo$out/isr.obj",'platform/x86/isr.asm')
    Run-Tool "$bin\ml.exe" @('/nologo','/c','/coff',"/Fo$out/context.obj",'platform/x86/context.asm')
    Run-Tool "$bin\ml.exe" @('/nologo','/c','/coff',"/Fo$out/smp_start.obj",'platform/x86/smp_start.asm')
    # Keep the freestanding runtime helpers non-LTCG; MSVC cannot handle its
    # own memcpy/memset/_aulldiv implementations as whole-program IR.
    Run-Tool "$bin\cl.exe" ($flags + @('/Ob1','/std:c11','/GL','/Gw') + @($c | Where-Object {$_ -ne 'platform/x86/runtime.c'}))
    Run-Tool "$bin\cl.exe" ($flags + @('/std:c11','platform/x86/runtime.c') + $driverSources)
    # Only the freestanding library needs the compiler-provided variadic header.
    Run-Tool "$bin\cl.exe" ($flags + @('/std:c11',"/I$($toolset.FullName)/include") + $librarySources)
    # The boot loader reserves the actual kernel span above 1 MiB.
# Prefer explicit inline functions over automatic expansion in kernel C++.
Run-Tool "$bin\cl.exe" ($flags + @('/Ob1','/Oi','/GR-','/EHs-c-','/std:c++17','/DOS_KERNEL_GUI','/GL','/Gw') + $cpp)
    Run-Tool "$bin\cl.exe" ($flags + @('/GR-','/EHs-c-','/std:c++17','/DOS_KERNEL_GUI') + @($appSources | Where-Object {$_ -notmatch "apps/(manager|editor|desktop|shell|settings|taskbar|dispcfg|mouse|keyboard|sysinfo|other|taskmgr|assoc)\.cpp$"}))
    Run-Tool "$bin\cl.exe" ($flags + @('/GR-','/EHs-c-','/std:c++17','/DOS_USER_DOCUMENT','src/apps/editor.cpp','src/apps/desktop.cpp','src/apps/shell.cpp','src/apps/settings.cpp','src/apps/document_api.cpp') + @($modules | Where-Object Folder -EQ SETTINGS | ForEach-Object Source))
    Run-Tool "$bin\cl.exe" ($flags + @('/GR-','/EHs-c-','/std:c++17','/DOS_USER_PANEL','src/apps/taskbar.cpp'))
    # Optimize the combined Files client and retained UI for the fixed program window.
    Run-Tool "$bin\cl.exe" ($flags + @('/GR-','/EHs-c-','/std:c++17','/DOS_USER_DOCUMENT','/GL','/Gw','/Ob1','src/apps/manager.cpp'))
    # User applications are built independently of the system-module registry.
    Run-Tool "$bin\cl.exe" ($flags + @('/GR-','/EHs-c-','/std:c++17','src/user/photo.cpp'))
    Run-Tool "$bin\link.exe" @('/nologo','/nodefaultlib','/entry:app_main','/fixed:no','/base:0x1000000',
        '/subsystem:native','/safeseh:no','/incremental:no','/opt:ref','/opt:icf',"/map:$out/photo.map","/out:$out/photo.exe",
        "$out/photo.obj","$out/path.obj","$out/runtime.obj")
    $photoTypes=foreach ($line in Get-Content -LiteralPath "$root\src\core\format_images.def") {
        if ($line -match '^\s*(//.*)?$') { continue }
        if ($line -cnotmatch '^OS_IMAGE_FORMAT\(\w+, \w+, "[^"]+", "([a-z0-9;]+)"\)$') { throw "Invalid image registration: $line" }
        $Matches[1]
    }
    Run-Tool "$build\x64\Release\mkiso.exe" @('user-app',"$out/photo.exe","$out/PHOTO.APP","Photo Viewer","11","1.0","OS",($photoTypes -join ';'))
    foreach($name in 'Lake.bmp','Mountain-lake.png','Wildflowers.jpg') {
        Copy-Item -LiteralPath "$root\assets\demo-photos\$name" -Destination "$build\guest\$name"
    }
    $objects = foreach ($source in ($c + $cpp)) { "$out/$([IO.Path]::GetFileNameWithoutExtension($source)).obj" }
    # Place kernel constants after code to avoid an extra 4 KiB alignment gap.
    Run-Tool "$bin\link.exe" (@('/nologo','/nodefaultlib','/entry:start','/fixed','/base:0x100000','/merge:.rdata=.text',
             '/subsystem:native','/safeseh:no','/incremental:no','/opt:ref','/opt:icf','/EMITVOLATILEMETADATA:NO','/LTCG',
             "/map:$out/kernel.map","/out:$out/kernel.exe","$out/isr.obj","$out/context.obj","$out/smp_start.obj") + $objects)
    Run-Tool "$build\x64\Release\mkiso.exe" @("$out/boot.obj","$out/kernel.exe","$out/os.iso",
        "$out/diskboot.obj","$out/diskboot.bin","$out/kernel.bin")
    $efiBin=Join-Path $toolset.FullName 'bin\Hostx64\x64'
    Run-Tool "$efiBin\ml64.exe" @('/nologo','/c',"/Fo$out/efi-transition.obj",'platform/uefi/transition.asm')
    Run-Tool "$efiBin\cl.exe" @('/nologo','/c','/GS-','/Zl','/O1','/Oi-','/Gs262144','/std:c11','/X','/Iplatform/x86/include','/Isrc',"/Fo$out/efi-loader.obj",'platform/uefi/loader.c')
    Run-Tool "$efiBin\link.exe" @('/nologo','/nodefaultlib','/entry:efi_main','/subsystem:efi_application','/machine:x64','/fixed:no','/incremental:no','/opt:ref',"/out:$out/BOOTX64.EFI","$out/efi-loader.obj","$out/efi-transition.obj")
    foreach ($spec in $modules) {
        $stem=$spec.Stem
        $inputs=@("$out/$stem.obj","$out/runtime.obj")
        if ($spec.Name -eq 'FILES.APP') { $inputs+=@('/LTCG','/merge:.rdata=.text') }
        if ($spec.Name -eq 'VGA.DRV') { $inputs+=@("$out/font.obj","$out/raster.obj","$out/console.obj") }
        if ($spec.Folder -eq 'SETTINGS' -or $spec.Name -in 'PREVIEW.APP','DIALOG.APP','GUI.LIB','FILES.APP','DESKTOP.APP','EDITOR.APP','SHELL.APP','SETTINGS.APP','CLIPBRD.APP','CLIPBRD.LIB','FILEOPS.APP','TRANSFER.APP','RECYCLE.APP','SEARCH.APP','APPMGR.APP','SYSCALL.APP') { $inputs+="$out/path.obj" }
        if ($spec.Folder -eq 'SETTINGS' -or $spec.Name -in 'FILES.APP','EDITOR.APP','DESKTOP.APP','SHELL.APP','SETTINGS.APP') { $inputs+=@("$out/document_api.obj","$out/files.obj") }
        if($spec.Name -in 'PREVIEW.APP','TRANSFER.APP','RECYCLE.APP','DIALOG.APP','SEARCH.APP','APPMGR.APP'){$inputs+="$out/files.obj"}
        # mkiso resolves absolute references once for a half-slot. Programs keep a compact RVA list.
        $linkBase=([int]$spec.Base -band 0xffff0000)
        $fixed='/fixed:no'
        Run-Tool "$bin\link.exe" (@('/nologo','/nodefaultlib',"/entry:$($spec.Entry)",$fixed,
            "/base:$linkBase",'/subsystem:native','/safeseh:no','/incremental:no','/opt:ref',
            '/opt:icf',"/map:$out/$stem.map","/out:$out/$stem.exe") + $inputs)
        Run-Tool "$build\x64\Release\mkiso.exe" @('module',$spec.Name,"$out/$stem.exe","$out/$($spec.Name)")
        if ($spec.Name -eq 'UIFX.LIB' -and (Get-Item -LiteralPath "$out/UIFX.LIB").Length -gt (64KB-4KB)) {
            throw 'UIFX.LIB would touch the x86 guard page'
        }
    }
    # Deliberately failing Ring 3 services, packed with production ABI/identity.
    # Kept outside guest/; only the test image builder can install them.
    $fixtureDir="$build/test-services"
    New-Item -ItemType Directory -Path $fixtureDir | Out-Null
    foreach ($fixture in @(@{Name='PREVIEW.APP'; Define='TEST_PREVIEW_FAULT'},@{Name='TASKBAR.APP'; Define='TEST_PANEL_FAULT'},@{Name='DISPLAY.APP'; Define='TEST_DISPLAY_TIMEOUT'},@{Name='WINMGR.APP'; Define='TEST_WM_FAULT'},@{Name='DIALOG.APP'; Define='TEST_DIALOG_EXIT'},@{Name='EDITOR.APP'; Define='TEST_EDITOR_EXIT'})) {
        $stem=[IO.Path]::GetFileNameWithoutExtension($fixture.Name)
        Run-Tool "$bin\cl.exe" ($flags + @('/GR-','/EHs-c-','/std:c++17',"/D$($fixture.Define)","/Fo$fixtureDir/$stem.obj",'tests/service_fixture.cpp'))
        Run-Tool "$bin\link.exe" @('/nologo','/nodefaultlib','/entry:app_main','/fixed:no','/base:0x1000000','/subsystem:native','/safeseh:no','/incremental:no','/opt:ref','/opt:icf',"/out:$fixtureDir/$stem.exe","$fixtureDir/$stem.obj","$out/runtime.obj")
        Run-Tool "$build\x64\Release\mkiso.exe" @('module',$fixture.Name,"$fixtureDir/$stem.exe","$fixtureDir/$($fixture.Name)")
    }
    & "$root\tools\uifx\icon-sources.ps1"
    New-Item -ItemType Directory -Path "$out\icons" | Out-Null
    foreach($name in Get-UiIconNames){Copy-Item -LiteralPath "$root\assets\icons\$name" -Destination "$out\icons\$name"}
    $digest=(Get-FileHash -LiteralPath "$out/kernel.bin" -Algorithm SHA256).Hash
    $profile=if ($IdeTrace) { 'IDE trace' } elseif ($UsbDiagnostics) { 'USB diagnostics (QEMU only)' } else { 'release' }
    [string[]]$version=@('OS x86 BIOS / UEFI x64 loader / FAT32 modular system v33 (layout 3)',"Build $id ($profile)",
        "Built UTC $([DateTime]::UtcNow.ToString('yyyy-MM-dd HH:mm:ss'))",
        "KERNEL.BIN $((Get-Item "$out/kernel.bin").Length) bytes, base 0x100000",
        'SHA-256',$digest,'','Module ABI 38 / syscall ABI 36','Text APIs: CONIO 1.0 / TUI 1.0','Graphics APIs: User GDI 3.0 / User GUI 3.0 / backends GDI 2.0, GUI 2.0','Optional renderer: UIFX 1.0','Icon resources: SVG 1.0','Image format: SVG 1.0','Unified System API: SYSTEM 1.0','File formats API: FORMAT 1.0','File types folder: LIBS\FileTypes','Clipboard API: CLIPBRD 2.0','Clipboard History: 1.0','Context Menu API: 1.0','Context Menu Extensions: 1.0','File Clipboard UI: 1.0','Editor Clipboard UI: 1.0','File Selection UI: 1.0','Recursive File Operations: 1.0','File Transfer Manager: 1.0','Recycle Bin Manager: 1.0','Undo / Redo Manager: 1.0','Drag & Drop API: 1.0','File Properties API: 1.0','File Search API: 1.0','Application Registry: 1.0','Device Manager: 1.2','Driver Manager: 1.1','Plug & Play Manager: 1.0','Hardware Resource Manager: 1.0','USB Controller API: 2.0','USB Hub Manager: 1.0','USB HID Driver: 1.0','UHCI Driver: 1.0','OHCI Driver: 1.0','EHCI Driver: 1.0','xHCI Driver: 1.0','ACPI Power Manager: 1.0','APIC / IOAPIC Manager: 1.0','SMP Manager: 3.0 (AP run queues and local syscalls)','Hardware Abstraction Layer: 1.0','Program image span: 96 KiB')
    if ($UiMetrics) { $version+='UI metrics: document frame intervals in microseconds' }
    foreach ($spec in $modules) {
        $version+="$($spec.Name) $((Get-Item -LiteralPath "$out/$($spec.Name)").Length) bytes"
    }
    $version+=@('','GUI font: DejaVu Sans Mono (14px antialiased raster)')
    $version+=@(Get-Content -LiteralPath "$root\src\graphics\GUI-FONT-LICENSE.txt")
    [IO.File]::WriteAllLines("$build\guest\version.txt",$version,[Text.Encoding]::ASCII)
    Copy-Item -LiteralPath "$root\configs\SETTINGS.CFG" -Destination "$build\guest\SETTINGS.CFG"
    foreach($name in 'display.cfg','mouse.cfg','keyboard.cfg','sysinfo.cfg','other.cfg','taskmgr.cfg','assoc.cfg','apps.cfg','drivers.cfg') {Copy-Item -LiteralPath "$root\configs\$name" -Destination "$build\guest\$name"}
    Get-SystemArtifacts $build | Set-Content -LiteralPath "$build\artifacts.sha256" -Encoding Ascii
    New-SystemPair $build $build 'disks'
    New-SystemPair $build $build 'disks-uefi' -Gpt
    $marker=if ($IdeTrace) { 'modules-trace.ok' } else { 'modules.ok' }
    [IO.File]::WriteAllText("$build\$marker",'OS-MODULES-v38-resources1')
    Write-Host "Prepared $build\disks\C.img ($profile)"
} finally { Pop-Location }



