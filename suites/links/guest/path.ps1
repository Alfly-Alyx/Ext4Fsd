# names in a directory that is reached through a link : ext volume compared with NTFS
Add-Type -TypeDefinition @'
using System; using System.Runtime.InteropServices;
public static class M { [DllImport("kernel32", SetLastError=true, CharSet=CharSet.Unicode)] static extern bool MoveFileExW(string a, string b, int f);
 [DllImport("kernel32", SetLastError=true, CharSet=CharSet.Unicode)] static extern bool CreateHardLinkW(string a, string b, IntPtr s);
 static string E(bool b) { return b ? "ok" : "error " + Marshal.GetLastWin32Error(); }
 public static string Mv(string a, string b, int f) { return E(MoveFileExW(a, b, f)); } public static string Ln(string a, string b) { return E(CreateHardLinkW(a, b, IntPtr.Zero)); } }
'@
function Files($d) { (@(Get-ChildItem -LiteralPath $d -Recurse -Force | ? { !($_.Attributes -band 0x400) } | % { $n = $_.FullName.Substring($d.Length + 1); if ($_.PSIsContainer) { "$n\" } else { "$n=$([IO.File]::ReadAllText($_.FullName))" } } | sort)) -join ' ' }
function PSame($name, [scriptblock]$do) { $v = foreach ($r in 'C:\pt', 'X:\pt') { try { "$(& $do $r | select -Last 1) : $(Files $r)" } catch { "exception $($_.Exception.GetBaseException().Message) : $(Files $r)" -replace '[CX]:', '' } }
  # NTFS refuses with 32 (Server 2022) or 87 (Server 2025) right below the directory, with 5 deeper
  if ($name -like '*itself*') { $v = $v | % { $_ -replace 'error (5|32|87)\b', 'refused' } }
  if ("$($v[0])" -eq "$($v[1])") { Note "PASS path: $name : $($v[1])" } else { Note "FAIL path: $name : '$($v[1])' instead of '$($v[0])'" } }
function New($r) { if (Test-Path $r) { cmd /c "rd /s /q $r" }; mkdir $r\real\sub, $r\src\dir | Out-Null; foreach ($n in 'a', 'b', 'c', 'd', 'e', 'f', 'dir\in') { [IO.File]::WriteAllText("$r\src\$n", $n) }; [IO.File]::WriteAllText("$r\real\old", 'old')
  cmd /c "mklink /d $r\rel real & mklink /d $r\abs $r\real & mklink /j $r\jun $r\real & mklink /d $r\twice rel & mklink /d $r\dead nowhere & mklink /d $r\back src" | Out-Null }
foreach ($l in 'rel', 'abs', 'jun', 'twice') {
  foreach ($r in 'C:\pt', 'X:\pt') { New $r }
  PSame "$l cmd move" { param($r) cmd /c "move $r\src\a $r\$l\a2 >nul 2>&1"; $LASTEXITCODE }
  PSame "$l cmd move into" { param($r) cmd /c "move $r\src\b $r\$l >nul 2>&1"; $LASTEXITCODE }
  PSame "$l cmd move over a file" { param($r) cmd /c "move /y $r\src\c $r\$l\old >nul 2>&1"; $LASTEXITCODE }
  PSame "$l cmd move from another directory" { param($r) cd "$r\src"; cmd /c "move d ..\$l\sub\d2 >nul 2>&1"; $x = $LASTEXITCODE; cd C:\; $x }
  PSame "$l cmd ren" { param($r) cmd /c "ren $r\$l\a2 a3 2>&1"; $LASTEXITCODE }
  PSame "$l cmd move inside" { param($r) cmd /c "move $r\$l\a3 $r\$l\sub\a4 >nul 2>&1"; $LASTEXITCODE }
  PSame "$l cmd move out" { param($r) cmd /c "move $r\$l\b $r\src\b2 >nul 2>&1"; $LASTEXITCODE }
  PSame "$l cmd mklink /h" { param($r) cmd /c "mklink /h $r\$l\h $r\src\e >nul 2>&1"; "$LASTEXITCODE $(@(fsutil hardlink create $r\$l\h2 $r\src\e).Count)" }
  PSame "$l CreateHardLink" { param($r) "$([M]::Ln("$r\$l\h3", "$r\src\f")) $([M]::Ln("$r\$l\h3", "$r\src\f")) $([M]::Ln("$r\src\h4", "$r\$l\h3"))" }
  PSame "$l cmd move a directory" { param($r) cmd /c "move $r\src\dir $r\$l\dir2 >nul 2>&1"; "$LASTEXITCODE $(Test-Path $r\real\dir2\..\old)" }
  PSame "$l Move-Item" { param($r) Move-Item $r\src\e $r\$l\e2 -EA Stop; Move-Item $r\src\f $r\$l -EA Stop; Move-Item $r\src\b2 $r\$l\old -Force -EA Stop; 'done' }
  PSame "$l Rename-Item" { param($r) Rename-Item $r\$l\e2 e3 -EA Stop; Rename-Item $r\$l\dir2 dir3 -EA Stop; 'done' }
  PSame "$l New-Item HardLink" { param($r) New-Item -ItemType HardLink -Path $r\$l\ph -Target $r\real\e3 -EA Stop | Out-Null; 'done' }
  PSame "$l Move-Item of a directory" { param($r) Move-Item $r\$l\dir3 $r\src\dir4 -EA Stop; Move-Item $r\src\dir4 $r\$l\sub -EA Stop; 'done' }
  PSame "$l MoveFileEx" { param($r) "$([M]::Mv("$r\$l\e3", "$r\$l\old", 0)) $([M]::Mv("$r\$l\e3", "$r\$l\old", 1)) $([M]::Mv("$r\$l\old", "$r\$l\OLD", 0)) $((Get-ChildItem $r\real | ? Name -eq old).Name -ceq 'OLD')" }
  PSame "$l new files" { param($r) mkdir $r\$l\nd | Out-Null; [IO.File]::WriteAllText("$r\$l\nd\nf", 'nf'); [IO.File]::Copy("$r\real\ph", "$r\$l\nd\cp"); 'done' }
}
foreach ($r in 'C:\pt', 'X:\pt') { New $r }
PSame 'dead link, file as a directory' { param($r) "$([M]::Mv("$r\src\a", "$r\dead\a", 0)) $([M]::Ln("$r\dead\a", "$r\src\a")) $([M]::Mv("$r\src\a", "$r\src\b\a", 0)) $([M]::Mv("$r\src\a", "$r\none\a", 0))" }
PSame 'between two links to one directory' { param($r) "$([M]::Mv("$r\rel\old", "$r\jun\old", 0)) $([M]::Mv("$r\rel\old", "$r\jun\old1", 0)) $([M]::Ln("$r\abs\old2", "$r\jun\old1"))" }
PSame 'directory into itself' { param($r) "$([M]::Mv("$r\src", "$r\src\dir\x", 0)) $([M]::Mv("$r\src", "$r\src\x", 0))" }
PSame 'directory into itself through a link' { param($r) "$([M]::Mv("$r\src", "$r\back\dir\x", 0)) $([M]::Mv("$r\src", "$r\back\x", 0))" }
PSame 'trailing backslash' { param($r) "$([M]::Mv("$r\src\dir\", "$r\rel\dir5\", 0)) $([M]::Mv("$r\rel\", "$r\rel2\", 0))" }
PSame 'removal of renamed links' { param($r) "$([V]::Rd("$r\rel2")) $([M]::Mv("$r\abs", "$r\abs2", 0)) $([V]::Rd("$r\abs2")) $([M]::Mv("$r\jun\", "$r\jun2\", 0)) $([V]::Rd("$r\jun2")) $((Get-ChildItem $r | sort Name | % { $_.Name }) -join ',')" }
PSame 'rename to the same name' { param($r) $o = foreach ($i in 1..50) { [M]::Mv("$r\real\old1", "$r\real\old1", 0); [M]::Mv("$r\real\sub", "$r\real\sub", 0); [M]::Ln("$r\real\old1", "$r\real\old1") }; "$(($o | select -Unique) -join ',') $((Get-ChildItem $r\real | sort Name | % { $_.Name }) -join ',')" }
PSame 'directory below itself, new directory' { param($r) mkdir $r\up\a\b\c | Out-Null; [IO.File]::WriteAllText("$r\up\a\f", 'f'); cmd /c "move $r\up\a $r\up\a\b\c\x >nul 2>&1"; $x = $LASTEXITCODE; $m = try { Move-Item $r\up\a $r\up\a\b -EA Stop; 'moved' } catch { 'refused' }; "$x $m $([M]::Mv("$r\up\a\b", "$r\up\b2", 0)) $([M]::Mv("$r\up\a", "$r\up\b2\c\a", 0))" }
PSame 'directory below itself, other case' { param($r) "$([M]::Mv("$r\up\b2", "$($r.ToUpper())\UP\B2\C\X", 0)) $([M]::Mv("$r\UP", "$r\up\b2\x", 0)) $(Test-Path $r\up\b2\c\a\f)" }
PSame 'directory below itself, through links' { param($r) cmd /c "mklink /d $r\srel up\b2 & mklink /d $r\sabs $r\up\b2 & mklink /j $r\sjun $r\up\b2 & mklink /d $r\two sjun" | Out-Null
  $o = foreach ($l in 'srel', 'sabs', 'sjun', 'two') { [M]::Mv("$r\up", "$r\$l\c\x", 0) }; "$o $(Test-Path $r\up\b2\c\a\f)" }
# two moves at the same time, each directory into the other one : one of them at most can succeed
Add-Type -TypeDefinition @'
using System; using System.IO; using System.Threading; using System.Runtime.InteropServices;
public static class X2 { [DllImport("kernel32", SetLastError=true, CharSet=CharSet.Unicode)] static extern bool MoveFileExW(string a, string b, int f);
 public static string Go(string r, int n) { int both = 0, one = 0, none = 0, lost = 0; for (int i = 0; i < n; i++) { string d = r + "\\x" + i, a = d + "\\A", b = d + "\\B"; Directory.CreateDirectory(a + "\\s"); Directory.CreateDirectory(b + "\\s"); File.WriteAllText(a + "\\s\\fa", "a"); File.WriteAllText(b + "\\s\\fb", "b");
  bool x = false, y = false; var g = new Barrier(2); var t = new Thread(() => { g.SignalAndWait(); x = MoveFileExW(a, b + "\\s\\A", 0); }); var u = new Thread(() => { g.SignalAndWait(); y = MoveFileExW(b, a + "\\s\\B", 0); }); t.Start(); u.Start(); t.Join(); u.Join();
  if (x && y) both++; else if (x || y) one++; else none++; if (Directory.GetFiles(d, "f*", SearchOption.AllDirectories).Length != 2) lost++; } Last = r + ": one " + one + ", none " + none; return "both " + both + " lost " + lost; } public static string Last; }
'@
PSame 'crossed moves' { param($r) mkdir $r\cross | Out-Null; $o = [X2]::Go("$r\cross", 300); Note "crossed $([X2]::Last)"; cmd /c "rd /s /q $r\cross"; "$o $(Test-Path $r\cross)" }
PSame 'only the case changes' { param($r) $d = "$r\cs"; mkdir $d | Out-Null; foreach ($i in 1..40) { [IO.File]::WriteAllText("$d\name$i", "$i") }; mkdir $d\dir1, $d\dir2 | Out-Null; foreach ($i in 1..10) { [IO.File]::Delete("$d\name$i") }; [void][M]::Ln("$d\lnk", "$d\name40")
  $o = foreach ($i in 11..40) { [M]::Mv("$d\name$i", "$d\NAME$i", 0) }; $o += foreach ($n in 'dir1', 'dir2', 'lnk') { [M]::Mv("$d\$n", "$d\$($n.ToUpper())", 0) }; $o += [M]::Mv("$d\NAME11", "$d\name12", 1)
  $x = "$(($o | select -Unique) -join ',') $((Get-ChildItem $d | % { $_.Name } | sort -CaseSensitive) -join ',')"; cmd /c "rd /s /q $d"; "$x $(Test-Path $d)" }
PSame 'dead directory link' { param($r) mkdir $r\gone | Out-Null; cmd /c "mklink /d $r\g1 gone & mklink /d $r\g2 gone & rd $r\gone" | Out-Null; "$([V]::Rd("$r\g1")) $(cmd /c "rd $r\g2 2>&1") $(Test-Path $r\g1) $((Get-ChildItem $r | ? Name -like 'g*').Count)" }
PSame 'rd of a file' { param($r) "$([V]::Rd("$r\src\a")) $(Test-Path $r\src\a)" }
PSame 'everything is deleted' { param($r) $o = "$(cmd /c "rd /s /q $r 2>&1")"; $x = "$(Test-Path $r) $((Get-ChildItem $r -Force -EA 0 | % { $_.Name }) -join ',') $($o -replace '[CX]:', '')"; cmd /c "rd /s /q $r 2>nul"; mkdir $r -Force | Out-Null; "$x" }
# links on C: that lead to the ext volume, compared with links that lead to C:
New 'C:\pt'; New 'X:\pt'; foreach ($r in 'C:\pt', 'X:\pt') { $c = "C:\lk$($r[0])"; if (Test-Path $c) { cmd /c "rd /s /q $c" }; mkdir $c | Out-Null; cmd /c "mklink /d $c\l $r\real & mklink /j $c\j $r\real" | Out-Null }
foreach ($l in 'l', 'j') { PSame "$l from C:" { param($r) $c = "C:\lk$($r[0])\$l"; cmd /c "move $r\src\a $c\a$l >nul 2>&1"; $x = $LASTEXITCODE; cmd /c "ren $c\a$l r$l"; "$x $([M]::Mv("$c\r$l", "$r\src\a", 0)) $([M]::Ln("$c\h$l", "$r\src\b")) $([M]::Ln("$c\h$l", "$r\src\b"))" } }
