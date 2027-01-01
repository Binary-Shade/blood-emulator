# Send a click, a drag and a key to the running emulator window only (messages posted to that window, the real mouse is not moved).
# -WatchMs N sends nothing. It samples a point of the window for N ms and reports black samples (flicker).
param([int]$WatchMs = 0)
$ErrorActionPreference = 'Stop'
Add-Type @'
using System; using System.Runtime.InteropServices; using System.Text;
public static class W {
  public delegate bool Cb(IntPtr h, IntPtr l);
  [DllImport("user32.dll")] public static extern bool EnumWindows(Cb cb, IntPtr l);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint p);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassName(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out R r);
  [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] public static extern IntPtr GetDC(IntPtr h);
  [DllImport("gdi32.dll")] public static extern uint GetPixel(IntPtr d, int x, int y);
  // Sample one point quickly. Returns samples, dark samples and changes.
  public static int[] Watch(IntPtr h, int x, int y, int ms) { var d = GetDC(h); int n = 0, k = 0; bool was = false; var t = System.Diagnostics.Stopwatch.StartNew(); while (t.ElapsedMilliseconds < ms) { uint c = GetPixel(d, x, y); if (c == 0xffffffff) continue; n++; bool b = c == 0; if (b) k++; if (b != was) Console.WriteLine((b ? "black at " : "picture at ") + t.Elapsed.TotalMilliseconds.ToString("0.0") + " ms"); was = b; } return new[] { n, k }; }
  [DllImport("user32.dll")] public static extern bool IsIconic(IntPtr h);
  [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int n);
  public struct R { public int L, T, Rt, B; }
  public static IntPtr Find(uint pid) { IntPtr f = IntPtr.Zero; EnumWindows((h, l) => { uint p; GetWindowThreadProcessId(h, out p);
    var s = new StringBuilder(99); GetClassName(h, s, 99); if (p == pid && IsWindowVisible(h) && s.ToString() != "ConsoleWindowClass") { f = h; return false; } return true; }, IntPtr.Zero); return f; }
}
'@
$p = @(Get-Process machine); if ($p.Count -ne 1) { throw "expected one machine.exe, found $($p.Count)" }
$h = [W]::Find($p[0].Id); if ($h -eq [IntPtr]::Zero) { throw 'no emulator window' }
if ([W]::IsIconic($h)) { Write-Host 'window was minimised, restoring it'; [void][W]::ShowWindow($h, 9); Start-Sleep -Milliseconds 500 }
$r = New-Object W+R; [void][W]::GetClientRect($h, [ref]$r)
Write-Host "client $($r.Rt)x$($r.B)"
if ($WatchMs) { $n = [W]::Watch($h, [int]($r.Rt * 0.5), [int]($r.B * 0.35), $WatchMs); Write-Host "black in $($n[1]) of $($n[0]) samples"; exit [int]($n[1] -gt 0) }
function Send($m, $w, $x, $y) { [void][W]::PostMessage($h, $m, [IntPtr]$w, [IntPtr](([int]($y * $r.B) -shl 16) -bor [int]($x * $r.Rt))); Start-Sleep -Milliseconds 30 }
Send 0x201 1 0.5 0.5; Send 0x202 0 0.5 0.5; Start-Sleep -Milliseconds 400
Send 0x201 1 0.25 0.7; foreach ($i in 1..10) { Send 0x200 1 (0.25 + $i * 0.05) 0.7 }; Send 0x202 0 0.75 0.7
[void][W]::PostMessage($h, 0x100, [IntPtr]0x42, [IntPtr](0x30 -shl 16)); Start-Sleep -Milliseconds 40
[void][W]::PostMessage($h, 0x101, [IntPtr]0x42, [IntPtr](0x30 -shl 16))
