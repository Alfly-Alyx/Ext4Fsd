param($what)
$T = 'C:\t'; . $T\note.ps1
trap { Note "ERROR $_ $($_.InvocationInfo.ScriptLineNumber)"; exit 1 }
Add-Type -TypeDefinition @'
using System; using System.Runtime.InteropServices; using Microsoft.Win32.SafeHandles; using System.Text;
public static class V { [DllImport("kernel32", SetLastError=true, CharSet=CharSet.Unicode)] public static extern SafeFileHandle CreateFileW(string n, uint a, uint s, IntPtr p, uint d, uint f, IntPtr t);
 [DllImport("kernel32", SetLastError=true)] static extern bool DeviceIoControl(SafeFileHandle h, uint c, IntPtr i, int il, IntPtr o, int ol, out int r, IntPtr ov);
 [DllImport("kernel32", SetLastError=true)] static extern bool DeviceIoControl(SafeFileHandle h, uint c, IntPtr i, int il, byte[] o, int ol, out int r, IntPtr ov);
 [DllImport("kernel32", SetLastError=true)] static extern bool FlushFileBuffers(SafeFileHandle h);
 [DllImport("kernel32", SetLastError=true)] static extern bool GetFileInformationByHandleEx(SafeFileHandle h, int c, uint[] o, int l);
 [DllImport("kernel32", SetLastError=true)] static extern bool GetFileSizeEx(SafeFileHandle h, out long s);
 [DllImport("kernel32", SetLastError=true)] static extern bool SetFileTime(SafeFileHandle h, IntPtr c, IntPtr a, ref long w);
 [DllImport("kernel32", SetLastError=true)] static extern bool SetFileInformationByHandle(SafeFileHandle h, int c, ref byte b, int l);
 [DllImport("kernel32", SetLastError=true, CharSet=CharSet.Unicode)] static extern bool DeleteFileW(string n);
 [DllImport("kernel32", SetLastError=true, CharSet=CharSet.Unicode)] static extern bool RemoveDirectoryW(string n);
 [DllImport("kernel32", SetLastError=true, CharSet=CharSet.Unicode)] static extern bool MoveFileExW(string a, string b, int f);
 static string E(bool b) { return b ? "ok" : "error " + Marshal.GetLastWin32Error(); }
 public static string Del(string n) { return E(DeleteFileW(n)); } public static string Rd(string n) { return E(RemoveDirectoryW(n)); } public static string Mv(string a, string b) { return E(MoveFileExW(a, b, 0)); }
 public static SafeFileHandle Open(string n, uint acc, bool link) { return CreateFileW(n, acc, 7, IntPtr.Zero, 3, 0x02000000u | (link ? 0x00200000u : 0), IntPtr.Zero); }
 public static string Tag(string n) { using (var h = Open(n, 0x80, true)) { if (h.IsInvalid) return E(false); var u = new uint[2]; return GetFileInformationByHandleEx(h, 9, u, 8) ? ((u[0] & 0x400) != 0) + " " + u[1].ToString("X8") : E(false); } }
 public static string Size(string n) { using (var h = Open(n, 0x80, true)) { long s; return h.IsInvalid ? E(false) : GetFileSizeEx(h, out s) ? s.ToString() : E(false); } }
 public static string Touch(string n) { using (var h = Open(n, 0x180, true)) { long t = DateTime.UtcNow.ToFileTime(); return h.IsInvalid ? E(false) : E(SetFileTime(h, IntPtr.Zero, IntPtr.Zero, ref t)); } }
 // deletes through a handle that followed the link, as programs that ignore links do
 public static string DelFollowed(string n) { using (var h = Open(n, 0x10080, false)) { byte b = 1; return h.IsInvalid ? E(false) : E(SetFileInformationByHandle(h, 4, ref b, 1)); } }
 public static string Read(string n) { using (var h = Open(n, 0x80, true)) { if (h.IsInvalid) return E(false); var b = new byte[16384]; int r; if (!DeviceIoControl(h, 0x900A8, IntPtr.Zero, 0, b, b.Length, out r, IntPtr.Zero)) return E(false); int o = BitConverter.ToUInt16(b, 8), l = BitConverter.ToUInt16(b, 10); return Encoding.Unicode.GetString(b, 20 + o, l); } }
 public static string Go() { using (var h = CreateFileW(@"\\.\X:", 0xC0000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero)) { if (h.IsInvalid) return "open error " + Marshal.GetLastWin32Error(); int r; string o = "flush " + E(FlushFileBuffers(h));
  o += ", lock " + E(DeviceIoControl(h, 0x90018, IntPtr.Zero, 0, IntPtr.Zero, 0, out r, IntPtr.Zero)); o += ", dismount " + E(DeviceIoControl(h, 0x90020, IntPtr.Zero, 0, IntPtr.Zero, 0, out r, IntPtr.Zero)); return o; } } }
'@
if ($what -eq 'dismount') {
  Note "dismount: $([V]::Go())"
  'select volume X', 'remove letter=X' | Set-Content $T\dp2.txt; diskpart /s $T\dp2.txt | Out-Null; exit 0
}
function Ck($name, [scriptblock]$get, $want) { try { $v = & $get } catch { $v = "exception $($_.Exception.GetBaseException().Message)" }; if ("$v" -eq "$want") { Note "PASS $name" } else { Note "FAIL $name : '$v' instead of '$want'" } }
function Txt($f) { [IO.File]::ReadAllText($f) }
function N($d) { @([IO.Directory]::GetFileSystemEntries($d)).Count }
$i = New-Object IO.DriveInfo X; Note "file system $($i.DriveFormat), label $($i.VolumeLabel)"
if ($what -like '*extra') { . $T\extra.ps1; exit 0 }
if ($what -like '*long') { . $T\long.ps1; exit 0 }
if ($what -like '*path') { . $T\path.ps1; exit 0 }
if ($what -like '*ro') { . $T\path-types.ps1; . $T\rel.ps1; . $T\ro.ps1; exit 0 }
if ($what -like '*hard') { . $T\hard.ps1; exit 0 }
# issue 18
foreach ($p in '', 'abs-') { foreach ($d in 'bin', 'sbin', 'lib', 'lib32', 'lib64', 'libx32') { Ck "18 list $p$d" { N "X:\$p$d" } @{ bin = 1503; sbin = 400; lib = 151; lib32 = 1; lib64 = 1; libx32 = 1 }[$d] } }
Ck '18 read bin\prog7' { Txt X:\bin\prog7 } 7; Ck '18 read lib64\ld-linux' { Txt X:\lib64\ld-linux-x86-64.so.2 } ld; Ck '18 read bin\awk' { Txt X:\bin\awk } mawk; Ck '18 cmd dir bin' { cmd /c 'dir /b X:\bin | find /c /v ""' } 1503
Ck '18 bin\X11\prog9' { Txt X:\bin\X11\prog9 } 9
# issue 51
Ck '51 size in listing' { (New-Object IO.DirectoryInfo X:\).GetFiles('biglink')[0].Length } 0
Ck '51 size of the link' { [V]::Size('X:\biglink') } 0; Ck '51 size through the link' { ([IO.File]::ReadAllBytes('X:\biglink')).Length } 5000000
Ck 'tag of file link' { [V]::Tag('X:\biglink') } 'True A000000C'; Ck 'tag of dir link' { [V]::Tag('X:\lib32') } 'True A000000C'; Ck 'tag of dead link' { [V]::Tag('X:\del\dead') } 'True A000000C'; Ck 'tag of file' { [V]::Tag('X:\big.bin') } 'False 00000000'
Ck 'read of dead link' { [V]::Read('X:\del\dead') } nowhere; Ck 'read of link' { [V]::Read('X:\slash\link') } 'a\b\x.txt'
Ck 'read of link with attributes' { [V]::Read('X:\slash\ealink') } 'ea.txt'; Ck 'file through link with attributes' { Txt X:\slash\ealink } ea; Ck 'file through long link' { Txt X:\slash\longlink } long
# issue 98: delete
Ck '98 read l1' { Txt X:\del\l1.txt } 'file 1'
cmd /c 'del X:\del\l1.txt'; Ck '98 del: link gone' { Test-Path X:\del\l1.txt } False
foreach ($k in 1..3) { Ck "98 del: target read $k" { Txt X:\del\f1.txt } 'file 1' }
$h = [IO.File]::Open('X:\del\f2.txt', 'Open', 'Read', 'ReadWrite,Delete'); Note "delete l2 while f2 is open: $([V]::Del('X:\del\l2.txt'))"; Ck '98 open target: link gone' { @([IO.Directory]::GetFiles('X:\del', 'l2*')).Count } 0; $h.Close()
foreach ($k in 1..2) { Ck "98 open target: read $k" { Txt X:\del\f2.txt } 'file 2' }
Note "delete l3 through the target: $([V]::DelFollowed('X:\del\l3.txt'))"; foreach ($k in 1..2) { Ck "98 followed: target read $k" { Txt X:\del\f3.txt } 'file 3' }
Remove-Item X:\del\l4.txt; foreach ($k in 1..2) { Ck "98 Remove-Item: target read $k" { Txt X:\del\f4.txt } 'file 4' }
cmd /c 'rd X:\del\ld1'; foreach ($k in 1..3) { Ck "98 rd: empty target listed $k" { N X:\del\d1 } 0 }
cmd /c 'rd /s /q X:\del\ld2'; foreach ($k in 1..2) { Ck "98 rd /s: target $k" { N X:\del\d2 } 1 }
[IO.Directory]::Delete('X:\del\ld3', $true); foreach ($k in 1..2) { Ck "98 recursive delete: target $k" { N X:\del\d3 } 1 }
Note "touch ld4 $([V]::Touch('X:\del\ld4'))"; (New-Object IO.DirectoryInfo X:\del\ld4).Attributes = 'Directory,Archive'; Ck 'dir link keeps its tag' { [V]::Tag('X:\del\ld4') } 'True A000000C'; cmd /c 'rd /s /q X:\del\ld4'; Ck '98 rd /s after attributes: target' { N X:\del\d4 } 1
Ck 'delete dead link' { [V]::Del('X:\del\dead') } ok; Ck 'delete long link' { [V]::Del('X:\slash\longdel') } ok
Ck '98 names left' { (@([IO.Directory]::GetFileSystemEntries('X:\del')) | % { Split-Path $_ -Leaf } | sort) -join ' ' } 'd1 d2 d3 d4 f1.txt f2.txt f3.txt f4.txt'
# issue 98: move
Ck '98 link before move' { Txt X:\Test\TestLink } 'in Test'
Note "move $([V]::Mv('X:\Test\TestLink', 'X:\TestLink'))"; Ck '98 link after move' { Txt X:\TestLink } 'in root'; Ck '98 source gone' { @([IO.Directory]::GetFiles('X:\Test', 'TestLink')).Count } 0
cmd /c 'move X:\Test\farlink X:\mv\farlink' | Out-Null; Ck '98 far link after move' { Txt X:\mv\farlink } far
Ck 'dir link before move' { N X:\mv\dirlink } 2; Note "move dir link $([V]::Mv('X:\mv\dirlink', 'X:\mv\dst\dirlink'))"; Ck 'dir link after move is dead' { Test-Path X:\mv\dst\dirlink\t.txt } False; Ck 'dir link still there' { [V]::Read('X:\mv\dst\dirlink') } '..\mvtarget'; Ck 'dir target kept' { N X:\mvtarget } 2
$c = N X:\mv\dirlink2; Note "move dir link 2 $([V]::Mv('X:\mv\dirlink2', 'X:\dirlink2'))"; Ck 'mvtarget\.. ' { Test-Path X:\mvtarget\..\big.bin } True
# saved links
foreach ($l in 'link', 'longlink', 'ealink') { try { Txt X:\slash\$l | Out-Null } catch {}; Note "touch $l $([V]::Touch("X:\slash\$l"))" }
# targets that change
Ck 'late target missing' { try { Txt X:\late\link } catch { 'none' } } none; [IO.File]::WriteAllText('X:\late\later.txt', 'now'); Ck 'late target' { Txt X:\late\link } now
Ck 'cfg before' { Txt X:\sw\link } old; [IO.File]::Move('X:\sw\cfg', 'X:\sw\cfg.bak'); [IO.File]::WriteAllText('X:\sw\cfg', 'new'); Ck 'cfg replaced' { Txt X:\sw\link } new
foreach ($l in 'a', 'b', 'c') { Ck "loop $l" { try { Txt X:\loop\$l } catch { 'none' } } none }; Ck 'loop listing' { N X:\loop } 3
cmd /c 'mklink X:\mk\a.lnk ..\big.bin & mklink /d X:\mk\d.lnk ..\usr\lib32' | Out-Null; Ck 'mklink read' { ([IO.File]::ReadAllBytes('X:\mk\a.lnk')).Length } 5000000; Ck 'mklink /d list' { N X:\mk\d.lnk } 1
Start-Sleep 20; foreach ($k in 1..4) { Ck "target f$k after 20 s" { Txt X:\del\f$k.txt } "file $k" }
