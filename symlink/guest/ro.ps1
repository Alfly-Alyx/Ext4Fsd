# the read-only attribute : ext volume compared with NTFS
Add-Type -TypeDefinition @'
using System; using System.Runtime.InteropServices; using System.Text;
public static class R { [DllImport("kernel32", SetLastError=true, CharSet=CharSet.Unicode)] static extern IntPtr CreateFileW(string n, uint a, uint s, IntPtr p, uint d, uint f, IntPtr t);
 [DllImport("kernel32", SetLastError=true)] static extern bool CloseHandle(IntPtr h); [DllImport("kernel32", SetLastError=true)] static extern bool WriteFile(IntPtr h, byte[] b, int n, out int w, IntPtr o);
 [DllImport("kernel32", SetLastError=true, CharSet=CharSet.Unicode)] static extern bool DeleteFileW(string n); [DllImport("kernel32", SetLastError=true, CharSet=CharSet.Unicode)] static extern bool RemoveDirectoryW(string n);
 [DllImport("kernel32", SetLastError=true, CharSet=CharSet.Unicode)] static extern bool SetFileAttributesW(string n, uint a); [DllImport("kernel32", SetLastError=true, CharSet=CharSet.Unicode)] static extern uint GetFileAttributesW(string n);
 [DllImport("kernel32", SetLastError=true)] static extern bool SetFileInformationByHandle(IntPtr h, int c, byte[] b, int n);
 static string E(bool b) { return b ? "ok" : "error " + Marshal.GetLastWin32Error(); }
 // opens, writes one byte if it can be written, closes
 public static string Open(string n, uint a, uint d, uint f) { IntPtr h = CreateFileW(n, a, 7, IntPtr.Zero, d, f, IntPtr.Zero); if (h == (IntPtr)(-1)) return E(false); int w; string r = "open"; if ((a & 0x40000000) != 0) r += " write " + E(WriteFile(h, new byte[] { 65 }, 1, out w, IntPtr.Zero)); CloseHandle(h); return r; }
 // FileDispositionInfo (4) or FileDispositionInfoEx (21)
 public static string Disp(string n, int c, int v) { IntPtr h = CreateFileW(n, 0x10000, 7, IntPtr.Zero, 3, 0x02200000, IntPtr.Zero); if (h == (IntPtr)(-1)) return "open " + E(false); string r = E(SetFileInformationByHandle(h, c, BitConverter.GetBytes(v), 4)); CloseHandle(h); return r; }
 public static string Del(string n) { return E(DeleteFileW(n)); } public static string Rd(string n) { return E(RemoveDirectoryW(n)); } public static string Set(string n, uint a) { return E(SetFileAttributesW(n, a)); }
 public static string Get(string n) { uint a = GetFileAttributesW(n); return a == 0xffffffff ? "none" : (a & 1) != 0 ? "ro" : "rw"; } }
'@
function RSame($name, [scriptblock]$do) { $v = foreach ($r in 'C:\ro', 'X:\ro') { try { "$(& $do $r | select -Last 1)" } catch { "exception $($_.Exception.GetBaseException().Message)" -replace '[CX]:', '' } }
  if ("$($v[0])" -eq "$($v[1])") { Note "PASS read-only: $name : $($v[1])" } else { Note "FAIL read-only: $name : '$($v[1])' instead of '$($v[0])'" } }
foreach ($r in 'C:\ro', 'X:\ro') { if (Test-Path $r) { cmd /c "attrib -r $r\* /s /d & rd /s /q $r" }; mkdir $r\d\sub, $r\e, $r\x, $r\full\k | Out-Null; foreach ($n in 'f', 'g', 'h', 'i', 'src', 'src2', 'src3', 'd\in', 'full\a', 'full\k\b') { [IO.File]::WriteAllText("$r\$n", $n) }; foreach ($n in 'f', 'g', 'full\a', 'full\k\b', 'full\k') { [void][R]::Set("$r\$n", 1) } }
$rd = [uint32]2147483648; $wr = [uint32]1073741824
RSame 'shown' { param($r) "$([R]::Get("$r\f")) $([R]::Get("$r\h")) $((Get-ChildItem $r -File | ? IsReadOnly | % Name) -join ',')" }
RSame 'open to read' { param($r) "$([R]::Open("$r\f", $rd, 3, 0)) $([R]::Open("$r\f", 0x100, 3, 0)) $([R]::Open("$r\f", 0x10000, 3, 0))" }
RSame 'open to write' { param($r) "$([R]::Open("$r\f", $wr, 3, 0)) $([R]::Open("$r\f", ($rd -bor $wr), 3, 0)) $([R]::Open("$r\f", 2, 3, 0)) $([R]::Open("$r\f", 4, 3, 0)) $([R]::Open("$r\f", $wr, 4, 0)) $([R]::Open("$r\f", 0x40, 3, 0))" }
RSame 'overwrite' { param($r) "$([R]::Open("$r\f", $wr, 2, 0)) $([R]::Open("$r\f", $rd, 2, 1)) $([R]::Open("$r\f", $wr, 5, 0)) $([IO.File]::ReadAllText("$r\f"))" }
RSame 'delete' { param($r) "$([R]::Del("$r\f")) $([R]::Open("$r\f", 0x10000, 3, 0x04000000)) $([R]::Disp("$r\f", 4, 1)) $([R]::Get("$r\f")) $([IO.File]::ReadAllText("$r\f"))" }
RSame 'cmd del and echo' { param($r) cmd /c "del $r\f >nul 2>&1 & (echo x> $r\f) 2>nul & (echo x>> $r\f) 2>nul"; "$([IO.File]::ReadAllText("$r\f"))" }
RSame 'replace by a rename' { param($r) "$([M]::Mv("$r\src", "$r\f", 1)) $([M]::Mv("$r\src", "$r\h", 1)) $([IO.File]::ReadAllText("$r\f")) $([IO.File]::ReadAllText("$r\h"))" }
RSame 'replace by a copy' { param($r) $o = try { [IO.File]::Copy("$r\src2", "$r\f", $true); 'copied' } catch { 'refused' }; "$o $([IO.File]::ReadAllText("$r\f"))" }
RSame 'rename of a read-only file' { param($r) "$([M]::Mv("$r\g", "$r\g2", 0)) $([M]::Mv("$r\g2", "$r\e\g", 0)) $([R]::Get("$r\e\g")) $([M]::Mv("$r\e\g", "$r\i", 1)) $([R]::Get("$r\i")) $([IO.File]::ReadAllText("$r\i"))" }
RSame 'hard link' { param($r) "$([M]::Ln("$r\f2", "$r\f")) $([R]::Get("$r\f2")) $([R]::Del("$r\f2")) $([R]::Open("$r\f2", $wr, 3, 0)) $([M]::Mv("$r\f2", "$r\f", 1)) $([R]::Set("$r\f2", 128)) $([R]::Get("$r\f")) $([R]::Del("$r\f2")) $([R]::Get("$r\f")) $([R]::Set("$r\f", 1))" }
RSame 'symlink to a read-only file' { param($r) cmd /c "mklink $r\l f" | Out-Null; "$([R]::Get("$r\l")) $([R]::Open("$r\l", $wr, 3, 0)) $([R]::Del("$r\l")) $([R]::Get("$r\f"))" }
RSame 'created read-only' { param($r) "$([R]::Open("$r\n1", ($rd -bor $wr), 1, 1)) $([R]::Get("$r\n1")) $([R]::Open("$r\n1", $wr, 3, 0)) $((Get-Item "$r\n1").Length) $([R]::Open("$r\n2", ($wr -bor 0x10000), 1, 0x04000001)) $([R]::Get("$r\n2")) $([R]::Open("$r\src3", $wr, 2, 1)) $([R]::Get("$r\src3")) $([R]::Del("$r\src3"))" }
RSame 'attribute set while the file is open' { param($r) $h = [IO.File]::Open("$r\n3", 'Create', 'Write', 'ReadWrite,Delete'); $x = [R]::Set("$r\n3", 1); $h.WriteByte(66); $h.Close(); "$x $([R]::Get("$r\n3")) $([IO.File]::ReadAllText("$r\n3")) $([R]::Del("$r\n3")) $([R]::Set("$r\n3", 128)) $([R]::Del("$r\n3"))" }
RSame 'read-only directory' { param($r) "$([R]::Set("$r\d", 1)) $([R]::Get("$r\d")) $([R]::Open("$r\d\new", $wr, 1, 0)) $([R]::Get("$r\d\new")) $([R]::Del("$r\d\new")) $([R]::Open("$r\d\in", $wr, 3, 0)) $((mkdir "$r\d\nd").Name) $([R]::Get("$r\d\nd")) $([R]::Set("$r\e", 1)) $([R]::Rd("$r\e")) $([M]::Mv("$r\e", "$r\e2", 0)) $([R]::Get("$r\e2")) $([R]::Set("$r\e2", 128)) $([R]::Rd("$r\e2"))" }
RSame 'attrib' { param($r) cmd /c "attrib +r $r\h & attrib +r $r\x /s /d & attrib $r\h" | Out-Null; $a = [R]::Get("$r\h"); cmd /c "attrib -r $r\h"; "$a $([R]::Get("$r\h")) $([R]::Open("$r\h", $wr, 3, 0))" }
RSame 'del /f and Remove-Item' { param($r) [IO.File]::WriteAllText("$r\p", 'p'); [IO.File]::WriteAllText("$r\q", 'q'); [void][R]::Set("$r\p", 1); [void][R]::Set("$r\q", 1); cmd /c "del /f $r\p"; $o = try { Remove-Item "$r\q" -EA Stop; 'removed' } catch { 'refused' }; Remove-Item "$r\q" -Force; "$([R]::Get("$r\p")) $o $([R]::Get("$r\q"))" }
RSame 'rd /s' { param($r) cmd /c "rd /s /q $r\full 2>nul"; "$(Test-Path $r\full)" }
RSame 'POSIX delete' { param($r) foreach ($n in 'u1', 'u2') { [IO.File]::WriteAllText("$r\$n", $n); [void][R]::Set("$r\$n", 1) }; $a = [R]::Disp("$r\u1", 21, 3); $b = [R]::Disp("$r\u2", 21, 0x13); "$a $([R]::Get("$r\u1")) $b $([R]::Get("$r\u2"))" }
# files that are read-only in Linux
Ck 'read-only in Linux' { "$([R]::Get('X:\perm\f444')) $([R]::Get('X:\perm\f644')) $([R]::Get('X:\perm\f555')) $([R]::Get('X:\perm\f755')) $([R]::Get('X:\perm\f464')) $([R]::Get('X:\perm\d555')) $((Get-ChildItem X:\perm -File | ? IsReadOnly | % Name | sort) -join ',')" } 'ro rw ro rw ro rw f444,f464,f555'
Ck 'refused' { "$([R]::Open('X:\perm\f444', $wr, 3, 0)) $([R]::Del('X:\perm\f444')) $([R]::Open('X:\perm\f644', $wr, 3, 0))" } 'error 5 error 5 open write ok'
Ck 'new file in a directory of Linux without the write permission' { [IO.File]::WriteAllText('X:\perm\d555\n', 'n'); "$([R]::Get('X:\perm\d555\n')) $([R]::Del('X:\perm\d555\n')) $([R]::Rd('X:\perm\d555'))" } 'rw ok ok'
Ck 'writable again' { "$([R]::Set('X:\perm\f555', 128)) $([R]::Open('X:\perm\f555', $wr, 3, 0))" } 'ok open write ok'
[IO.File]::WriteAllText('X:\perm\win', 'w'); [void][R]::Set('X:\perm\win', 1); mkdir X:\perm\wd | Out-Null; [void][R]::Set('X:\perm\wd', 1)
Note "remount: $([V]::Go())"; Start-Sleep 3
Ck 'kept after the remount' { "$([R]::Get('X:\perm\win')) $([R]::Get('X:\perm\f555')) $([R]::Get('X:\perm\f444')) $([R]::Del('X:\perm\win'))" } 'ro rw ro error 5'
