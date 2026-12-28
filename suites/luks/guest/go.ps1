. C:\t\note.ps1; . C:\t\driver.ps1
trap { Note "ERROR $_ line $($_.InvocationInfo.ScriptLineNumber)"; continue }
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
  public static string Magic(string p) { var b = VirtualAlloc(IntPtr.Zero, (IntPtr)65536, 0x3000, 4); int x; var ov = new NativeOverlapped(); using (var h = Open(p, 0x80000000)) if (!ReadFile(h, b, 4096, out x, ref ov)) return "error " + Marshal.GetLastWin32Error(); return Marshal.ReadInt16(b, 1024 + 56).ToString("x") + " " + Marshal.ReadInt32(b, 0).ToString("x"); }
  public static string Write(string p) { var b = VirtualAlloc(IntPtr.Zero, (IntPtr)65536, 0x3000, 4); int x; var ov = new NativeOverlapped(); ov.OffsetLow = 8192; try { using (var h = Open(p, 0xC0000000)) return WriteFile(h, b, 4096, out x, ref ov) ? "WRITTEN" : "refused"; } catch (Win32Exception) { return "refused"; } }
  public static long Length(string p) { var o = new byte[8]; int r; using (var h = Open(p, 0x80000000)) return DeviceIoControl(h, 0x7405C, null, 0, o, 8, out r, IntPtr.Zero) ? BitConverter.ToInt64(o, 0) : -Marshal.GetLastWin32Error(); }
  [DllImport("kernel32", CharSet=CharSet.Unicode)] static extern int QueryDosDeviceW(string n, System.Text.StringBuilder b, int m);
  public static string Target(string n) { var b = new System.Text.StringBuilder(500); QueryDosDeviceW(n, b, 500); return b.ToString(); }
}
'@
Start-Ext2Fsd
Copy-Item C:\t\extkey.dll C:\Windows\System32; $p = Start-Process regsvr32 '/s C:\Windows\System32\extkey.dll' -PassThru -Wait; check 'registration' $p.ExitCode 0
$sha = [Security.Cryptography.SHA256]::Create()
function Differ($l) { $n = 0; $c = 0; $t = Get-Date; foreach ($x in [IO.File]::ReadAllLines('C:\t\FILES.txt')) { $h, $f = $x -split '  ', 2; $c++; $g = try { $s = [IO.File]::OpenRead("${l}:\" + $f.Replace('/', '\')); [BitConverter]::ToString($sha.ComputeHash($s)).Replace('-', '').ToLower(); $s.Close() } catch { "$_" }; if ($g -ne $h) { $n++; if ($n -le 2) { Note "   $f : $g" } } }; Note "$c files in $([int]((Get-Date) - $t).TotalMilliseconds) ms"; $n }
$shell = New-Object -ComObject Shell.Application
function Pc { $shell.NameSpace(0).ParseName('::{20D04FE0-3AEA-1069-A2D8-08002B30309D}') }
function Item($l) { $shell.NameSpace(17).Items() | ? { $_.Path -eq "${l}:\" } }
function Menu($i) { $t = Get-Date; $m = @($i.Verbs() | % { $_.Name.Replace('&', '') } | ? { $_ }); Note "menu in $([int]((Get-Date) - $t).TotalMilliseconds) ms: $($m -join ' / ')"; (@($m | ? { $_ -match '^(Unlock.*|Lock)$' }) -join ' ') }
function Type-It($s) { foreach ($c in $s.ToCharArray()) { Note "KEY $(if ($c -eq '-') { 'minus' } else { $c })"; Start-Sleep -Milliseconds 700 }; Note 'KEY ret' }
function Unlock($i, $s, $wait) { $i.InvokeVerb('extluksunlock'); Start-Sleep 10; Type-It $s; Start-Sleep $wait }
function Fs($l) { try { [IO.DriveInfo]::new($l).DriveFormat } catch { 'none' } }
function Online($d) { $script:k = Get-Disk | ? { "$($_.SerialNumber)".Trim() -eq $d }; Note "=== $d disk $($k.Number)"; Set-Disk $k.Number -IsOffline $false; Start-Sleep 4 }
function Offline { Set-Disk $k.Number -IsOffline $true; Start-Sleep 3 }
# the letter of the only partition of the disk
function Letter { "$((Get-Partition -DiskNumber $k.Number | ? Type -ne Reserved | select -First 1).DriveLetter)".Trim([char]0, ' ') }
Note "language $([Globalization.CultureInfo]::CurrentUICulture.Name)"
check 'menu of C' (Menu (Item C)) ''; check 'menu of This PC without LUKS' (Menu (Pc)) ''

On L1; $l = 'X'; check 'L1 locked' (Fs X) none; check 'menu locked' (Menu (Item X)) 'Unlock with Ext2Fsd...'; check 'menu of This PC' (Menu (Pc)) 'Unlock with Ext2Fsd'; $whole = [R]::Length('\\.\X:')
(Item X).InvokeVerb('extluksunlock'); Start-Sleep 12; Note 'SHOT prompt'; Start-Sleep 4; Note 'KEY esc'; Start-Sleep 5; check 'cancelled' (Fs X) none
Unlock (Item X) 'faux-mot1' 25; Note 'SHOT wrong'; Start-Sleep 4; check 'wrong passphrase' (Fs X) none
Type-It 'premier-mot1'; Start-Sleep 20; Note 'SHOT unlocked'; Start-Sleep 4; check 'L1 unlocked' (Fs X) EXT4; check 'L1 files that differ' (Differ X) 0; check 'menu unlocked' (Menu (Item X)) 'Lock'
check 'L1 random reads' ([R]::Storm('X:\big\big.bin', 8, 60)) ok
check 'volume read directly' ([R]::Magic('\\.\X:')) 'ffffef53 0'; $len = [R]::Length('\\.\X:'); check 'length without the header' ($whole - $len) 2097152
foreach ($b in @{ w = 'create'; d = { [IO.File]::WriteAllText('X:\new.txt', 'x') } }, @{ w = 'change'; d = { [IO.File]::OpenWrite('X:\big\big.bin').Close() } }, @{ w = 'delete'; d = { [IO.File]::Delete('X:\big\big.bin') } }) { $e = try { & $b.d; 'done' } catch { 'refused' }; check "$($b.w) refused" $e refused }; check 'direct write' ([R]::Write('\\.\X:')) refused
Note "dismount: $(fsutil volume dismount X: 2>&1)"; Start-Sleep 2; check 'still unlocked after a dismount' (Fs X) EXT4; check 'files that differ after a dismount' (Differ X) 0
Note "chkdsk: $((cmd /c 'chkdsk X: 2>&1') -join ' / ')"; Note "defrag: $((defrag X: /L 2>&1) -join ' / ')"; check 'files after them' (Differ X) 0
$f = [IO.File]::OpenRead('X:\big\big.bin'); (Item X).InvokeVerb('extlukslock'); Start-Sleep 9; Note 'SHOT busy'; Start-Sleep 4; Note 'KEY ret'; Start-Sleep 4; check 'not locked, a file is open' (Fs X) EXT4
(Item X).InvokeVerb('extlukslock'); Start-Sleep 9; Note 'KEY y'; Start-Sleep 6; check 'locked anyway' (Fs X) none; $f.Position = 50000000; $e = try { $x = New-Object byte[] 65536; "read $($f.Read($x, 0, 65536))" } catch { 'refused' }; Note "open file after the lock: $e"; try { $f.Close() } catch { }
check 'menu locked again' (Menu (Item X)) 'Unlock with Ext2Fsd...'; Unlock (Item X) 'deux-mot2' 20; check 'second passphrase' (Differ X) 0
Off; On L1; check 'locked after the disk was away' (Fs X) none; Off

# partitions of Linux, without a letter, from This PC
foreach ($d in @('L2', 'premier-mot1', 'EXT4', 45), @('L3', 'deux-mot2', 'EXT3', 25)) { $n = $d[0]; Online $n; check "$n no letter" (Letter) ''; check "$n menu of This PC" (Menu (Pc)) 'Unlock with Ext2Fsd'
  Unlock (Pc) $d[1] $d[3]; Note "SHOT $n"; Start-Sleep 4; $l = Letter; if (!$l) { $l = 'DEFGHIJKLMNOPQRSTUVWYZ'.ToCharArray() | ? { [R]::Target("${_}:") -match 'HarddiskVolume' } | select -Last 1 }; Note "letter $l"; check "$n unlocked" (Fs $l) $d[2]; check "$n files that differ" (Differ $l) 0; check "$n random reads" ([R]::Storm("${l}:\big\big.bin", 8, 40)) ok
  check "$n menu" (Menu (Item $l)) 'Lock'; Note "items: $(($shell.NameSpace(17).Items() | % Path) -join ' ')"; (Item $l).InvokeVerb('extlukslock'); Start-Sleep 8; Note "SHOT $n locked"; Start-Sleep 3; check "$n no letter left" ([R]::Target("${l}:")) ''; check "$n locked" (Fs $l) none
  Unlock (Pc) $d[1] $d[3]; $l = 'DEFGHIJKLMNOPQRSTUVWYZ'.ToCharArray() | ? { [R]::Target("${_}:") -match 'HarddiskVolume' -and (Fs $_) -like 'EXT*' } | select -First 1; check "$n unlocked again" (Differ $l) 0; Offline; check "$n gone" (Fs $l) none; Online $n; check "$n locked after it was away" (Menu (Pc)) 'Unlock with Ext2Fsd'; Offline }

# what this driver doesn't read stays locked
Online LX; Unlock (Pc) 'premier-mot1' 25; Note 'SHOT content'; Start-Sleep 4; Note 'KEY ret'; Start-Sleep 3; check 'LX still locked' (Menu (Pc)) 'Unlock with Ext2Fsd'; Offline
Online LC; (Pc).InvokeVerb('extluksunlock'); Start-Sleep 10; Note 'SHOT cipher'; Start-Sleep 4; Note 'KEY ret'; Start-Sleep 3; check 'LC still locked' (Menu (Pc)) 'Unlock with Ext2Fsd'; Offline
# two at once, and the real menu
Online L2; Online L3; Note '=== the Explorer'; $null = Start-Process explorer 'shell:Desktop' -PassThru; Start-Sleep 10; $win = $shell.Windows() | select -Last 1; $win.Navigate('::{20D04FE0-3AEA-1069-A2D8-08002B30309D}'); Start-Sleep 5; Note 'SHOT computer'; Start-Sleep 3; try { $win.Quit() } catch { }
foreach ($d in 'L2', 'L3') { $k = Get-Disk | ? { "$($_.SerialNumber)".Trim() -eq $d }; Offline }
$p = Start-Process regsvr32 '/s /u C:\Windows\System32\extkey.dll' -PassThru -Wait; check 'unregistration' $p.ExitCode 0; check 'nothing left in the registry' (Test-Path 'Registry::HKLM\SOFTWARE\Classes\CLSID\{20D04FE0-3AEA-1069-A2D8-08002B30309D}\shellex\ContextMenuHandlers\Ext2Fsd') False
Note "failed: $bad"; Note ' FIN'
