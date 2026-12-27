if (!(Test-Path X:\)) { Note "NO DISK"; exit 1 }
Add-Type -TypeDefinition @'
using System; using System.Text; using System.Collections.Generic; using System.Runtime.InteropServices;
public static class F {
  [StructLayout(LayoutKind.Sequential, Pack=4, CharSet=CharSet.Unicode)] struct D { public uint a; public long t1, t2, t3; public uint sh, sl, r0, r1; [MarshalAs(UnmanagedType.ByValTStr, SizeConst=260)] public string n; [MarshalAs(UnmanagedType.ByValTStr, SizeConst=14)] public string s; }
  [DllImport("kernel32", CharSet=CharSet.Unicode, SetLastError=true)] static extern IntPtr FindFirstFileW(string p, out D d);
  [DllImport("kernel32", CharSet=CharSet.Unicode, SetLastError=true)] static extern bool FindNextFileW(IntPtr h, out D d);
  [DllImport("kernel32")] static extern bool FindClose(IntPtr h);
  [DllImport("kernel32", CharSet=CharSet.Unicode, SetLastError=true)] static extern bool CopyFileW(string a, string b, bool f);
  [DllImport("kernel32", CharSet=CharSet.Unicode, SetLastError=true)] static extern bool CreateDirectoryExW(string t, string n, IntPtr s);
  public static string U(string s) { var o = new StringBuilder(); foreach (char c in s) if (c < 127) o.Append(c); else o.AppendFormat("<{0:X4}>", (int)c); return o.ToString(); }
  public static string Find(string p) { D d; IntPtr h = FindFirstFileW(p, out d); if (h == (IntPtr)(-1)) return "error " + Marshal.GetLastWin32Error(); int n = 0; var l = new List<string>(); do { n++; if (n <= 12) l.Add(U(d.n)); } while (FindNextFileW(h, out d)); int e = Marshal.GetLastWin32Error(); FindClose(h); return n + " entries, end " + e + " : " + string.Join(" | ", l); }
  public static string Copy(string a, string b) { return CopyFileW(a, b, false) ? "ok" : "ERROR " + Marshal.GetLastWin32Error(); }
  public static string MkEx(string a, string b) { return CreateDirectoryExW(a, b, IntPtr.Zero) ? "ok" : "ERROR " + Marshal.GetLastWin32Error(); }
}
'@
$O = "C:\o$([IO.Directory]::GetDirectories('C:\', 'o*').Length)"; mkdir $O, $O\a, $O\r, $O\x, $O\s | Out-Null
function E($c) { try { & $c } catch { "ERROR $($_.Exception.InnerException.Message) $($_.Exception.Message)" } }
function Emo($h) { [char]::ConvertFromUtf32($h) }
$e = Emo 0x1F600
Note '-- empty directories'
foreach ($p in 'X:\empty\*', 'X:\emptyidx\*', 'X:\empty\none.txt', 'X:\empty\*.txt', 'X:\none.txt', 'X:\big\none.txt', 'X:\big\f0499', 'X:\big\*', 'X:\*', 'C:\t\none.txt') { Note "find $p : $([F]::Find($p))" }
Note "NTFS empty: $([F]::Find("$O\a\*"))"
Note "cmd dir: $((cmd /c 'dir X:\empty 2>&1') -join ' / ')"
Note "bare dir /s: $((cmd /c 'dir /s /b X:\tree 2>&1') -join ' / ')"
cmd /c 'rmdir /s /q X:\del' 2>&1 | % { Note "rmdir: $_" }; Note "rmdir /s: still there $(Test-Path X:\del)"
Note '-- copy'
foreach ($f in 'none', 'acl', 'dos', 'stream', 'selinux', 'cap', 'xdg', 'mixed', 'manyattr') {
  $r = [F]::Copy("X:\attr\$f.txt", "$O\a\$f.txt"); $c = E { [IO.File]::ReadAllText("$O\a\$f.txt") }
  $q = @((fsutil file queryEA X:\attr\$f.txt 2>&1) | Select-String 'Name|Error'); $t = @((fsutil file queryEA $O\a\$f.txt 2>&1) | Select-String 'Name|Error')
  Note "CopyFile $f : $r, content $($c -eq "content of attr/$f.txt"), attributes seen on X $($q.Count) [$(($q | select -First 3) -join ';')], on the NTFS copy $($t.Count)" }
Note "CreateDirectoryEx acl: $([F]::MkEx('X:\tree\var\log\journal', "$O\a\dir"))"
function Cmp($d) { $s = @(Get-ChildItem X:\tree -Recurse -Force); $bad = @($s | ? { $n = $d + $_.FullName.Substring(7); if ($_.PSIsContainer) { !(Test-Path $n) } else { !(Test-Path $n) -or (Get-FileHash $n).Hash -ne (Get-FileHash $_.FullName).Hash } }); "$($s.Count) in the source, missing or wrong $($bad.Count) $($bad.FullName -join ' ')" }
robocopy X:\tree $O\r /E /R:0 /W:0 /NP /NJH /NJS 2>&1 | Select-String ERROR | % { Note "robocopy: $_" }; Note "robocopy: $(Cmp "$O\r")"
xcopy X:\tree $O\x /E /H /C /I /Y 2>&1 | Select -Last 3 | % { Note "xcopy: $_" }; Note "xcopy: $(Cmp "$O\x")"
$sh = New-Object -ComObject Shell.Application; $sh.NameSpace("$O\s").CopyHere('X:\tree', 0x614); for ($i = 0; $i -lt 10; $i++) { Start-Sleep 1 }; Note "Explorer copy: $(Cmp "$O\s\tree")"
Note '-- names'
foreach ($x in [IO.Directory]::GetFileSystemEntries('X:\names')) { $n = [IO.Path]::GetFileName($x); $c = if ([IO.Directory]::Exists($x)) { ([IO.Directory]::GetFiles($x) | % { [F]::U([IO.Path]::GetFileName($_)) + ' = ' + (E { [F]::U([IO.File]::ReadAllText($_)) }) }) -join ', ' } else { E { [F]::U([IO.File]::ReadAllText($x)) } }; Note "$([F]::U($n)) : $c" }
Note "open by name: $(E { [F]::U([IO.File]::ReadAllText("X:\names\$e.txt")) })"
Note "copy: $([F]::Copy("X:\names\$e.txt", "$O\a\$e.txt"))"
Note "delete: $(E { [IO.File]::Delete("X:\names\todelete$e.txt"); 'ok' })"
Note "delete old: $(E { [IO.File]::Delete("X:\names\olddel$e.txt"); 'ok' })"
Note "rename: $(E { [IO.File]::Move("X:\names\torename$e.txt", "X:\names\renamed$(Emo 0x1F44D).txt"); 'ok' })"
Note "create: $(E { mkdir "X:\win\$e" | Out-Null; [IO.File]::WriteAllText("X:\win\new$e$(Emo 0x1F680).txt", 'from Windows'); [IO.File]::WriteAllText("X:\win\lone$([char]0xD83D).txt", 'lone surrogate'); [IO.File]::WriteAllText("X:\win\$([char]0xE9).txt", 'e'); 'ok' })"
Note "find win: $([F]::Find('X:\win\*'))"
Note '-- attributes written on X'
foreach ($f in 'none', 'xdg', 'manyattr', 'acl', 'mixed') { Note "copy on the same volume $f : $([F]::Copy("X:\attr\$f.txt", "X:\attr\copy_$f.txt"))"; Note "copy from NTFS $f : $([F]::Copy("$O\a\$f.txt", "X:\attr\back_$f.txt"))" }
1..300 | % { mkdir "X:\many\d$_\sub" | Out-Null }; cmd /c 'rmdir /s /q X:\many' 2>&1 | % { Note "rmdir: $_" }; mkdir X:\again\sub | Out-Null; [IO.File]::WriteAllText('X:\again\sub\f.txt', 'x'); Note "300 directories deleted: still there $(Test-Path X:\many), again $([F]::Find('X:\again\sub\*'))"
