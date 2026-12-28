# Extracts a PS3 .qrc resource archive (zlib-compressed QRCC, or raw QRCF).
param(
    [Parameter(Mandatory = $true)][string]$Path,
    [Parameter(Mandatory = $true)][string]$OutDir
)
$ErrorActionPreference = 'Stop'

$Path = (Resolve-Path -LiteralPath $Path).ProviderPath
$root = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutDir).TrimEnd('\') + '\'
$script:b = [IO.File]::ReadAllBytes($Path)

# All integers are big-endian.
function Read-U32([int]$p) {
    ([uint32]$b[$p] -shl 24) -bor ([uint32]$b[$p + 1] -shl 16) -bor ([uint32]$b[$p + 2] -shl 8) -bor [uint32]$b[$p + 3]
}
function Read-CString([int]$p) {
    $end = [Array]::IndexOf($b, [byte]0, $p)
    [Text.Encoding]::UTF8.GetString($b, $p, $end - $p)
}

$magic = [Text.Encoding]::ASCII.GetString($b, 0, 4)
if ($magic -eq 'QRCC') {
    # magic, u32 uncompressed size, zlib stream (skip its 2-byte header for DeflateStream)
    $size = Read-U32 4
    $in = New-Object IO.MemoryStream(, $b)
    $in.Position = 10
    $z = New-Object IO.Compression.DeflateStream($in, [IO.Compression.CompressionMode]::Decompress)
    $out = New-Object IO.MemoryStream
    $z.CopyTo($out)
    $z.Dispose()
    $packed = $b
    $script:b = $out.ToArray()
    if ($b.Length -ne $size) { throw "Decompressed to $($b.Length) bytes, expected $size" }
    # DeflateStream does not check the Adler-32 checksum at the end of the zlib stream, so damage would go unnoticed.
    Add-Type -TypeDefinition @"
public static class Zlib
{
    static uint Adler32(byte[] data)
    {
        uint a = 1, b = 0;
        foreach (byte x in data) { a = (a + x) % 65521; b = (b + a) % 65521; }
        return b << 16 | a;
    }
    // True if the checksum is among the last bytes of the file, which may be padded.
    public static bool Check(byte[] data, byte[] packed)
    {
        uint sum = Adler32(data);
        for (int i = packed.Length - 4; i >= 0 && i >= packed.Length - 20; i--)
            if (((uint)packed[i] << 24 | (uint)packed[i + 1] << 16 | (uint)packed[i + 2] << 8 | packed[i + 3]) == sum) return true;
        return false;
    }
}
"@
    if (-not [Zlib]::Check($b, $packed)) { throw 'The checksum is wrong' }
    $magic = [Text.Encoding]::ASCII.GetString($b, 0, 4)
}
if ($magic -ne 'QRCF') { throw "Not a QRC file (magic '$magic')" }

$tree    = Read-U32 0x08
$ids     = Read-U32 0x10
$strings = Read-U32 0x18
$data    = Read-U32 0x30
$none    = [uint32]::MaxValue

# Node: name, attrCount, parent, prev, next, firstChild, lastChild; then 16-byte attributes
# (name, type, value1, value2). Offsets are relative to their table.
$table = Read-U32 ($tree + 0x14)          # root -> <file-table>
$node  = Read-U32 ($tree + $table + 0x14) # -> first <file>
$count = 0
while ($node -ne $none) {
    $n = $tree + $node
    $id = $null; $src = $null; $len = $null
    for ($i = 0; $i -lt (Read-U32 ($n + 4)); $i++) {
        $a = $n + 28 + 16 * $i
        switch (Read-CString ($strings + (Read-U32 $a))) {
            'src' { $src = Read-U32 ($a + 8); $len = Read-U32 ($a + 12) }
            'id'  { $id = Read-CString ($ids + (Read-U32 ($a + 8)) + 4) } # skip back-reference
        }
    }
    if ($null -eq $id -or $null -eq $src) { throw "Incomplete file entry at tree offset $node" }

    $dest = [IO.Path]::GetFullPath((Join-Path $root $id))
    if (-not $dest.StartsWith($root, [StringComparison]::OrdinalIgnoreCase)) { throw "Unsafe path in archive: $id" }
    [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($dest))
    $fs = [IO.File]::Create($dest)
    try { $fs.Write($b, $data + $src, $len) } finally { $fs.Dispose() }

    $count++
    $node = Read-U32 ($n + 16)
}
"Extracted $count files to $root"
