. C:\t\note.ps1; . C:\t\driver.ps1
trap { Note "ERROR $_ line $($_.InvocationInfo.ScriptLineNumber)"; continue }
Add-Type -ReferencedAssemblies System.Core @'
using System; using System.IO; using System.IO.MemoryMappedFiles; using System.Runtime.InteropServices; using System.Security.Cryptography; using System.ComponentModel; using Microsoft.Win32.SafeHandles; using System.Threading; using System.Collections.Generic;
public static class K {
  [DllImport("kernel32", SetLastError=true, CharSet=CharSet.Unicode)] static extern SafeFileHandle CreateFileW(string n, uint a, uint s, IntPtr sec, uint d, uint f, IntPtr t);
  [DllImport("kernel32", SetLastError=true)] static extern bool DeviceIoControl(SafeFileHandle h, uint c, byte[] i, int il, byte[] o, int ol, out int r, IntPtr ov);
  [DllImport("kernel32", SetLastError=true)] static extern bool WriteFile(SafeFileHandle h, IntPtr b, int n, out int r, ref NativeOverlapped ov);
  [DllImport("kernel32", SetLastError=true)] static extern bool ReadFile(SafeFileHandle h, IntPtr b, int n, out int r, ref NativeOverlapped ov);
  [DllImport("kernel32")] static extern IntPtr VirtualAlloc(IntPtr a, IntPtr n, uint t, uint p);
  [DllImport("kernel32", SetLastError=true, CharSet=CharSet.Unicode)] static extern bool MoveFileExW(string a, string b, uint f);
  [DllImport("kernel32", SetLastError=true, CharSet=CharSet.Unicode)] static extern bool CreateHardLinkW(string a, string b, IntPtr s);
  [DllImport("ntdll")] static extern int NtSetEaFile(SafeFileHandle h, IntPtr[] io, byte[] b, int n);
  static SafeFileHandle Open(string p, uint a, uint d, uint f) { var h = CreateFileW(p, a, 7, IntPtr.Zero, d, f, IntPtr.Zero); if (h.IsInvalid) throw new Win32Exception(Marshal.GetLastWin32Error()); return h; }
  public static int Send(string path, int command, byte[] key) { var q = new byte[96]; BitConverter.GetBytes(0x454B4559).CopyTo(q, 0); BitConverter.GetBytes(command).CopyTo(q, 4); if (key != null) { BitConverter.GetBytes(key.Length).CopyTo(q, 8); key.CopyTo(q, 12); }
    var o = new byte[96]; int r; using (var h = Open(path, 0, 3, 0x02000000)) return DeviceIoControl(h, 0x920D0, q, 96, o, 96, out r, IntPtr.Zero) ? 0 : Marshal.GetLastWin32Error(); }
  public static int Move(string a, string b, uint f) { return MoveFileExW(a, b, f) ? 0 : Marshal.GetLastWin32Error(); }
  public static int Link(string a, string b) { return CreateHardLinkW(a, b, IntPtr.Zero) ? 0 : Marshal.GetLastWin32Error(); }
  public static string Ea(string p, string name, string value) { var b = new byte[8 + name.Length + 1 + value.Length]; b[5] = (byte)name.Length; b[6] = (byte)value.Length; System.Text.Encoding.ASCII.GetBytes(name).CopyTo(b, 8); System.Text.Encoding.ASCII.GetBytes(value).CopyTo(b, 9 + name.Length); using (var h = Open(p, 0x40000000, 3, 0)) return NtSetEaFile(h, new IntPtr[2], b, b.Length).ToString("x"); }
  public static string Sha(byte[] b) { using (var s = SHA256.Create()) return BitConverter.ToString(s.ComputeHash(b)).Replace("-", "").ToLower(); }
  public static string Hash(string p) { using (var s = SHA256.Create()) using (var f = new FileStream(p, FileMode.Open, FileAccess.Read, FileShare.ReadWrite)) return BitConverter.ToString(s.ComputeHash(f)).Replace("-", "").ToLower(); }
  static byte[] Direct(string p, long len) { IntPtr b = VirtualAlloc(IntPtr.Zero, (IntPtr)1048576, 0x3000, 4); var o = new byte[len]; using (var h = Open(p, 0x80000000, 3, 0x20000000)) for (long at = 0; at < len; ) { int r; var ov = new NativeOverlapped(); ov.OffsetLow = (int)at; if (!ReadFile(h, b, 1048576, out r, ref ov)) throw new Win32Exception(Marshal.GetLastWin32Error()); if (r == 0) break; Marshal.Copy(b, o, (int)at, (int)Math.Min(r, len - at)); at += r; } VirtualFree(b, IntPtr.Zero, 0x8000); return o; }
  [DllImport("kernel32")] static extern bool VirtualFree(IntPtr a, IntPtr n, uint t);
  static int Differ(byte[] a, byte[] b, int n) { for (int i = 0; i < n; i++) if (a[i] != b[i]) return i; return -1; }
  // every thread changes files of its own at random, in all the ways, and compares them with a copy in memory
  public static Dictionary<string, string> Sums; public static long Ops;
  public static string Storm(string dir, int threads, int seconds, int max) { var err = new List<string>(); Sums = new Dictionary<string, string>(); Ops = 0; var end = DateTime.Now.AddSeconds(seconds); var ts = new List<Thread>();
    for (int t = 0; t < threads; t++) { int id = t; var th = new Thread(() => { string what = ""; try { var r = new Random(id * 77 + 5); IntPtr raw = VirtualAlloc(IntPtr.Zero, (IntPtr)262144, 0x3000, 4); var path = new string[3]; var data = new byte[3][]; for (int i = 0; i < 3; i++) { path[i] = dir + "\\storm " + id + " " + i + ".bin"; data[i] = new byte[0]; File.WriteAllBytes(path[i], data[i]); }
        while (DateTime.Now < end) { int i = r.Next(3), op = r.Next(9); var d = data[i]; var p = path[i]; int o = r.Next(0, Math.Min(max, d.Length + 20000)), n = r.Next(1, 100000); if (o + n > max) n = Math.Max(1, max - o); var b = new byte[n]; r.NextBytes(b); what = p + " op " + op + " at " + o + " length " + n + " size " + d.Length;
          if (op <= 2) { using (var f = new FileStream(p, FileMode.Open, FileAccess.ReadWrite, FileShare.ReadWrite, 4096, op == 2 ? FileOptions.WriteThrough : 0)) { f.Seek(o, SeekOrigin.Begin); f.Write(b, 0, n); } if (o + n > d.Length) Array.Resize(ref d, o + n); b.CopyTo(d, o); }
          else if (op <= 4) { o &= ~511; n = Math.Min((n + 511) & ~511, 262144); b = new byte[n]; r.NextBytes(b); Marshal.Copy(b, 0, raw, n); int x; var ov = new NativeOverlapped(); ov.OffsetLow = o; using (var h = Open(p, 0xC0000000, 3, 0x20000000)) if (!WriteFile(h, raw, n, out x, ref ov) || x != n) throw new Win32Exception(Marshal.GetLastWin32Error()); if (o + n > d.Length) Array.Resize(ref d, o + n); b.CopyTo(d, o); }
          else if (op == 5) { using (var f = new FileStream(p, FileMode.Open, FileAccess.ReadWrite, FileShare.ReadWrite)) f.SetLength(o); Array.Resize(ref d, o); }
          else if (op == 6 && d.Length > 0) { o = r.Next(d.Length); n = Math.Min(n, d.Length - o); using (var f = new FileStream(p, FileMode.Open, FileAccess.ReadWrite, FileShare.ReadWrite)) using (var m = MemoryMappedFile.CreateFromFile(f, null, 0, MemoryMappedFileAccess.ReadWrite, HandleInheritability.None, false)) using (var v = m.CreateViewAccessor(o, n)) { v.WriteArray(0, b, 0, n); if ((n & 1) == 0) v.Flush(); } Array.Copy(b, 0, d, o, n); }
          else if (op == 7) { File.WriteAllBytes(p, b); d = b; }
          else { var g = (n & 1) == 0 ? Direct(p, d.Length) : File.ReadAllBytes(p); if (g.Length != d.Length) throw new Exception("length " + g.Length); int w = Differ(g, d, d.Length); if (w >= 0) throw new Exception("wrong at " + w); }
          data[i] = d; Interlocked.Increment(ref Ops); }
        for (int i = 0; i < 3; i++) { what = path[i] + " end"; var g = File.ReadAllBytes(path[i]); if (Sha(g) != Sha(data[i])) throw new Exception("wrong"); lock (Sums) Sums[path[i]] = Sha(data[i]); }
      } catch (Exception e) { lock (err) err.Add(what + ": " + e.Message); } }); ts.Add(th); th.Start(); }
    foreach (var th in ts) th.Join(); return err.Count == 0 ? "ok" : string.Join(" ; ", err.ToArray()); }
}
'@
function Try-It($b) { try { $null = & $b; 0 } catch { $x = $_.Exception; while ($x.InnerException) { $x = $x.InnerException }; if ($x -is [ComponentModel.Win32Exception]) { $x.NativeErrorCode } elseif (($x.HResult -band 0xffff0000L) -eq 0x80070000L) { $x.HResult -band 0xffff } else { "$($x.GetType().Name) $('{0:x}' -f $x.HResult)" } } }
$k1 = [byte[]](0..63); $k2 = [byte[]](100..163); $rnd = New-Object Random 3; $mark = [Text.Encoding]::ASCII.GetBytes('SECRET-MARK-IN-CLEAR ' * 60)
$want = @{}; $links = @{}
function Bytes($n, $m) { $b = New-Object byte[] $n; $rnd.NextBytes($b); if ($m -and $n -gt 5000) { $mark.CopyTo($b, 100) }; , $b }
function Put($p, $n) { $b = Bytes $n ($p -notlike "X:\normal*"); [IO.File]::WriteAllBytes($p, $b); $want[$p] = [K]::Sha($b) }
Start-Ext2Fsd
foreach ($n in 'V2', 'V1', 'SMALL', 'BLOCKS') { On $n; $p = 'X:\private'; $want = @{}; $links = @{}
  check "$n flag read-only" (((Get-Volume X -EA 0) -ne $null) -and !(Test-Path X:\normal)) False
  check "$n create in a locked directory" (Try-It { [IO.File]::WriteAllText("$p\x.txt", 'x') }) 6002; check "$n directory in a locked directory" (Try-It { $null = [IO.Directory]::CreateDirectory("$p\d") }) 6002; Put 'X:\normal\first.bin' 100000; check "$n move to a locked directory" ([K]::Move('X:\normal\first.bin', "$p\first.bin", 0)) 6002
  check "$n key" ([K]::Send($p, 1, $k1)) 0; check "$n key 2" ([K]::Send('X:\', 1, $k2)) 0
  Get-ChildItem "$p\linux" -File | % { $want[$_.FullName] = [K]::Hash($_.FullName) }
  # names and sizes
  foreach ($i in 1..40 + 63, 64, 65, 120, 180, 238, 239, 240, 241) { $q = ('n' + 'abcdefghij' * 25).Substring(0, $i); if ($p.Length + $i -lt 255) { Put "$p\$q" ($i * 131) } }
  foreach ($i in 0, 1, 15, 16, 17, 511, 512, 513, 1023, 1024, 1025, 4095, 4096, 4097, 65535, 65536, 65537, 3000001) { Put "$p\size $i.bin" $i }
  foreach ($q in 'Été à la plage.txt', '日本語のファイル.txt', 'UPPER.TXT', 'photo.jpeg') { Put "$p\$q" 9999 }
  Put "$p\linux\change me.bin" 12345; $f = [IO.File]::Open("$p\linux\old.bin", 'Open', 'ReadWrite'); $null = $f.Seek(1000, 'Begin'); $f.Write($mark, 0, $mark.Length); $f.Close(); $want["$p\linux\old.bin"] = [K]::Hash("$p\linux\old.bin")
  check "$n attribute" ([K]::Ea("$p\linux\old.bin", 'color', 'red')) 0; check "$n read after the attribute" ([K]::Hash("$p\linux\old.bin")) $want["$p\linux\old.bin"]
  # directories
  $null = mkdir "$p\sub\deeper\last", "$p\empty", "$p\many"; Put "$p\sub\deeper\last\end.bin" 70000; foreach ($i in 0..1199) { $q = "$p\many\file number $i of many.txt"; [IO.File]::WriteAllText($q, "$i"); $want[$q] = [K]::Sha([Text.Encoding]::ASCII.GetBytes("$i")) }
  foreach ($i in 0..1199) { $q = "$p\many\file number $i of many.txt"; if ($i % 3 -eq 0) { [IO.File]::Delete($q); $want.Remove($q) } elseif ($i % 3 -eq 1) { $z = "$p\many\renamed $i"; [IO.File]::Move($q, $z); $want[$z] = $want[$q]; $want.Remove($q) } }
  check "$n many files" (@([IO.Directory]::GetFiles("$p\many")).Count) 800; check "$n directory not empty" (Try-It { [IO.Directory]::Delete("$p\many") }) 145
  [IO.Directory]::Move("$p\sub\deeper", "$p\moved deeper"); $want["$p\moved deeper\last\end.bin"] = $want["$p\sub\deeper\last\end.bin"]; $want.Remove("$p\sub\deeper\last\end.bin")
  $null = [K]::Move("$p\UPPER.TXT", "$p\Upper.txt", 0); $v = $want["$p\UPPER.TXT"]; $want.Remove("$p\UPPER.TXT"); $want["$p\Upper.txt"] = $v; check "$n case changed" (@([IO.Directory]::GetFiles($p, 'upper.txt'))[0]) "$p\Upper.txt"
  $null = mkdir "$p\removed"; [IO.File]::WriteAllText("$p\removed\a", 'a'); [IO.Directory]::Delete("$p\removed", $true); check "$n directory removed" (Test-Path "$p\removed") $false
  # replaced by a rename, as editors do it
  Put "$p\doc.txt" 30000; Put "$p\doc.tmp" 31000; [IO.File]::Replace("$p\doc.tmp", "$p\doc.txt", "$p\doc.bak"); $want["$p\doc.bak"] = $want["$p\doc.txt"]; $want["$p\doc.txt"] = $want["$p\doc.tmp"]; $want.Remove("$p\doc.tmp")
  # between directories
  check "$n rename from normal to encrypted" ([K]::Move('X:\normal\first.bin', "$p\first.bin", 0)) 17; check "$n move from normal to encrypted" ([K]::Move('X:\normal\first.bin', "$p\first.bin", 2)) 0; $want["$p\first.bin"] = $want['X:\normal\first.bin']; $want.Remove('X:\normal\first.bin')
  check "$n rename to another key" ([K]::Move("$p\first.bin", 'X:\second\first.bin', 0)) 17; check "$n move to another key" ([K]::Move("$p\first.bin", 'X:\second\first.bin', 2)) 0; $want['X:\second\first.bin'] = $want["$p\first.bin"]; $want.Remove("$p\first.bin")
  Put "$p\goes out.bin" 5000; check "$n rename from encrypted to normal" ([K]::Move("$p\goes out.bin", 'X:\normal\out.bin', 0)) 0; $want['X:\normal\out.bin'] = $want["$p\goes out.bin"]; $want.Remove("$p\goes out.bin"); check "$n rename back" ([K]::Move('X:\normal\out.bin', "$p\back.bin", 0)) 0; $want["$p\back.bin"] = $want['X:\normal\out.bin']; $want.Remove('X:\normal\out.bin')
  Put 'X:\normal\stays.bin' 3000; check "$n hard link" ([K]::Link("$p\sub\hard link", "$p\doc.txt")) 0; $want["$p\sub\hard link"] = $want["$p\doc.txt"]; check "$n hard link of a normal file" ([K]::Link("$p\no", 'X:\normal\stays.bin')) 17
  # links
  foreach ($i in 1, 20, 28, 40, 55, 60, 200) { $t = ('t' * 50 + '\') * 4; $t = $t.Substring(0, $i).TrimEnd('\') + 'z'; $null = cmd /c mklink "$p\link $i" $t 2>&1; $links["$p\link $i"] = $t }
  $null = cmd /c mklink "$p\good link" 'doc.txt' 2>&1; $links["$p\good link"] = 'doc.txt'; check "$n read through a link" ([K]::Hash("$p\good link")) $want["$p\doc.txt"]; $null = cmd /c mklink /d "$p\directory link" 'moved deeper\last' 2>&1; $links["$p\directory link"] = 'moved deeper\last'; check "$n through a directory link" ([IO.File]::Exists("$p\directory link\end.bin")) $true
  $null = cmd /c mklink "$p\link gone" 'doc.txt' 2>&1; cmd /c del "`"$p\link gone`""; check "$n link removed" ([IO.File]::Exists("$p\link gone")) $false
  # contents
  $null = mkdir "$p\storm"; $r = [K]::Storm("$p\storm", 6, 75, 1500000); check "$n random changes" $r ok; Note "$([K]::Ops) changes"; foreach ($e in [K]::Sums.GetEnumerator()) { $want[$e.Key] = $e.Value }
  # the same without encryption
  $null = mkdir 'X:\normal\storm'; $r = [K]::Storm('X:\normal\storm', 6, 40, 1500000); check "$n random changes, not encrypted" $r ok; Note "$([K]::Ops) changes"; foreach ($e in [K]::Sums.GetEnumerator()) { $want[$e.Key] = $e.Value }
  Put 'X:\normal\attribute.bin' 5000; check "$n attribute, not encrypted" ([K]::Ea('X:\normal\attribute.bin', 'color', 'red')) 0
  foreach ($i in 20, 58, 60, 200) { $t = ('t' * 50 + '\') * 4; $t = $t.Substring(0, $i).TrimEnd('\') + 'z'; $null = cmd /c mklink "X:\normal\link $i" $t 2>&1; $links["X:\normal\link $i"] = $t }
  $t = Get-Date; Put "$p\big.bin" 40000000; Write-VolumeCache X -EA 0; Note "40 MB in $([int]((Get-Date) - $t).TotalMilliseconds) ms"; $t = Get-Date; Put 'X:\normal\big.bin' 40000000; Write-VolumeCache X -EA 0; Note "40 MB not encrypted in $([int]((Get-Date) - $t).TotalMilliseconds) ms"
  # full
  $e = 0; $i = 0; $one = Bytes 8000000 $true; while (!$e -and $i -lt 90) { $e = Try-It { [IO.File]::WriteAllBytes("$p\fill $i", $one) }; $i++ }; check "$n volume full" $e 112; Note "$i files"; 0..$i | % { [IO.File]::Delete("$p\fill $_") }; Put "$p\after full.bin" 100000
  # all of it again, after the disk was away
  $w = 0; foreach ($q in $want.Keys) { $g = try { [K]::Hash($q) } catch { "$($_.Exception.InnerException.Message)" }; if ($g -ne $want[$q]) { $w++; if ($w -le 5) { Note "   $q : $g" } } }; check "$n files ($($want.Count)) that differ" $w 0
  check "$n lock" ([K]::Send('X:\', 2, $null)) 0; check "$n create after lock" (Try-It { [IO.File]::WriteAllText("$p\x.txt", 'x') }) 6002; check "$n create in a normal directory" (Try-It { [IO.File]::WriteAllText('X:\normal\y.txt', 'y') }) 0; [IO.File]::Delete('X:\normal\y.txt')
  Off; On $n; check "$n key after it came back" ([K]::Send($p, 1, $k1)) 0; check "$n key 2 after it came back" ([K]::Send('X:\second', 1, $k2)) 0
  $w = 0; foreach ($q in $want.Keys) { $g = try { [K]::Hash($q) } catch { "$($_.Exception.InnerException.Message)" }; if ($g -ne $want[$q]) { $w++; if ($w -le 5) { Note "   $q : $g" } } }; check "$n files that differ after it came back" $w 0
  foreach ($q in $links.Keys) { $g = try { "$(@((Get-Item -LiteralPath $q -Force -EA Stop).Target)[0])" } catch { "$_" }; if ($g -ne $links[$q]) { check "$n target of $q" $g $links[$q] } }
  $out = New-Object Collections.Generic.List[string]; foreach ($q in $want.Keys) { $out.Add("$($want[$q])  $($q.Substring(3).Replace('\', '/'))") }; foreach ($q in $links.Keys) { $out.Add("link>$($links[$q].Replace('\', '/'))  $($q.Substring(3).Replace('\', '/'))") }
  function Dirs($d) { foreach ($e in [IO.Directory]::GetDirectories($d)) { if (!([IO.File]::GetAttributes($e) -band 1024)) { $out.Add("dir  $($e.Substring(3).Replace('\', '/'))"); Dirs $e } } }; 'private', 'second', 'normal' | % { Dirs "X:\$_" }
  [IO.File]::WriteAllLines('X:\normal\expected.txt', $out); Off }
Note "failed: $bad"; Note ' FIN'
