# QEMU's non-secure 4 MiB OVMF profile. Use a fresh private varstore for
# every launch when a vendor-provided matching template is unavailable.
# Layout reference: TianoCore OvmfPkg/VarStore.fdf.inc (BSD-2-Clause-Patent).
function New-OvmfVariables([string]$Path,[string]$Code,[string]$Template='') {
    if(Test-Path -LiteralPath $Path){throw 'Refusing to overwrite UEFI variables'}
    if($Template){[IO.File]::Copy($Template,$Path,$false);return}
    if((Get-Item -LiteralPath $Code).Length -ne 0x37c000){throw 'Supply matching OVMF variable-store template for this firmware'}
    [byte[]]$bytes=[byte[]]::new(0x84000)
    for($i=0;$i -lt $bytes.Length;$i++){$bytes[$i]=255}
    [Array]::Clear($bytes,0,0x64)
    function Put([int]$Offset,[byte[]]$Data){[Array]::Copy($Data,0,$bytes,$Offset,$Data.Length)}
    Put 16 ([Guid]'fff12b8d-7696-4c8b-a985-2747075b4f50').ToByteArray()
    Put 32 ([BitConverter]::GetBytes([uint64]0x84000))
    Put 40 ([Text.Encoding]::ASCII.GetBytes('_FVH'))
    Put 44 ([BitConverter]::GetBytes([uint32]0x0004feff))
    Put 48 ([BitConverter]::GetBytes([uint16]0x48));$bytes[55]=2
    Put 56 ([BitConverter]::GetBytes([uint32]0x84));Put 60 ([BitConverter]::GetBytes([uint32]0x1000))
    $sum=0;for($i=0;$i -lt 72;$i+=2){$sum=($sum+[BitConverter]::ToUInt16($bytes,$i)) -band 0xffff}
    Put 50 ([BitConverter]::GetBytes([uint16]((0x10000-$sum) -band 0xffff)))
    Put 72 ([Guid]'aaf32c78-947b-439a-a180-2e144ec37792').ToByteArray()
    Put 88 ([BitConverter]::GetBytes([uint32]0x3ffb8));$bytes[92]=0x5a;$bytes[93]=0xfe
    Put 0x41000 ([Guid]'9e58292b-7c68-497d-a0ce-6500fd9f1b95').ToByteArray()
    # FTW initial valid header: CRC32 and queue geometry for this exact profile.
    Put 0x41010 ([BitConverter]::GetBytes([uint32]0x642caf2c));$bytes[0x41014]=0xfe
    Put 0x41018 ([BitConverter]::GetBytes([uint64]0xfe0))
    [IO.File]::WriteAllBytes($Path,$bytes)
}
