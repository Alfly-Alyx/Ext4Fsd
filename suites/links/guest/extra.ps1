# absolute links, junctions, shortcuts, copies : ext volume compared with NTFS
Add-Type -TypeDefinition @'
using System; using System.Runtime.InteropServices;
public static class S { [StructLayout(LayoutKind.Sequential, CharSet=CharSet.Unicode)] struct O { public IntPtr h; public uint f; public string a, b; public ushort fl; public bool ab; public IntPtr m; public string t; }
 [DllImport("shell32", CharSet=CharSet.Unicode)] static extern int SHFileOperationW(ref O o);
 public static int Op(uint f, string a, string b) { var o = new O { f = f, a = a + "\0", b = b == null ? null : b + "\0", fl = 0x614 }; return SHFileOperationW(ref o); } }
'@
function Tree($d) { $o = @(); foreach ($e in Get-ChildItem -LiteralPath $d -Force | sort Name) { $r = ($e.Attributes -band 0x400) -ne 0; $n = $e.FullName.Substring(3); $l = [int]($e.PSIsContainer)
    if ($e.Name -like 'ddead*') { $l = 'x' } # ext doesn't tell a dead link to a directory from one to a file
    if ($r) { $o += "$($e.Name)[$l->$([V]::Read($e.FullName))]" } elseif ($l) { $o += "$($e.Name)(" + (Tree $e.FullName) + ')' } else { $o += "$($e.Name)=$([IO.File]::ReadAllText($e.FullName))" } }; $o -join ' ' }
function Same($name, [scriptblock]$do) { $v = foreach ($r in 'C:\cmp', 'X:\cmp') { try { & $do $r | select -Last 1 } catch { "exception $($_.Exception.GetBaseException().Message)" -replace '[CX]:', '' } }
  if ("$($v[0])" -eq "$($v[1])") { Note "PASS same as NTFS: $name : $($v[1])" } else { Note "FAIL same as NTFS: $name : '$($v[1])' instead of '$($v[0])'" } }
foreach ($r in 'C:\cmp', 'X:\cmp') { if (Test-Path $r) { cmd /c "rd /s /q $r" }; mkdir $r\real\sub, $r\tree\in | Out-Null; [IO.File]::WriteAllText("$r\real\keep.txt", 'keep'); [IO.File]::WriteAllText("$r\real\sub\deep.txt", 'deep'); [IO.File]::WriteAllText("$r\tree\a.txt", 'a')
  cmd /c "mklink $r\tree\fl ..\real\keep.txt & mklink /d $r\tree\dl ..\real & mklink $r\tree\in\up ..\a.txt & mklink $r\tree\dead nowhere & mklink /d $r\tree\ddead nowhere" | Out-Null }
$keep = 'keep.txt=keep sub(deep.txt=deep)'
Same 'tree' { param($r) Tree $r }
Same 'dir' { param($r) (((cmd /c "dir /a $r\tree") -match 'SYMLINK|JUNCTION' -notmatch 'ddead') -replace '^\S+\s+\S+\s+[AP]M\s+', '' | sort) -join ', ' }
Same 'Explorer copy' { param($r) robocopy "$r\tree" "$r\live" /E /SL /R:0 | Out-Null; cmd /c "del $r\live\dead & rd $r\live\ddead & del $r\live\ddead" 2>&1 | Out-Null; "$([S]::Op(2, "$r\live", "$r\shcopy")) $(Tree "$r\shcopy")" }
Add-Type -TypeDefinition 'using System; using System.Runtime.InteropServices; public static class DX { [DllImport("kernel32", SetLastError=true, CharSet=CharSet.Unicode)] static extern bool CreateDirectoryExW(string t, string n, IntPtr s); public static string Go(string t, string n) { return CreateDirectoryExW(t, n, IntPtr.Zero) ? "ok" : "error " + Marshal.GetLastWin32Error(); } }'
Same 'CreateDirectoryEx' { param($r) mkdir $r\dx | Out-Null; "$([DX]::Go("$r\tree\dl", "$r\dx\dl")) $([V]::Tag("$r\dx\dl")) $([V]::Read("$r\dx\dl"))" }
foreach ($r in 'C:\cmp', 'X:\cmp') { Note "robocopy $r : $((robocopy "$r\tree" "$r\rlog" /E /SL /R:0 /NP /V /NJS /NJH) -join ' | ')"; Copy-Item C:\Windows\System32\Robocopy.exe C:\t\cmd.exe -Force; C:\t\cmd.exe "$r\tree" "$r\rlog2" /E /SL /R:0 | Out-Null; Note "robocopy named cmd.exe $r : $(Tree "$r\rlog2")" }
Same 'robocopy /E' { param($r) robocopy "$r\tree\in" "$r\rc" /E /NJH /NJS /NP /R:0 | Out-Null; Tree "$r\rc" }
Same 'robocopy /E /SL' { param($r) robocopy "$r\tree" "$r\rcsl" /E /SL /R:0 | Out-Null; Tree "$r\rcsl" }
Same 'xcopy /b' { param($r) cmd /c "xcopy /e /i /b /q /y $r\tree $r\xc" 2>&1 | Out-Null; Tree "$r\xc" }
Same 'Copy-Item' { param($r) Copy-Item $r\tree\in $r\ci -Recurse; Tree "$r\ci" }
Same 'cmd ren' { param($r) cmd /c "ren $r\rcsl\dl dl2 & ren $r\rcsl\dead dead2 & ren $r\rcsl\fl fl2"; "$(Tree "$r\rcsl") $([IO.File]::ReadAllText("$r\rcsl\fl2"))" }
Same 'move dir of links' { param($r) [V]::Mv("$r\rcsl", "$r\real\moved"); Tree "$r\real\moved"; [V]::Mv("$r\real\moved", "$r\rcsl") }
Same 'Explorer delete of a link' { param($r) "$([S]::Op(3, "$r\rcsl\dl2", $null)) $([S]::Op(3, "$r\rcsl\fl2", $null)) $(Tree "$r\rcsl") $(Tree "$r\real")" }
Same 'Explorer delete' { param($r) "$([S]::Op(3, "$r\shcopy", $null)) $(Test-Path "$r\shcopy") $(Tree "$r\real")" }
Same 'Explorer delete of the links tree' { param($r) robocopy "$r\tree" "$r\t2" /E /SL /R:0 | Out-Null; "$([S]::Op(3, "$r\t2", $null)) $(Test-Path "$r\t2") $(Tree "$r\real")" }
Same 'rd /s' { param($r) robocopy "$r\tree" "$r\t3" /E /SL /R:0 | Out-Null; cmd /c "rd /s /q $r\t3"; "$(Test-Path "$r\t3") $(Tree "$r\real")" }
Same 'rd /s of a link itself' { param($r) cmd /c "mklink /d $r\self real" | Out-Null; cmd /c "rd /s /q $r\self"; "$(Test-Path "$r\self") $(Tree "$r\real")"; [IO.File]::WriteAllText("$r\real\keep.txt", 'keep'); mkdir "$r\real\sub" -Force | Out-Null; [IO.File]::WriteAllText("$r\real\sub\deep.txt", 'deep') }
Same 'write over a link' { param($r) cmd /c "mklink $r\over.txt tree\a.txt" | Out-Null; [IO.File]::WriteAllText("$r\over.txt", 'b'); "$(Txt "$r\tree\a.txt") $([V]::Tag("$r\over.txt"))"; [IO.File]::WriteAllText("$r\tree\a.txt", 'a'); cmd /c "del $r\over.txt" }
Same 'move a real directory' { param($r) mkdir $r\md\d, $r\md2 | Out-Null; [IO.File]::WriteAllText("$r\md\d\z.txt", 'z'); [V]::Mv("$r\md\d", "$r\md2\d"); Tree "$r\md2" }
Same '.NET recursive delete' { param($r) robocopy "$r\tree" "$r\t4" /E /SL /R:0 | Out-Null; [IO.Directory]::Delete("$r\t4", $true); "$(Test-Path "$r\t4") $(Tree "$r\real")" }
Same 'Remove-Item -Recurse' { param($r) robocopy "$r\tree" "$r\t5" /E /SL /R:0 | Out-Null; Remove-Item "$r\t5" -Recurse -Force; "$(Test-Path "$r\t5") $(Tree "$r\real")" }
# absolute links and junctions
$e = [string][char]0xE9; mkdir X:\abs\sub, "X:\abs\dos $e" -Force | Out-Null; [IO.File]::WriteAllText("X:\abs\dos $e\f.txt", 'accent')
Note "$(cmd /c 'mklink X:\abs\f X:\big.bin & mklink /d X:\abs\sub\d X:\usr\lib32 & mklink /j X:\abs\j X:\usr\lib32 & mklink X:\abs\root \TestFile & mklink /j X:\abs\sub\top X:\ & mklink X:\abs\nowhere X:\missing.txt' 2>&1)"
cmd /c "mklink `"X:\abs\l $e`" `"dos $e\f.txt`"" | Out-Null
Ck 'accents' { Txt "X:\abs\l $e" } accent
Ck 'mklink absolute file' { ([IO.File]::ReadAllBytes('X:\abs\f')).Length } 5000000; Ck 'mklink /d absolute' { Txt X:\abs\sub\d\libc.so } c32; Ck 'mklink /j' { Txt X:\abs\j\libc.so } c32
Ck 'mklink from the root' { Txt X:\abs\root } 'in root'; Ck 'mklink /j to the root' { Test-Path X:\abs\sub\top\big.bin } True; Ck 'absolute link to nothing' { [V]::Read('X:\abs\nowhere') } '..\missing.txt'
try { [IO.File]::WriteAllText('X:\abs\j\new.txt', 'by junction') } catch {}; Ck 'write through a junction' { Txt X:\usr\lib32\new.txt } 'by junction'
New-Item -ItemType Junction X:\abs\pj -Target X:\cmp\real | Out-Null; Ck 'junction by PowerShell' { Tree X:\abs\pj } $keep; cmd /c 'rd /s /q X:\abs\pj'; Ck 'junction rd /s, target kept' { "$(Test-Path X:\abs\pj) $(Tree X:\cmp\real)" } "False $keep"
Note "junction to C: $(cmd /c 'mklink /j X:\abs\c C:\Windows' 2>&1)"; Ck 'junction to another volume refused' { Test-Path X:\abs\c } False
Note "link to C: $(cmd /c 'mklink X:\abs\cf C:\Windows\win.ini' 2>&1)"; Ck 'link to another volume refused' { @([IO.Directory]::GetFiles('X:\abs', 'cf')).Count } 0
cmd /c 'mklink /j X:\abs\j2 X:\cmp\real & rd /s /q X:\abs\j2 & mklink /j X:\abs\j3 X:\cmp\real' | Out-Null; Note "Explorer deletes a junction: $([S]::Op(3, 'X:\abs\j3', $null))"; Ck 'junctions deleted, target kept' { "$(Test-Path X:\abs\j2) $(Test-Path X:\abs\j3) $(Tree X:\cmp\real)" } "False False $keep"
# NTFS links to the ext volume
cmd /c 'rd C:\jx & rd C:\dx & del C:\fx & mklink /j C:\jx X:\cmp\real & mklink /d C:\dx X:\cmp\real & mklink C:\fx X:\cmp\real\keep.txt' 2>&1 | Out-Null
Ck 'NTFS junction to ext' { Tree C:\jx } $keep; Ck 'NTFS dir link to ext' { Tree C:\dx } $keep; Ck 'NTFS file link to ext' { Txt C:\fx } keep; [IO.File]::WriteAllText('C:\jx\w.txt', 'w'); Ck 'write through the NTFS junction' { Txt X:\cmp\real\w.txt } w; [IO.File]::Delete('C:\jx\w.txt')
cmd /c 'rd /s /q C:\jx & rd C:\dx & del C:\fx'; Ck 'NTFS links deleted, ext target kept' { Tree X:\cmp\real } $keep
# shortcuts
$w = New-Object -ComObject WScript.Shell; $sh = New-Object -ComObject Shell.Application
function Lnk($f, $t) { $s = $w.CreateShortcut($f); $s.TargetPath = $t; $s.Save() }
function Res($f) { $l = $sh.NameSpace((Split-Path $f)).ParseName((Split-Path $f -Leaf)).GetLink; $l.Resolve(1) | Out-Null; $l.Path }
foreach ($r in 'C:\cmp', 'X:\cmp') { mkdir $r\sc\other | Out-Null; foreach ($k in 't', 'ren', 'mov') { [IO.File]::WriteAllText("$r\sc\$k.txt", $k); Lnk "$r\sc\$k.lnk" "$r\sc\$k.txt" } ; Lnk "$r\sc\dir.lnk" "$r\real"; Lnk "$r\sc\link.lnk" "$r\tree\fl" }
Lnk X:\cmp\sc\toC.lnk C:\cmp\sc\t.txt; Lnk C:\cmp\sc\toX.lnk X:\cmp\sc\t.txt
Ck 'shortcut ext to NTFS' { Res X:\cmp\sc\toC.lnk } C:\cmp\sc\t.txt; Ck 'shortcut NTFS to ext' { Res C:\cmp\sc\toX.lnk } X:\cmp\sc\t.txt
Same 'shortcut' { param($r) (Res "$r\sc\t.lnk").Substring(2) }; Same 'shortcut to a directory' { param($r) (Res "$r\sc\dir.lnk").Substring(2) }; Same 'shortcut to a link' { param($r) (Res "$r\sc\link.lnk").Substring(2) }
Same 'shortcut opened' { param($r) $p = Start-Process cmd "/c type $r\sc\t.txt > $r\sc\out.txt" -PassThru -Wait -WindowStyle Hidden; Txt "$r\sc\out.txt" }
Same 'shortcut, target renamed' { param($r) [IO.File]::Move("$r\sc\ren.txt", "$r\sc\ren2.txt"); (Res "$r\sc\ren.lnk").Substring(2) }
Same 'shortcut, target moved' { param($r) [IO.File]::Move("$r\sc\mov.txt", "$r\sc\other\mov.txt"); (Res "$r\sc\mov.lnk").Substring(2) }
Same 'shortcut deleted' { param($r) "$([S]::Op(3, "$r\sc\t.lnk", $null)) $(Test-Path "$r\sc\t.lnk") $(Txt "$r\sc\t.txt")" }
