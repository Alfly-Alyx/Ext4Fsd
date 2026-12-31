# dot-sourced by go.ps1 of the suites luks and lvm
Add-Type @'
using System; using System.IO; using System.ComponentModel; using System.Runtime.InteropServices; using System.Threading; using System.Collections.Generic; using Microsoft.Win32.SafeHandles;
public static class R {
  [DllImport("kernel32", SetLastError=true, CharSet=CharSet.Unicode)] static extern SafeFileHandle CreateFileW(string n, uint a, uint s, IntPtr sec, uint d, uint f, IntPtr t);
  [DllImport("kernel32", SetLastError=true)] static extern bool ReadFile(SafeFileHandle h, IntPtr b, int n, out int r, ref NativeOverlapped ov);
  [DllImport("kernel32", SetLastError=true)] static extern bool WriteFile(SafeFileHandle h, IntPtr b, int n, out int r, ref NativeOverlapped ov);
  [DllImport("kernel32", SetLastError=true)] static extern bool DeviceIoControl(SafeFileHandle h, uint c, byte[] i, int il, byte[] o, int ol, out int r, IntPtr ov);
  [DllImport("kernel32")] static extern IntPtr VirtualAlloc(IntPtr a, IntPtr n, uint t, uint p);
  static SafeFileHandle Open(string p, uint a) { var h = CreateFileW(p, a, 7, IntPtr.Zero, 3, 0x20000000, IntPtr.Zero); if (h.IsInvalid) throw new Win32Exception(Marshal.GetLastWin32Error()); return h; }
  // random reads without the cache, by several threads, compared with what the cache gives
  public static string Storm(string p, int threads, int seconds) { var all = File.ReadAllBytes(p); var err = new List<string>(); long ops = 0; var end = DateTime.Now.AddSeconds(seconds); var ts = new List<Thread>();
    for (int t = 0; t < threads; t++) { int id = t; var th = new Thread(() => { try { var r = new Random(id); var b = VirtualAlloc(IntPtr.Zero, (IntPtr)2097152, 0x3000, 4); var o = new byte[2097152]; using (var h = Open(p, 0x80000000)) while (DateTime.Now < end) {
      int at = r.Next(all.Length / 512) * 512, n = (r.Next(3) == 0 ? r.Next(1, 4096) : r.Next(1, 32)) * 512, x; var ov = new NativeOverlapped(); ov.OffsetLow = at; if (!ReadFile(h, b, n, out x, ref ov)) throw new Win32Exception(Marshal.GetLastWin32Error());
      int w = Math.Min(n, all.Length - at); if (x < w) throw new Exception("short at " + at); Marshal.Copy(b, o, 0, w); for (int i = 0; i < w; i++) if (o[i] != all[at + i]) throw new Exception("wrong at " + (at + i) + " read " + at + " " + n); Interlocked.Increment(ref ops); } } catch (Exception e) { lock (err) err.Add(e.Message); } }); ts.Add(th); th.Start(); }
    foreach (var th in ts) th.Join(); return err.Count > 0 ? string.Join(" ; ", err.ToArray()) : ops > 100 ? "ok" : "only " + ops; }
  public static string Hash(string p, int piece) { long size = Length(p), at = 0; var b = VirtualAlloc(IntPtr.Zero, (IntPtr)piece, 0x3000, 4); var o = new byte[piece]; int x; using (var sha = System.Security.Cryptography.SHA256.Create()) using (var h = Open(p, 0x80000000)) { while (at < size) { int n = (int)Math.Min(piece, size - at); var ov = new NativeOverlapped(); ov.OffsetLow = (int)at; ov.OffsetHigh = (int)(at >> 32); if (!ReadFile(h, b, n, out x, ref ov)) return "error " + Marshal.GetLastWin32Error() + " at " + at; if (x != n) return "short at " + at; Marshal.Copy(b, o, 0, n); sha.TransformBlock(o, 0, n, o, 0); at += n; } sha.TransformFinalBlock(o, 0, 0); return BitConverter.ToString(sha.Hash).Replace("-", "").ToLower(); } }
  public static string Magic(string p) { var b = VirtualAlloc(IntPtr.Zero, (IntPtr)65536, 0x3000, 4); int x; var ov = new NativeOverlapped(); using (var h = Open(p, 0x80000000)) if (!ReadFile(h, b, 4096, out x, ref ov)) return "error " + Marshal.GetLastWin32Error(); return Marshal.ReadInt16(b, 1024 + 56).ToString("x") + " " + Marshal.ReadInt32(b, 0).ToString("x"); }
  public static string Write(string p) { var b = VirtualAlloc(IntPtr.Zero, (IntPtr)65536, 0x3000, 4); int x; var ov = new NativeOverlapped(); ov.OffsetLow = 8192; try { using (var h = Open(p, 0xC0000000)) return WriteFile(h, b, 4096, out x, ref ov) ? "WRITTEN" : "refused"; } catch (Win32Exception) { return "refused"; } }
  public static long Length(string p) { var o = new byte[8]; int r; using (var h = Open(p, 0x80000000)) return DeviceIoControl(h, 0x7405C, null, 0, o, 8, out r, IntPtr.Zero) ? BitConverter.ToInt64(o, 0) : -Marshal.GetLastWin32Error(); }
  [DllImport("kernel32", CharSet=CharSet.Unicode)] static extern int QueryDosDeviceW(string n, System.Text.StringBuilder b, int m);
  public static string Target(string n) { var b = new System.Text.StringBuilder(500); QueryDosDeviceW(n, b, 500); return b.ToString(); }
}
'@
$menuKeys = 'HKLM:\SOFTWARE\Classes\Drive\shellex\ContextMenuHandlers\Ext2Fsd'
# with place.ps1: installed as INSTALL.md says; the service of the letters waits, the suite gives the letters
if (Test-Path C:\t\place.ps1) { . C:\t\dialogs.ps1; . C:\t\place.ps1; Import-Certificate -FilePath C:\t\test.cer -CertStoreLocation Cert:\LocalMachine\Root | Out-Null; Place-Programs; Run net.exe 'stop Ext2Srv'; check 'driver running' (Get-Service Ext2Fsd).Status Running }
else { Start-Ext2Fsd
Copy-Item C:\t\extkey.dll C:\Windows\System32; $p = Start-Process regsvr32 '/s C:\Windows\System32\extkey.dll' -PassThru -Wait; check 'registration' $p.ExitCode 0 }
check 'entries registered' (Test-Path $menuKeys) True
$sha = [Security.Cryptography.SHA256]::Create()
function Differ($l) { $n = 0; $c = 0; $t = Get-Date; foreach ($x in [IO.File]::ReadAllLines('C:\t\FILES.txt')) { $h, $f = $x -split '  ', 2; $c++; $g = try { $s = [IO.File]::OpenRead("${l}:\" + $f.Replace('/', '\')); [BitConverter]::ToString($sha.ComputeHash($s)).Replace('-', '').ToLower(); $s.Close() } catch { "$_" }; if ($g -ne $h) { $n++; if ($n -le 2) { Note "   $f : $g" } } }; Note "$c files in $([int]((Get-Date) - $t).TotalMilliseconds) ms"; $n }
$shell = New-Object -ComObject Shell.Application
# Verbs() doesn't give the lists inside a menu
. C:\t\menu.ps1; function Pc { '::{20D04FE0-3AEA-1069-A2D8-08002B30309D}' }
function Item($l) { $shell.NameSpace(17).Items() | ? { $_.Path -eq "${l}:\" } }
function Menu($i) { if ($i -is [string]) { $m = [M]::List($i); Note "menu: $m"; if ($m -match 'Unlock with ExtFS') { return 'Unlock with ExtFS' }; if ($m -match '(^|/ )Lock ') { return 'Lock' }; return '' }
  $t = Get-Date; $m = @($i.Verbs() | % { $_.Name.Replace('&', '') } | ? { $_ }); Note "menu in $([int]((Get-Date) - $t).TotalMilliseconds) ms: $($m -join ' / ')"; (@($m | ? { $_ -match '^(Unlock.*|Lock)$' }) -join ' ') }
function Type-It($s) { foreach ($c in $s.ToCharArray()) { Note "KEY $(if ($c -eq '-') { 'minus' } else { $c })"; Start-Sleep -Milliseconds 700 }; Note 'KEY ret' }
# in This PC: the volume of the disk $k, there is a list if several can be unlocked
function Ask($i) { if ($i -is [string]) { $c = [M]::Choose($i, 'Unlock with ExtFS', "(disk $($k.Number),"); if ($c -like 'no entry*') { $c = [M]::Choose($i, 'Unlock with ExtFS...') }; Note "chosen: $c" } else { $i.InvokeVerb('extluksunlock') } }
# the window of the passphrase has to be in front
Add-Type -TypeDefinition @'
using System; using System.Text; using System.Collections.Generic; using System.Runtime.InteropServices;
public static class Win { delegate bool EP(IntPtr h, IntPtr l); [DllImport("user32")] static extern bool EnumWindows(EP f, IntPtr l); [DllImport("user32")] static extern bool IsWindowVisible(IntPtr h); [DllImport("user32")] static extern IntPtr GetForegroundWindow();
 [DllImport("user32", CharSet=CharSet.Unicode)] static extern int GetClassNameW(IntPtr h, StringBuilder b, int n); [DllImport("user32", CharSet=CharSet.Unicode)] static extern int GetWindowTextW(IntPtr h, StringBuilder b, int n);
 [DllImport("user32")] static extern bool SetForegroundWindow(IntPtr h); [DllImport("user32")] static extern void keybd_event(byte k, byte s, uint f, IntPtr x);
 static string N(IntPtr h) { var t = new StringBuilder(200); GetWindowTextW(h, t, 200); var c = new StringBuilder(80); GetClassNameW(h, c, 80); return t + " [" + c + "]"; }
 public static string Front() { return N(GetForegroundWindow()); }
 // a window can only be put in front by the process that had the last input
 public static string Raise(string title) { string r = "not found"; EnumWindows((h, l) => { if (IsWindowVisible(h) && N(h).StartsWith(title)) { keybd_event(0, 0, 0, IntPtr.Zero); r = N(h) + " " + SetForegroundWindow(h); return false; } return true; }, IntPtr.Zero); return r; } }
'@
function Front { $f = [Win]::Front(); if ($f -notlike 'Windows Security*') { Note "in front: $f, raise: $([Win]::Raise('Windows Security'))"; Start-Sleep 1; Note "in front: $([Win]::Front())" } }
function Unlock($i, $s, $wait) { Ask $i; Start-Sleep 10; Front; Type-It $s; Start-Sleep $wait }
function Fs($l) { $f = try { [IO.DriveInfo]::new($l).DriveFormat } catch { '' }; if ($f) { $f } else { 'none' } }
function Online($d) { $script:k = Get-Disk | ? { "$($_.SerialNumber)".Trim() -eq $d }; Note "=== $d disk $($k.Number)"; Set-Disk $k.Number -IsOffline $false; Start-Sleep 4 }
# Windows puts all of them online when it starts
function All-Offline { Get-Disk | ? { !$_.IsBoot -and !$_.IsSystem -and !$_.IsOffline } | % { Set-Disk $_.Number -IsOffline $true }; Start-Sleep 3 }
function Offline { Set-Disk $k.Number -IsOffline $true; Start-Sleep 3 }
# the letter of the only partition of the disk
function Letter { "$((Get-Partition -DiskNumber $k.Number | ? Type -ne Reserved | select -First 1).DriveLetter)".Trim([char]0, ' ') }
