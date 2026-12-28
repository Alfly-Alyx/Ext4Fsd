# dot-sourced: requests about the size of a partition, and our own programs
$MB = 1MB; $dev = '\\.\X:'
Add-Type -TypeDefinition @'
using System; using System.IO; using System.Runtime.InteropServices; using Microsoft.Win32.SafeHandles; using System.ComponentModel;
public static class Vol { [DllImport("kernel32", SetLastError=true, CharSet=CharSet.Unicode)] static extern SafeFileHandle CreateFileW(string n, uint a, uint s, IntPtr p, uint c, uint f, IntPtr t);
 [DllImport("kernel32", SetLastError=true)] static extern bool DeviceIoControl(SafeFileHandle h, uint c, byte[] i, int il, byte[] o, int ol, out int r, IntPtr v);
 public static string Ctl(string n, uint code, byte[] input, int outlen, out byte[] o) { o = new byte[outlen]; using (var h = CreateFileW(n, 0xC0000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero)) { if (h.IsInvalid) return "open: " + new Win32Exception().Message; int r;
   return DeviceIoControl(h, code, input, input.Length, o, outlen, out r, IntPtr.Zero) ? "ok" : new Win32Exception().NativeErrorCode + " " + new Win32Exception().Message; } }
 // IOCTL_DISK_GROW_PARTITION : PartitionNumber, BytesToGrow (negative to make it smaller)
 public static string Grow(string n, int part, long bytes) { var b = new byte[16]; BitConverter.GetBytes(part).CopyTo(b, 0); BitConverter.GetBytes(bytes).CopyTo(b, 8); byte[] o; return Ctl(n, 0x7C0D0, b, 0, out o); }
 public static string Extend(string n, long sectors) { byte[] o; return Ctl(n, 0x900F0, BitConverter.GetBytes(sectors), 0, out o); }
 public static long Len(string n) { byte[] o; return Ctl(n, 0x7405C, new byte[0], 8, out o) == "ok" ? BitConverter.ToInt64(o, 0) : -1; } }
'@

function Tool($w, $exe, $a, $want = 0) { $o = & cmd /c "C:\t\$exe $a 2>&1"; $script:rc = $LASTEXITCODE; Note "   | $(($o | ? { "$_".Trim() } | select -Last 2) -join ' | ')"; check $w ($rc -in $want) True }
function Files($l = 'X') { if (!(Test-Path "${l}:\all.md5")) { return 'not readable' }; $n = 0; $b = 0
  foreach ($x in [IO.File]::ReadAllLines("${l}:\all.md5")) { $h, $f = $x -split '  ', 2; $n++; try { if ((Get-FileHash -Algorithm MD5 ("${l}:\" + $f.Substring(2).Replace('/', '\')) -EA Stop).Hash -ne $h) { $b++ } } catch { $b++ } }; if ($b) { "$b of $n wrong" } else { 'all good' } }
function Sz($l = 'X') { "volume $([math]::Round([Vol]::Len("\\.\${l}:")/$MB)) MB, filesystem $([math]::Round([IO.DriveInfo]::new($l).TotalSize/$MB)) MB, free $([math]::Round([IO.DriveInfo]::new($l).AvailableFreeSpace/$MB)) MB" }
