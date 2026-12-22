<#
.SYNOPSIS
Packages tools/icon_composer.cpp's capture as a Windows icon.

.DESCRIPTION
The capture holds two passes on black: the colour icon on the left and a white
silhouette of the same tile on the right. The silhouette gives each pixel's
coverage; the colour is divided by it to undo the black background on
antialiased edges. The result is written as an ICO with PNG images at 16-256 px,
and the 256 px image also as a PNG for the README.
Uses .NET's System.Drawing, so it needs no Python packages.
#>
param(
    [Parameter(Mandatory)][string]$Capture,
    [Parameter(Mandatory)][string]$Output,
    [Parameter(Mandatory)][string]$Png
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
# Reference the loaded assemblies by path: PowerShell 7 keeps Bitmap in
# System.Drawing.Common and Rectangle in System.Drawing.Primitives.
# Newer .NET also splits GDI+ interop into System.Private.Windows.* assemblies.
$null = [System.Drawing.Bitmap], [System.Drawing.Rectangle]
$references = [AppDomain]::CurrentDomain.GetAssemblies() |
    Where-Object { -not $_.IsDynamic -and $_.Location -and
        $_.GetName().Name -match '^(System\.Drawing|System\.Private\.Windows|System\.Runtime$|System\.Runtime\.InteropServices$|System\.Memory$|System\.Primitives$|netstandard$)' } |
    ForEach-Object { $_.Location } | Select-Object -Unique
$gdiPlus = Join-Path (Split-Path -Parent ([System.Drawing.Bitmap].Assembly.Location)) 'System.Private.Windows.GdiPlus.dll'
if (Test-Path $gdiPlus) { $references = @($references) + $gdiPlus | Select-Object -Unique }
Add-Type -ReferencedAssemblies $references -TypeDefinition @"
using System;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.IO;
using System.Runtime.InteropServices;

public static class IconExport {
    static byte[] Pixels(Bitmap image, out int stride) {
        var data = image.LockBits(new Rectangle(0, 0, image.Width, image.Height), ImageLockMode.ReadOnly,
            PixelFormat.Format32bppArgb);
        stride = data.Stride;
        var bytes = new byte[stride * image.Height];
        Marshal.Copy(data.Scan0, bytes, 0, bytes.Length);
        image.UnlockBits(data);
        return bytes;
    }

    public static void Export(string capturePath, string outputPath, string pngPath) {
        using (var capture = new Bitmap(capturePath)) {
            int stride;
            var source = Pixels(capture, out stride);
            int half = capture.Width / 2, height = capture.Height;

            // Silhouette bounds in the right half.
            int left = int.MaxValue, top = int.MaxValue, right = -1, bottom = -1;
            for (int y = 0; y < height; ++y)
                for (int x = 0; x < half; ++x) {
                    if (source[y * stride + (half + x) * 4 + 1] < 128) continue;
                    left = Math.Min(left, x); right = Math.Max(right, x);
                    top = Math.Min(top, y); bottom = Math.Max(bottom, y);
                }
            if (right < 0) throw new Exception("The capture contains no silhouette.");
            int width = right - left + 1, tall = bottom - top + 1;
            if (Math.Abs(width - tall) > 2 || width < 256)
                throw new Exception("Expected a square silhouette at least 256 px across, got " + width + "x" + tall + ".");

            int padding = (int)Math.Round(width * 0.035);
            int x0 = left - padding, y0 = top - padding, size = width + 2 * padding;
            using (var icon = new Bitmap(size, size, PixelFormat.Format32bppArgb)) {
                var data = icon.LockBits(new Rectangle(0, 0, size, size), ImageLockMode.WriteOnly, PixelFormat.Format32bppArgb);
                var pixels = new byte[data.Stride * size];
                for (int y = 0; y < size; ++y)
                    for (int x = 0; x < size; ++x) {
                        int sx = x0 + x, sy = y0 + y;
                        if (sx < 0 || sy < 0 || sx >= half || sy >= height) continue;
                        int at = sy * stride + sx * 4;
                        int coverage = source[sy * stride + (half + sx) * 4 + 1];
                        if (coverage == 0) continue;
                        int to = y * data.Stride + x * 4;
                        for (int c = 0; c < 3; ++c)
                            pixels[to + c] = (byte)Math.Min(255, (int)Math.Round(source[at + c] * 255.0 / coverage));
                        pixels[to + 3] = (byte)coverage;
                    }
                Marshal.Copy(pixels, 0, data.Scan0, pixels.Length);
                icon.UnlockBits(data);

                int[] sizes = { 16, 20, 24, 32, 40, 48, 64, 96, 128, 256 };
                var images = new byte[sizes.Length][];
                for (int i = 0; i < sizes.Length; ++i) {
                    using (var scaled = new Bitmap(sizes[i], sizes[i], PixelFormat.Format32bppArgb))
                    using (var graphics = Graphics.FromImage(scaled))
                    using (var stream = new MemoryStream()) {
                        graphics.CompositingMode = CompositingMode.SourceCopy;
                        graphics.InterpolationMode = InterpolationMode.HighQualityBicubic;
                        graphics.PixelOffsetMode = PixelOffsetMode.HighQuality;
                        graphics.SmoothingMode = SmoothingMode.HighQuality;
                        using (var wrap = new ImageAttributes()) {
                            wrap.SetWrapMode(WrapMode.TileFlipXY);
                            graphics.DrawImage(icon, new Rectangle(0, 0, sizes[i], sizes[i]), 0, 0, size, size,
                                GraphicsUnit.Pixel, wrap);
                        }
                        scaled.Save(stream, ImageFormat.Png);
                        images[i] = stream.ToArray();
                    }
                }

                File.WriteAllBytes(pngPath, images[sizes.Length - 1]);

                // ICONDIR, one ICONDIRENTRY per size, then the PNGs.
                using (var file = new BinaryWriter(File.Create(outputPath))) {
                    file.Write((ushort)0); file.Write((ushort)1); file.Write((ushort)sizes.Length);
                    int offset = 6 + 16 * sizes.Length;
                    for (int i = 0; i < sizes.Length; ++i) {
                        file.Write((byte)(sizes[i] >= 256 ? 0 : sizes[i]));
                        file.Write((byte)(sizes[i] >= 256 ? 0 : sizes[i]));
                        file.Write((byte)0); file.Write((byte)0);
                        file.Write((ushort)1); file.Write((ushort)32);
                        file.Write(images[i].Length); file.Write(offset);
                        offset += images[i].Length;
                    }
                    foreach (var image in images) file.Write(image);
                }
            }
        }
    }
}
"@
New-Item -ItemType Directory -Force (Split-Path -Parent ([IO.Path]::GetFullPath($Output))) | Out-Null
[IconExport]::Export([IO.Path]::GetFullPath($Capture), [IO.Path]::GetFullPath($Output), [IO.Path]::GetFullPath($Png))
