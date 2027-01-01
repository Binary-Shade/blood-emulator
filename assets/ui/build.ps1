# Builds blood.ico, blood.png and toolbar.bin. Run with Windows PowerShell 5.1.
#   ring.png     the chosen mark, one cell of the generated sheet (see prompt.txt)
#   fluent/*.svg Microsoft Fluent UI System Icons (MIT, licenses/)
param([string]$Sheet)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing, PresentationCore, WindowsBase
Add-Type -ReferencedAssemblies System.Drawing @'
using System; using System.IO; using System.Drawing; using System.Drawing.Imaging; using System.Drawing.Drawing2D; using System.Collections.Generic;
public static class Ring {
  static PointF[] P(params float[] v) { var r = new PointF[v.Length / 2]; for (int i = 0; i < r.Length; i++) r[i] = new PointF(v[2 * i], v[2 * i + 1]); return r; }
  // Exact outline and opening of the mark, in pixels of ring.png.
  static PointF[] Outer = P(193, 23.5f, 320, 96, 374.8f, 133.8f, 374.8f, 304.3f, 204, 408.6f, 33.2f, 309.3f, 33.2f, 137.7f, 99.8f, 97, 113.8f, 69);
  static PointF[] Hole = P(203.5f, 134, 280.3f, 179.3f, 280.3f, 267.6f, 199, 308.6f, 126.8f, 267.6f, 126.8f, 178.3f);
  public static void Cut(string sheet, string file) { using (var b = new Bitmap(sheet)) using (var c = b.Clone(new Rectangle(836, 812, 418, 442), PixelFormat.Format32bppArgb)) c.Save(file, ImageFormat.Png); }
  // Renders at a multiple of the size and averages, so the edges come out even.
  public static Bitmap Draw(Bitmap art, int size) {
    int k = size <= 64 ? 16 : size <= 256 ? 4 : 2, n = size * k;
    using (var big = new Bitmap(n, n, PixelFormat.Format32bppArgb)) {
      using (var g = Graphics.FromImage(big)) using (var path = new GraphicsPath(FillMode.Alternate)) {
        float pad = size <= 32 ? 0f : 0.02f, s = n * (1 - 2 * pad) / 386f;
        path.AddPolygon(Outer); path.AddPolygon(Hole);
        g.TranslateTransform(n / 2f - 204 * s, n / 2f - 216 * s); g.ScaleTransform(s, s);
        g.InterpolationMode = InterpolationMode.HighQualityBicubic; g.PixelOffsetMode = PixelOffsetMode.HighQuality;
        g.SetClip(path); g.DrawImage(art, new RectangleF(0, 0, 418, 442), new RectangleF(0, 0, 418, 442), GraphicsUnit.Pixel);
      }
      var src = big.LockBits(new Rectangle(0, 0, n, n), ImageLockMode.ReadOnly, PixelFormat.Format32bppArgb);
      var data = new byte[n * n * 4]; System.Runtime.InteropServices.Marshal.Copy(src.Scan0, data, 0, data.Length); big.UnlockBits(src);
      // Small sizes get brighter shadows, otherwise half of the ring disappears on a dark taskbar.
      double lift = size <= 16 ? 0.50 : size <= 24 ? 0.42 : size <= 32 ? 0.34 : size <= 48 ? 0.20 : 0.06;
      var o = new Bitmap(size, size, PixelFormat.Format32bppArgb);
      for (int y = 0; y < size; y++) for (int x = 0; x < size; x++) {
        double r = 0, gr = 0, b = 0, a = 0;
        for (int j = 0; j < k; j++) for (int i = 0; i < k; i++) { int q = ((y * k + j) * n + x * k + i) * 4; double w = data[q + 3] / 255.0; b += data[q] * w; gr += data[q + 1] * w; r += data[q + 2] * w; a += w; }
        if (a < 1e-6) continue;
        r /= a; gr /= a; b /= a; r = 255 * lift + r * (1 - lift);
        o.SetPixel(x, y, Color.FromArgb((int)Math.Round(255 * a / (k * k)), (int)Math.Round(r), (int)Math.Round(gr * 0.9), (int)Math.Round(b * 0.9)));
      }
      return o;
    }
  }
  // Classic bitmap entries below 256, because some programs cannot read compressed small icons.
  static byte[] Entry(Bitmap b, int s) {
    using (var m = new MemoryStream()) {
      if (s == 256) { b.Save(m, ImageFormat.Png); return m.ToArray(); }
      var w = new BinaryWriter(m); w.Write(40); w.Write(s); w.Write(2 * s); w.Write((short)1); w.Write((short)32); for (int i = 0; i < 6; i++) w.Write(0);
      for (int y = s - 1; y >= 0; y--) for (int x = 0; x < s; x++) w.Write(b.GetPixel(x, y).ToArgb());
      int row = (s + 31) / 32 * 4;
      for (int y = s - 1; y >= 0; y--) { var bits = new byte[row]; for (int x = 0; x < s; x++) if (b.GetPixel(x, y).A == 0) bits[x / 8] |= (byte)(128 >> (x % 8)); w.Write(bits); }
      w.Flush(); return m.ToArray();
    }
  }
  public static void Build(string ring, string png, string ico) {
    using (var art = new Bitmap(ring)) {
      using (var b = Draw(art, 1024)) b.Save(png, ImageFormat.Png);
      int[] sizes = { 16, 20, 24, 32, 40, 48, 64, 128, 160, 256 }; var parts = new List<byte[]>();
      foreach (int s in sizes) using (var b = Draw(art, s)) parts.Add(Entry(b, s));
      using (var w = new BinaryWriter(File.Create(ico))) {
        w.Write((short)0); w.Write((short)1); w.Write((short)sizes.Length); int at = 6 + 16 * sizes.Length;
        for (int i = 0; i < sizes.Length; i++) { byte d = (byte)(sizes[i] & 255); w.Write(d); w.Write(d); w.Write((short)0); w.Write((short)1); w.Write((short)32); w.Write(parts[i].Length); w.Write(at); at += parts[i].Length; }
        foreach (var p in parts) w.Write(p);
      }
    }
  }
}
'@
$ring = "$PSScriptRoot\ring.png"
if ($Sheet) { [Ring]::Cut($Sheet, $ring) }
[Ring]::Build($ring, "$PSScriptRoot\blood.png", "$PSScriptRoot\blood.ico")
# toolbar.bin: for each size 24, 30, 36, 42 and 48 the 8 bit masks of all symbols in this order.
$names = 'arrow_left_24_regular','home_24_regular','square_multiple_24_regular','speaker_2_24_regular','speaker_1_24_regular',
  'camera_24_regular','full_screen_maximize_24_regular','keyboard_24_regular','arrow_download_24_regular','settings_24_regular','keyboard_24_filled'
$out = New-Object IO.MemoryStream
foreach ($size in 24,30,36,42,48) { foreach ($name in $names) {
  [xml]$svg = Get-Content "$PSScriptRoot\fluent\ic_fluent_$name.svg" -Raw
  $v = New-Object Windows.Media.DrawingVisual; $dc = $v.RenderOpen()
  $dc.PushTransform((New-Object Windows.Media.ScaleTransform ($size/24),($size/24)))
  foreach ($p in $svg.svg.path) { $dc.DrawGeometry([Windows.Media.Brushes]::White, $null, [Windows.Media.Geometry]::Parse('F1 ' + $p.d)) }
  $dc.Pop(); $dc.Close()
  $b = New-Object Windows.Media.Imaging.RenderTargetBitmap $size,$size,96,96,([Windows.Media.PixelFormats]::Pbgra32)
  $b.Render($v); $px = New-Object byte[] ($size*$size*4); $b.CopyPixels($px, $size*4, 0)
  for ($i = 3; $i -lt $px.Length; $i += 4) { $out.WriteByte($px[$i]) }
} }
[IO.File]::WriteAllBytes("$PSScriptRoot\toolbar.bin", $out.ToArray())
"toolbar.bin $($out.Length) bytes, blood.ico $((Get-Item "$PSScriptRoot\blood.ico").Length) bytes"
