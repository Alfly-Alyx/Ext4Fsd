# hard links : ext volume compared with NTFS
Add-Type -TypeDefinition @'
using System; using System.IO; using System.Runtime.InteropServices;
public static class H { [StructLayout(LayoutKind.Sequential, Pack=4)] struct I { public uint a; public long c, l, w; public uint vol, sh, sl, n, ih, il; }
 [DllImport("kernel32", SetLastError=true)] static extern bool GetFileInformationByHandle(IntPtr h, out I i);
 [DllImport("kernel32", SetLastError=true, CharSet=CharSet.Unicode)] static extern bool MoveFileExW(string a, string b, int f);
 [DllImport("kernel32", SetLastError=true, CharSet=CharSet.Unicode)] static extern bool CreateHardLinkW(string a, string b, IntPtr s);
 static I Get(string f) { using (var s = new FileStream(f, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete)) { I i; GetFileInformationByHandle(s.SafeFileHandle.DangerousGetHandle(), out i); return i; } }
 public static uint N(string f) { return Get(f).n; } public static string Id(string f) { var i = Get(f); return i.ih + ":" + i.il; }
 public static string Mv(string a, string b) { return MoveFileExW(a, b, 1) ? "ok" : "error " + Marshal.GetLastWin32Error(); }
 public static string Ln(string a, string b) { return CreateHardLinkW(a, b, IntPtr.Zero) ? "ok" : "error " + Marshal.GetLastWin32Error(); }
 public static FileStream Op(string f, bool w) { return new FileStream(f, FileMode.Open, w ? FileAccess.ReadWrite : FileAccess.Read, FileShare.ReadWrite | FileShare.Delete); } }
'@
function Sum($f) { $s = [H]::Op($f, $false); $m = [Security.Cryptography.MD5]::Create(); $x = [BitConverter]::ToString($m.ComputeHash($s)); $s.Close(); "$x $((New-Object IO.FileInfo $f).Length)" }
function Lst($d) { (Get-ChildItem $d -File | sort { $_.Name } | % { "$($_.Name)=$($_.Length)" }) -join ' ' }
foreach ($r in 'C:\hl', 'X:\hl') { if (Test-Path $r) { cmd /c "rd /s /q $r" }; mkdir $r\sub | Out-Null; [IO.File]::WriteAllText("$r\a.txt", 'one') }
function HSame($name, [scriptblock]$do) { $v = foreach ($r in 'C:\hl', 'X:\hl') { try { & $do $r | select -Last 1 } catch { "exception $($_.Exception.GetBaseException().Message)" -replace '[CX]:', '' } }
  if ("$($v[0])" -eq "$($v[1])") { Note "PASS hard links: $name : $($v[1])" } else { Note "FAIL hard links: $name : '$($v[1])' instead of '$($v[0])'" } }
HSame 'mklink /h' { param($r) cmd /c "mklink /h $r\b.txt $r\a.txt & mklink /h $r\sub\c.txt $r\a.txt" 2>&1 | Out-Null; $o = "$(Lst $r) $(Lst $r\sub)"; [H]::Ln("$r\b.txt", "$r\a.txt") | Out-Null; [H]::Ln("$r\sub\c.txt", "$r\a.txt") | Out-Null; $o }
HSame 'CreateHardLink' { param($r) "$(Lst $r) $(Lst $r\sub)" }
HSame 'count' { param($r) "$([H]::N("$r\a.txt")) $([H]::N("$r\b.txt")) $([H]::N("$r\sub\c.txt"))" }
HSame 'same file id' { param($r) "$([H]::Id("$r\a.txt") -eq [H]::Id("$r\b.txt")) $([H]::Id("$r\a.txt") -eq [H]::Id("$r\sub\c.txt"))" }
HSame 'short append by b' { param($r) [IO.File]::AppendAllText("$r\b.txt", ' two'); "$(Txt "$r\a.txt") $(Txt "$r\sub\c.txt") $(Lst $r)" }
HSame 'long append by c' { param($r) $b = New-Object byte[] 3000000; (New-Object Random 5).NextBytes($b); $s = [H]::Op("$r\sub\c.txt", $true); $s.Seek(0, 'End') | Out-Null; $s.Write($b, 0, $b.Length); $s.Close(); "$(Sum "$r\a.txt") $(Sum "$r\b.txt") $(Lst $r)" }
HSame 'two handles' { param($r) $x = [H]::Op("$r\a.txt", $true); $y = [H]::Op("$r\b.txt", $true); $x.Write([Text.Encoding]::ASCII.GetBytes('ONE'), 0, 3); $x.Flush(); $b = New-Object byte[] 3; $y.Read($b, 0, 3) | Out-Null; $y.SetLength(100000); $l = $x.Length; $x.Close(); $y.Close(); "$([Text.Encoding]::ASCII.GetString($b)) $l $(Sum "$r\sub\c.txt")" }
HSame 'attributes shared' { param($r) [IO.File]::SetLastWriteTimeUtc("$r\a.txt", '2020-01-02'); "$([IO.File]::GetLastWriteTimeUtc("$r\b.txt").Year) $((Get-ChildItem $r\sub\c.txt).LastWriteTimeUtc.Year)" }
HSame 'rename a name' { param($r) "$([H]::Mv("$r\b.txt", "$r\sub\b2.txt")) $([H]::N("$r\a.txt")) $(Lst $r) $(Lst $r\sub) $(Sum "$r\sub\b2.txt")" }
HSame 'delete the first name' { param($r) cmd /c "del $r\a.txt"; "$(Test-Path $r\a.txt) $([H]::N("$r\sub\c.txt")) $(Lst $r\sub) $(Sum "$r\sub\b2.txt")" }
HSame 'write after it' { param($r) [IO.File]::AppendAllText("$r\sub\b2.txt", 'end'); "$(Sum "$r\sub\c.txt") $(Sum "$r\sub\b2.txt")" }
HSame 'delete a name, other one open' { param($r) $s = [H]::Op("$r\sub\c.txt", $true); cmd /c "del $r\sub\b2.txt"; $s.SetLength(5); $s.Close(); "$(Test-Path $r\sub\b2.txt) $([H]::N("$r\sub\c.txt")) $(Txt "$r\sub\c.txt")" }
HSame 'replace a name' { param($r) [H]::Ln("$r\d.txt", "$r\sub\c.txt"); [IO.File]::WriteAllText("$r\new.txt", 'new'); [H]::Mv("$r\new.txt", "$r\sub\c.txt"); "$(Txt "$r\sub\c.txt") $(Txt "$r\d.txt") $([H]::N("$r\d.txt")) $([H]::N("$r\sub\c.txt"))" }
HSame 'rename over another name' { param($r) [H]::Ln("$r\e.txt", "$r\d.txt"); [H]::Mv("$r\e.txt", "$r\d.txt"); [H]::Ln("$r\f.txt", "$r\d.txt"); [H]::Mv("$r\d.txt", "$r\f.txt"); "$(Lst $r) $([H]::N("$r\f.txt")) $(Txt "$r\f.txt")" }
HSame 'refused on a directory' { param($r) [H]::Ln("$r\subl", "$r\sub") }
HSame 'refused on an existing name' { param($r) [H]::Ln("$r\f.txt", "$r\sub\c.txt") }
HSame 'refused between volumes' { param($r) [H]::Ln("$r\w.ini", $(if ($r[0] -eq 'C') { 'X:\TestFile' } else { 'C:\Windows\win.ini' })) }
HSame 'fsutil create' { param($r) $o = "$(fsutil hardlink create $r\g.txt $r\f.txt)"; if ($r[0] -eq 'X') { Note "fsutil: $o" }; [H]::Ln("$r\g.txt", "$r\f.txt") | Out-Null; "$([H]::N("$r\g.txt")) $(Txt "$r\g.txt")" }
HSame 'fsutil list' { param($r) ((fsutil hardlink list $r\g.txt) -join ' ') }
HSame 'recursive delete of one tree' { param($r) mkdir $r\t1 | Out-Null; [H]::Ln("$r\t1\x.txt", "$r\g.txt"); cmd /c "rd /s /q $r\t1"; "$(Txt "$r\g.txt") $([H]::N("$r\g.txt"))" }
$f = { (New-Object IO.DriveInfo X).AvailableFreeSpace }
[IO.File]::WriteAllBytes('X:\hl\big1', (New-Object byte[] 20000000)); [H]::Ln('X:\hl\big2', 'X:\hl\big1') | Out-Null; Start-Sleep 1; $a = & $f; cmd /c 'del X:\hl\big1'; Start-Sleep 1; $b = & $f; cmd /c 'del X:\hl\big2'; Start-Sleep 1; $c = & $f
Ck 'space freed with the last name only' { "$([math]::Abs($b - $a) -lt 100000) $(($c - $a) -gt 19000000)" } 'True True'
# names made by Linux
Ck 'Linux names' { "$(Txt X:\lh\x) $(Txt X:\lh\y) $([H]::N('X:\lh\x')) $([H]::N('X:\lh\in\z'))" } 'linux linux 3 3'
cmd /c 'del X:\lh\x'; [IO.File]::AppendAllText('X:\lh\y', ' windows'); Ck 'Linux names after a deletion' { "$(Txt X:\lh\in\z) $([H]::N('X:\lh\in\z'))" } 'linux windows 2'
Ck 'names of a symlink' { [V]::Del('X:\lh\s1') + ' ' + (Txt X:\lh\s2) } 'ok linux windows'
# number of links of directories, and of names that are going to be deleted
Add-Type -TypeDefinition @'
using System; using System.Runtime.InteropServices; using Microsoft.Win32.SafeHandles;
public static class D { [DllImport("kernel32", SetLastError=true)] static extern bool GetFileInformationByHandleEx(SafeFileHandle h, int c, byte[] o, int l);
 [DllImport("kernel32", SetLastError=true)] static extern bool GetFileInformationByHandle(SafeFileHandle h, uint[] o);
 [DllImport("kernel32", SetLastError=true)] static extern bool SetFileInformationByHandle(SafeFileHandle h, int c, ref byte b, int l);
 [DllImport("kernel32", SetLastError=true, CharSet=CharSet.Unicode)] static extern SafeFileHandle CreateFileW(string n, uint a, uint s, IntPtr p, uint d, uint f, IntPtr t);
 static string One(SafeFileHandle h) { var b = new byte[24]; var u = new uint[13]; if (!GetFileInformationByHandleEx(h, 1, b, 24) || !GetFileInformationByHandle(h, u)) return "error " + Marshal.GetLastWin32Error(); return BitConverter.ToUInt32(b, 16) + "/" + u[10] + " pending " + b[20] + " dir " + b[21]; }
 // before, while the deletion is asked, after it was taken back
 public static string Go(string n, bool link) { using (var h = CreateFileW(n, 0x10080, 7, IntPtr.Zero, 3, 0x02000000u | (link ? 0x00200000u : 0), IntPtr.Zero)) { if (h.IsInvalid) return "open error " + Marshal.GetLastWin32Error();
  string o = One(h); byte b = 1; if (!SetFileInformationByHandle(h, 4, ref b, 1)) return o + ", set error " + Marshal.GetLastWin32Error(); o += ", " + One(h); b = 0; SetFileInformationByHandle(h, 4, ref b, 1); return o + ", " + One(h); } } }
'@
foreach ($r in 'C:\hl', 'X:\hl') { mkdir $r\n\empty, $r\n\subs\1, $r\n\subs\2, $r\n\subs\3 | Out-Null; [IO.File]::WriteAllText("$r\n\one.txt", '1'); [IO.File]::WriteAllText("$r\n\two.txt", '2'); [H]::Ln("$r\n\two2.txt", "$r\n\two.txt") | Out-Null; cmd /c "mklink $r\n\lnk one.txt & mklink /d $r\n\ldir subs" | Out-Null }
HSame 'LinkType in PowerShell' { param($r) (Get-ChildItem $r\n | sort Name | % { "$($_.Name)=$($_.LinkType)" }) -join ' ' }
HSame 'LinkType of the root' { param($r) "[$((Get-Item $r.Substring(0, 3) -Force).LinkType)]" }
foreach ($n in 'empty', 'subs', 'one.txt', 'two.txt', 'two2.txt', 'lnk', 'ldir') { HSame "links of $n" { param($r) [D]::Go("$r\n\$n", $true) } }
foreach ($n in 'lnk', 'ldir') { HSame "links through $n" { param($r) [D]::Go("$r\n\$n", $false) } }
HSame 'nothing deleted' { param($r) (Get-ChildItem $r\n | sort Name | % { $_.Name }) -join ' ' }
