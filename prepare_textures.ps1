# Joins the extracted 2x2 JPEG tiles into one PNG per cube face, and converts the star tile and the sun disc from
# DXT1 to PNG. SDL can load PNG by itself, and many Arm GPUs cannot read DXT1. Also copies the atmosphere tables.
param(
    [string]$InDir = (Join-Path $PSScriptRoot 'extracted\earth\flashrom'),
    [string]$OutDir = (Join-Path $PSScriptRoot 'textures')
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
$OutDir = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutDir)
[void][IO.Directory]::CreateDirectory($OutDir)

foreach ($layer in 'ground_cm', 'specular', 'clouds') {
    foreach ($face in 0..5) {
        $bitmap = New-Object Drawing.Bitmap 1024, 1024, ([Drawing.Imaging.PixelFormat]::Format24bppRgb)
        $graphics = [Drawing.Graphics]::FromImage($bitmap)
        $graphics.InterpolationMode = 'NearestNeighbor'
        $graphics.PixelOffsetMode = 'Half'
        foreach ($row in 0, 1) {
            foreach ($column in 0, 1) {
                $tile = [Drawing.Image]::FromFile("$InDir\$layer\$face\1\00${row}_00${column}.jpg")
                $graphics.DrawImage($tile, $column * 512, $row * 512, 512, 512)
                $tile.Dispose()
            }
        }
        $graphics.Dispose()
        $bitmap.Save("$OutDir\${layer}_$face.png", [Drawing.Imaging.ImageFormat]::Png)
        $bitmap.Dispose()
    }
}
Add-Type -TypeDefinition @"
public static class Dxt1
{
    // Returns 32-bit BGRA pixels of the first mip level of a DXT1 .dds file.
    public static byte[] Decode(byte[] dds, int width, int height)
    {
        byte[] pixels = new byte[width * height * 4];
        int block = 128;
        for (int y = 0; y < height; y += 4)
            for (int x = 0; x < width; x += 4, block += 8)
            {
                int a = dds[block] | dds[block + 1] << 8, b = dds[block + 2] | dds[block + 3] << 8;
                int[,] colours = new int[4, 3];
                for (int i = 0; i < 3; i++)   // blue, green, red
                {
                    int shift = i == 0 ? 0 : i == 1 ? 5 : 11, max = i == 1 ? 63 : 31;
                    int p = ((a >> shift) & max) * 255 / max, q = ((b >> shift) & max) * 255 / max;
                    colours[0, i] = p;
                    colours[1, i] = q;
                    colours[2, i] = a > b ? (2 * p + q) / 3 : (p + q) / 2;
                    colours[3, i] = a > b ? (p + 2 * q) / 3 : 0;
                }
                uint indices = System.BitConverter.ToUInt32(dds, block + 4);
                for (int i = 0; i < 16; i++)
                {
                    int at = ((y + i / 4) * width + x + i % 4) * 4, index = (int)(indices >> (2 * i)) & 3;
                    for (int c = 0; c < 3; c++) pixels[at + c] = (byte)colours[index, c];
                    pixels[at + 3] = 255;
                }
            }
        return pixels;
    }
}
"@
foreach ($image in @('face_neg_z_ul', 'stars'), @('disk', 'sun_disc')) {
    $dds = [IO.File]::ReadAllBytes("$InDir\$($image[0]).dds")
    if ([Text.Encoding]::ASCII.GetString($dds, 84, 4) -ne 'DXT1') { throw "$($image[0]).dds is not DXT1" }
    $height = [BitConverter]::ToInt32($dds, 12)
    $width = [BitConverter]::ToInt32($dds, 16)
    $pixels = [Dxt1]::Decode($dds, $width, $height)
    $bitmap = New-Object Drawing.Bitmap $width, $height, ([Drawing.Imaging.PixelFormat]::Format32bppRgb)
    $area = New-Object Drawing.Rectangle 0, 0, $width, $height
    $data = $bitmap.LockBits($area, 'WriteOnly', $bitmap.PixelFormat)
    [Runtime.InteropServices.Marshal]::Copy($pixels, 0, $data.Scan0, $pixels.Length)
    $bitmap.UnlockBits($data)
    $bitmap.Save("$OutDir\$($image[1]).png", [Drawing.Imaging.ImageFormat]::Png)
    $bitmap.Dispose()
}
$tables = Join-Path (Split-Path $InDir) 'atm'
Copy-Item -LiteralPath "$tables\_optical_depth_table.dump" "$OutDir\optical_depth.dump"
Copy-Item -LiteralPath "$tables\_ie_table.dump" "$OutDir\ground_light.dump"
"Wrote 18 cube faces, the star tile, the sun disc and two atmosphere tables to $OutDir"
