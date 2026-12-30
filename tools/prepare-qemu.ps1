# Optional. Extract this particular Windows distribution locally, without
# executing its installer. A system QEMU on PATH works without this step.
param(
    [string]$Archive = "$env:USERPROFILE\Downloads\qemu-w64-setup-20261218.exe",
    [string]$SevenZip
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$target = Join-Path $root '.tools\qemu'
if (Test-Path -LiteralPath $target) { throw "Destination already exists: $target" }
if (!$SevenZip) {
    $command = Get-Command '7z.exe' -ErrorAction SilentlyContinue
    if ($command) { $SevenZip = $command.Source }
    else {
        $SevenZip = "$env:ProgramFiles\Microsoft Visual Studio\2022\Community\Common7\IDE\Extensions\Xamarin.VisualStudio\7-Zip\7z.exe"
    }
}
if (!(Test-Path -LiteralPath $SevenZip -PathType Leaf)) { throw 'Specify the path to 7z.exe with -SevenZip' }
$expected = 'ce9e978ccf715a9cb987c7097ce7e99eb60567af771672eb215895943e89e3e0fa86dafa21394cd4dcfcb9b3f796515c43daa3dd1bef8983917bcc0466a6d2c8'
$sha = [Security.Cryptography.SHA512]::Create()
$stream = [IO.File]::OpenRead((Resolve-Path -LiteralPath $Archive).Path)
try { $hash = [BitConverter]::ToString($sha.ComputeHash($stream)).Replace('-','') }
finally { $stream.Dispose(); $sha.Dispose() }
if ($hash -ne $expected) { throw 'Wrong SHA-512 for QEMU 20261218' }
& $SevenZip x $Archive "-o$target" 'qemu-system-i386.exe' 'qemu-system-x86_64.exe' '*.dll' 'share\*.bin' 'share\*.rom' 'share\edk2-x86_64-code.fd' 'share\edk2-licenses.txt' 'share\keymaps\*' 'COPYING*' 'LICENSE*'
if ($LASTEXITCODE) { throw "QEMU archive extraction failed: $LASTEXITCODE" }
& "$target\qemu-system-i386.exe" --version
if ($LASTEXITCODE) { throw 'QEMU startup failed' }
