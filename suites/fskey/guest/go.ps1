. C:\t\note.ps1; . C:\t\driver.ps1
trap { Note "ERROR $_ line $($_.InvocationInfo.ScriptLineNumber)"; continue }
Add-Type -ReferencedAssemblies System.Core @'
using System; using System.IO; using System.Runtime.InteropServices; using System.Security.Cryptography; using System.ComponentModel; using Microsoft.Win32.SafeHandles; using System.Threading; using System.Collections.Generic;
public static class K {
  [DllImport("kernel32", SetLastError=true, CharSet=CharSet.Unicode)] static extern SafeFileHandle CreateFileW(string n, uint a, uint s, IntPtr sec, uint d, uint f, IntPtr t);
  [DllImport("kernel32", SetLastError=true)] static extern bool DeviceIoControl(SafeFileHandle h, uint c, byte[] i, int il, byte[] o, int ol, out int r, IntPtr ov);
  [DllImport("kernel32", SetLastError=true)] static extern bool ReadFile(SafeFileHandle h, IntPtr b, int n, out int r, IntPtr ov);
  [DllImport("kernel32", SetLastError=true, EntryPoint="ReadFile")] static extern bool ReadAt(SafeFileHandle h, IntPtr b, int n, out int r, ref NativeOverlapped ov);
  [DllImport("kernel32")] static extern IntPtr VirtualAlloc(IntPtr a, IntPtr n, uint t, uint p);
  static SafeFileHandle Open(string p, uint a, uint f) { if (p.Length > 250) p = @"\\?\" + p; var h = CreateFileW(p, a, 7, IntPtr.Zero, 3, f, IntPtr.Zero); if (h.IsInvalid) throw new Win32Exception(Marshal.GetLastWin32Error()); return h; }
  public static byte[] Out;
  // the test program that gives a key to the driver: 1 add, 2 remove. Returns the Win32 error
  public static int Send(string path, int command, byte[] key, byte[] id) {
    var q = new byte[96]; BitConverter.GetBytes(0x454B4559).CopyTo(q, 0); BitConverter.GetBytes(command).CopyTo(q, 4);
    if (key != null) { BitConverter.GetBytes(key.Length).CopyTo(q, 8); key.CopyTo(q, 12); } if (id != null) id.CopyTo(q, 76);
    Out = new byte[96]; int r; using (var h = Open(path, 0, 0x02000000)) return DeviceIoControl(h, 0x920D0, q, 96, Out, 96, out r, IntPtr.Zero) ? 0 : Marshal.GetLastWin32Error(); }
  static string Hex(SHA256 s) { s.TransformFinalBlock(new byte[0], 0, 0); return BitConverter.ToString(s.Hash).Replace("-", "").ToLower(); }
  public static string Hash(string p) { if (p.Length > 250) return Raw(p, 65536); using (var s = SHA256.Create()) using (var f = new FileStream(p, FileMode.Open, FileAccess.Read, FileShare.ReadWrite)) return BitConverter.ToString(s.ComputeHash(f)).Replace("-", "").ToLower(); }
  // without the cache, chunk is a multiple of 512 and not always of the block
  public static string Raw(string p, int chunk) { IntPtr b = VirtualAlloc(IntPtr.Zero, (IntPtr)chunk, 0x3000, 4); var m = new byte[chunk]; int r;
    using (var s = SHA256.Create()) using (var h = Open(p, 0x80000000, 0x20000000)) { while (true) { if (!ReadFile(h, b, chunk, out r, IntPtr.Zero)) { int e = Marshal.GetLastWin32Error(); if (e == 38) break; throw new Win32Exception(e); } if (r == 0) break; Marshal.Copy(b, m, 0, r); s.TransformBlock(m, 0, r, m, 0); if (r < chunk) break; } return Hex(s); } }
  public static string Map(string p) { long n = new FileInfo(p).Length; using (var s = SHA256.Create()) using (var f = new FileStream(p, FileMode.Open, FileAccess.Read)) using (var m = System.IO.MemoryMappedFiles.MemoryMappedFile.CreateFromFile(f, null, 0, System.IO.MemoryMappedFiles.MemoryMappedFileAccess.Read, HandleInheritability.None, false)) using (var v = m.CreateViewStream(0, n, System.IO.MemoryMappedFiles.MemoryMappedFileAccess.Read)) { var b = new byte[70001]; int r; while ((r = v.Read(b, 0, b.Length)) > 0) s.TransformBlock(b, 0, r, b, 0); return Hex(s); } }
  // threads that read the same files at random places, cached or not, compared with good
  public static string Storm(string[] files, int threads, int seconds) { var good = new Dictionary<string, byte[]>(); foreach (var f in files) good[f] = File.ReadAllBytes(f); long bad = 0, done = 0; string err = ""; var end = DateTime.Now.AddSeconds(seconds); var ts = new List<Thread>();
    for (int t = 0; t < threads; t++) { int id = t; var th = new Thread(() => { try { var r = new Random(id); IntPtr b = VirtualAlloc(IntPtr.Zero, (IntPtr)131072, 0x3000, 4); var m = new byte[131072];
        while (DateTime.Now < end) { var f = files[r.Next(files.Length)]; var g = good[f]; using (var h = Open(f, 0x80000000, (id & 1) == 0 ? 0x20000000u : 0u)) for (int i = 0; i < 20; i++) { long o = (long)(r.NextDouble() * g.Length) & ~511L; int n = 512 * r.Next(1, 256), x; var ov = new NativeOverlapped(); ov.OffsetLow = (int)o; ov.OffsetHigh = (int)(o >> 32); if (!ReadAt(h, b, n, out x, ref ov)) { int e = Marshal.GetLastWin32Error(); if (e == 38) continue; throw new Win32Exception(e); } Marshal.Copy(b, m, 0, x); if (x != Math.Min(n, g.Length - o)) Interlocked.Increment(ref bad); for (int k = 0; k < x; k++) if (m[k] != g[o + k]) { Interlocked.Increment(ref bad); break; } Interlocked.Increment(ref done); } } } catch (Exception e) { err = e.ToString(); } }); ts.Add(th); th.Start(); }
    foreach (var th in ts) th.Join(); return bad + " wrong" + (err == "" ? "" : ", " + err) + "|" + done; }
}
'@
function Try-It($b) { try { $null = & $b; 0 } catch { $x = $_.Exception; while ($x.InnerException) { $x = $x.InnerException }; if ($x -is [ComponentModel.Win32Exception]) { $x.NativeErrorCode } elseif (($x.HResult -band 0xffff0000L) -eq 0x80070000L) { $x.HResult -band 0xffff } else { "$($x.GetType().Name) $('{0:x}' -f $x.HResult)" } } }
$k1 = [byte[]](0..63); $k2 = [byte[]](100..163); $k3 = [byte[]](200..231); $wrong = [byte[]](1..64)
Start-Ext2Fsd
foreach ($n in 'V2', 'V1', 'SMALL') { On $n; $p = 'X:\private'; $all = [IO.File]::ReadAllLines("C:\t\$n.txt") | % { $h, $q = $_ -split '  ', 2; [pscustomobject]@{ H = $h; P = 'X:\' + $q.Replace('/', '\') } }; $files = @($all | ? { $_.H.Length -eq 64 }); $mine = @($files | ? { $_.P -like 'X:\private\*' })
  check "$n list without the key" (Try-It { [IO.Directory]::GetFileSystemEntries($p) }) 6002; check "$n read without the key" (Try-It { [IO.File]::ReadAllBytes($mine[0].P) }) 6002
  check "$n key too short" ([K]::Send('X:\', 1, [byte[]](1..31), $null)) 87; check "$n wrong key on the directory" ([K]::Send($p, 1, $wrong, $null)) 86; check "$n key on a normal directory" ([K]::Send('X:\lost+found', 1, $k1, $null)) 6007
  check "$n still locked" (Try-It { [IO.Directory]::GetFileSystemEntries($p) }) 6002; check "$n wrong key on the volume" ([K]::Send('X:\', 1, $wrong, $null)) 0; check "$n locked with another key" (Try-It { [IO.Directory]::GetFileSystemEntries($p) }) 6002
  check "$n key" ([K]::Send($p, 1, $k1, $null)) 0; $id = [byte[]]([K]::Out[76..91]); Note "identifier $([BitConverter]::ToString($id))"; check "$n key not returned" (@([K]::Out[12..75] | ? { $_ }).Count) 0; check "$n second key still needed" (Try-It { [IO.Directory]::GetFileSystemEntries('X:\second') }) 6002
  check "$n key 2 on the volume" ([K]::Send('X:\', 1, $k2, $null)) 0; if ($n -ne 'V1') { check "$n short key" ([K]::Send('X:\short key', 1, $k3, $null)) 0 }
  # names
  $seen = New-Object Collections.Generic.List[string]; function Walk($d) { foreach ($e in [IO.Directory]::GetFileSystemEntries($d)) { $seen.Add($e); if ([IO.Directory]::Exists($e) -and !([IO.File]::GetAttributes($e) -band 1024)) { Walk $e } } }; Walk $p
  $want = @($all | ? { $_.P -like 'X:\private\*' } | % P); $diff = @(Compare-Object $want $seen -CaseSensitive); check "$n names ($($want.Count) in Linux) that differ" $diff.Count 0; $diff | select -First 8 | % { Note "   $($_.SideIndicator) $($_.InputObject)" }
  # contents
  $w = 0; $t = Get-Date; foreach ($f in $files) { $g = try { [K]::Hash($f.P) } catch { "$($_.Exception.InnerException.Message)" }; if ($g -ne $f.H) { $w++; if ($w -le 8) { Note "   $($f.P): $g" } } }; check "$n files ($($files.Count)) that differ" $w 0; Note "read in $([int]((Get-Date) - $t).TotalSeconds) s"
  $some = @($mine | ? { $_.P -notlike '*\many\*' -and $_.P -notlike '*link*' }); foreach ($c in 512, 3584, 65536, 1049088) { $w = 0; foreach ($f in $some) { if ($c -eq 512 -and $f.P -like '*\big.bin') { continue }; $g = try { [K]::Raw($f.P, $c) } catch { "$($_.Exception.InnerException.Message)" }; if ($g -ne $f.H) { $w++; if ($w -le 4) { Note "   $($f.P): $g" } } }; check "$n not cached by $c, that differ" $w 0 }
  $w = 0; foreach ($f in $some) { if ($f.P.Length -lt 250 -and (Get-Item -LiteralPath $f.P).Length) { $g = try { [K]::Map($f.P) } catch { "$($_.Exception.InnerException.Message)" }; if ($g -ne $f.H) { $w++; if ($w -le 4) { Note "   $($f.P): $g" } } } }; check "$n mapped, that differ" $w 0
  check "$n name in capitals" (Test-Path 'X:\PRIVATE\upper.txt') $true; check "$n name that doesn't exist" (Try-It { [IO.File]::ReadAllBytes("$p\nothing") }) 2; check "$n directory link" ([IO.File]::Exists("$p\link to a directory\last\end.bin")) $true; check "$n pattern" (@([IO.Directory]::GetFiles("$p\many", '*77*')).Count) (@(0..1499 | ? { "$_" -like '*77*' }).Count)
  $l = (cmd /c "dir /al ""$p"" 2>&1") -join "`n"; check "$n target of a link" ($l -match 'long link \[[^\]]*sub\\deeper\\last\\end.bin\]') $true
  $r = [K]::Storm(@("$p\big.bin", "$p\fragments.bin", "$p\holes.bin", "$p\size300001.bin"), 8, 30) -split '\|'; check "$n 8 threads" $r[0] '0 wrong'; Note "$($r[1]) reads"
  $t = Get-Date; $null = [K]::Raw("$p\big.bin", 1048576); $a = ((Get-Date) - $t).TotalMilliseconds; Note "30 MB not cached: $([int]$a) ms"
  if ((Get-Content C:\t\mode.txt) -eq 'write') { check "$n write" (Try-It { [IO.File]::WriteAllText("$p\x.txt", 'x') }) 0; check "$n delete" (Try-It { [IO.File]::Delete("$p\x.txt") }) 0 }
  else { check "$n write refused" (Try-It { [IO.File]::WriteAllText("$p\x.txt", 'x') }) 19 }
  # lock again
  $o = [IO.File]::OpenRead("$p\size65537.bin"); $zero = New-Object byte[] 16; check "$n lock" ([K]::Send('X:\', 2, $null, $zero)) 0; check "$n still open" ([BitConverter]::ToInt32([K]::Out, 92)) 1; check "$n open file still readable" (Try-It { $o.ReadByte() }) 0; check "$n open again while locked" (Try-It { [IO.File]::ReadAllBytes("$p\size65537.bin") }) 6002; $o.Close()
  check "$n list after lock" (Try-It { [IO.Directory]::GetFileSystemEntries($p) }) 6002; check "$n read after lock" (Try-It { [IO.File]::ReadAllBytes($mine[0].P) }) 6002; check "$n lock without a key" ([K]::Send('X:\', 2, $null, $zero)) 1168; check "$n key again" ([K]::Send($p, 1, $k1, $null)) 0; check "$n read again" ([K]::Hash("$p\big.bin")) ($files | ? P -eq "$p\big.bin").H
  # a disk that comes back is locked
  Off; On $n; check "$n locked after it was removed" (Try-It { [IO.Directory]::GetFileSystemEntries($p) }) 6002; check "$n key after it came back" ([K]::Send($p, 1, $k1, $null)) 0; check "$n read" ([K]::Hash("$p\fragments.bin")) ($files | ? P -eq "$p\fragments.bin").H; Off }
Note "failed: $bad"; Note ' FIN'
