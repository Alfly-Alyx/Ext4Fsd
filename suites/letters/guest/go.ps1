. C:\t\note.ps1
trap { Note "ERROR $_ line $($_.InvocationInfo.ScriptLineNumber)"; continue }
$bad = 0; function check($w, $g, $e) { if ("$g" -eq "$e") { Note "OK   $w = $g" } else { Note "FAIL $w = $g, expected $e"; $script:bad++ } }
function Shot($n) { Note "SHOT $n"; Start-Sleep 9 }
function Key($k) { Note "KEY $k"; Start-Sleep 5 }
function Mon($c) { Note "MON $c"; Start-Sleep 12 }
(New-Object -ComObject Shell.Application).MinimizeAll(); Start-Sleep 15; Get-Process ServerManager -EA 0 | Stop-Process -Force
New-Item 'HKLM:\SOFTWARE\Microsoft\Windows\Windows Error Reporting' -Force | Out-Null; Set-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows\Windows Error Reporting' DontShowUI 1
Add-Type -TypeDefinition @"
using System; using System.Text; using System.Threading; using System.Diagnostics; using System.Runtime.InteropServices;
public static class U {
 public delegate bool EP(IntPtr h, IntPtr l);
 [DllImport("user32.dll")] static extern bool EnumWindows(EP p, IntPtr l);
 [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint p);
 [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
 [DllImport("user32.dll")] static extern bool IsWindowEnabled(IntPtr h);
 [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
 [DllImport("user32.dll", CharSet=CharSet.Ansi)] public static extern IntPtr SendMessage(IntPtr h, uint m, IntPtr w, string l);
 [DllImport("user32.dll", CharSet=CharSet.Ansi)] public static extern int GetWindowTextA(IntPtr h, StringBuilder b, int n);
 [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr h, int id);
 [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
 public struct R { public int l, t, r, b; }
 [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out R r);
 [DllImport("user32.dll")] static extern bool SetCursorPos(int x, int y);
 [DllImport("user32.dll")] static extern void mouse_event(uint f, int x, int y, uint d, IntPtr e);
 [DllImport("kernel32.dll", CharSet=CharSet.Ansi)] public static extern uint QueryDosDeviceA(string n, StringBuilder b, uint l);
 [DllImport("kernel32.dll", CharSet=CharSet.Ansi, SetLastError=true)] static extern IntPtr CreateFileA(string n, uint a, uint s, IntPtr x, uint c, uint f, IntPtr t);
 [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);
 public static IntPtr Top(uint pid) { IntPtr f = IntPtr.Zero; EnumWindows((h, l) => { uint p; GetWindowThreadProcessId(h, out p); if (p == pid && IsWindowVisible(h) && IsWindowEnabled(h)) { f = h; return false; } return true; }, IntPtr.Zero); return f; }
 public static void Click(IntPtr h, int dx, int dy) { R r; GetWindowRect(h, out r); SetCursorPos(r.l + dx, r.t + dy); Thread.Sleep(200); mouse_event(2, 0, 0, 0, IntPtr.Zero); Thread.Sleep(50); mouse_event(4, 0, 0, 0, IntPtr.Zero); Thread.Sleep(700); }
 public static string Pipe(string name, int threads, int count) { int busy = 0, fail = 0; double max = 0; object o = new object(); var all = Stopwatch.StartNew(); var ts = new Thread[threads];
  for (int i = 0; i < threads; i++) { ts[i] = new Thread(() => { for (int k = 0; k < count; k++) { var w = Stopwatch.StartNew(); while (true) { IntPtr h = CreateFileA(name, 0xC0000000, 0, IntPtr.Zero, 3, 0, IntPtr.Zero); if (h != new IntPtr(-1)) { CloseHandle(h); break; } int e = Marshal.GetLastWin32Error(); if (e == 231) Interlocked.Increment(ref busy); else Interlocked.Increment(ref fail); if (w.ElapsedMilliseconds > 20000) break; Thread.Sleep(1); } lock (o) max = Math.Max(max, w.Elapsed.TotalMilliseconds); } }); ts[i].Start(); }
  foreach (var t in ts) t.Join(); return threads + "x" + count + " connections: " + all.ElapsedMilliseconds + " ms, longest " + max.ToString("F1") + " ms, busy " + busy + ", other errors " + fail; }
}
"@
function Dev($l) { $b = [Text.StringBuilder]::new(500); if ([U]::QueryDosDeviceA("${l}:", $b, 500)) { "$b" } else { '' } }
function Letters { (65..90 | % { $d = Dev ([char]$_); if ($d) { "$([char]$_)=$d" } }) -join ' ' }
function ReadHello($l) { try { [IO.File]::ReadAllText("${l}:\HELLO.TXT").Trim() } catch { 'unreadable' } }
$v = (Get-Content C:\t\version.txt).Trim(); Note "=== $v"
Import-Certificate -FilePath C:\t\test.cer -CertStoreLocation Cert:\LocalMachine\Root | Out-Null
Copy-Item C:\t\Ext2Fsd.sys C:\Windows\System32\drivers\Ext2Fsd.sys
sc.exe create Ext2Fsd type= filesys start= demand binPath= C:\Windows\System32\drivers\Ext2Fsd.sys | Out-Null
$k = 'HKLM:\SYSTEM\CurrentControlSet\Services\Ext2Fsd'; New-Item "$k\Parameters", "$k\Volumes" -Force | Out-Null
foreach ($p in @{AutoMount = 0; CheckingBitmap = 0; Ext3ForceWriting = 1; WritingSupport = 1 }.GetEnumerator()) { New-ItemProperty "$k\Parameters" $p.Key -Value $p.Value -PropertyType DWord -Force | Out-Null }
New-ItemProperty "$k\Parameters" CodePage -Value utf8 | Out-Null
sc.exe start Ext2Fsd | Out-Null; check 'driver' (Get-Service Ext2Fsd).Status Running
Copy-Item C:\t\Ext2Srv-$v.exe C:\t\Ext2Srv.exe; Copy-Item C:\t\Ext2Mgr-$v.exe C:\t\Ext2Mgr.exe
$i = Start-Process C:\t\Ext2Srv.exe /installasservice -PassThru; Start-Sleep 4; Shot install; Key ret; if (!$i.WaitForExit(5000)) { Note 'installer still open'; Stop-Process $i -Force }
Start-Service Ext2Srv -EA 0; Start-Sleep 2; check 'Ext2Srv' (Get-Service Ext2Srv).Status Running
Note "service type: $((sc.exe qc Ext2Srv | Select-String TYPE | select -First 1) -replace '\s+', ' ')"
Note "interactive service warnings (event 7030): $(@(Get-WinEvent -FilterHashtable @{LogName = 'System'; Id = 7030 } -EA 0 | ? Message -match 'Ext2').Count)"
$pipe = (Select-String -Path C:\t\pipename.txt -Pattern '.').Line
foreach ($n in 1, 2, 8) { Note "pipe $([U]::Pipe($pipe, $n, 100))" }
$vol = @{}; foreach ($x in Get-Volume) { if ($x.FileSystemLabel) { $vol[$x.FileSystemLabel] = $x } }
$cd = (Get-CimInstance Win32_CDROMDrive | select -First 1).Drive.Substring(0, 1)
$cdn = (mountvol "${cd}:\" /L).Trim()
$nt = $vol['NTVOL'].DriveLetter; $fa = $vol['FATVOL'].DriveLetter; $ntn = (mountvol "${nt}:\" /L).Trim(); $fan = (mountvol "${fa}:\" /L).Trim()
Note "ntfs $nt fat $fa dvd $cd letters: $(Letters)"
function Cmd($h, $id) { [U]::PostMessage($h, 0x111, [IntPtr]$id, [U]::GetDlgItem($h, $id)) | Out-Null; Start-Sleep 3 }
function Title($h) { $b = [Text.StringBuilder]::new(200); [U]::GetWindowTextA($h, $b, 200) | Out-Null; "$b" }
function Change($name, $list, $dy, $button, $to) {
  $p = Start-Process C:\t\Ext2Mgr.exe -PassThru; Start-Sleep 15; $p.Refresh(); $m = [U]::Top($p.Id); [U]::SetForegroundWindow($m) | Out-Null
  [U]::Click([U]::GetDlgItem($m, $list), 120, $dy); Shot "$name-selected"; Cmd $m 32781
  $d = [U]::Top($p.Id); if ($d -eq $m) { Note "$name no dialog"; $script:bad++; Stop-Process $p -Force; return }
  Cmd $d $button; $s = [U]::Top($p.Id); if ($name -eq 'ntfs-lower') { Shot "$name-choose" }
  [U]::SendMessage([U]::GetDlgItem($s, 1028), 0x14D, [IntPtr](-1), "${to}:") | Out-Null; Cmd $s 1; Start-Sleep 4
  foreach ($i in 1..4) { if ($p.HasExited) { break }; $t = [U]::Top($p.Id); if ($t -eq $m) { break }; $x = [U]::GetDlgItem($t, 0xFFFF); if ($x -ne [IntPtr]::Zero) { Note "$name message '$(Title $x)'"; Shot "$name-message$i" }; [U]::PostMessage($t, 0x111, [IntPtr]2, 0) | Out-Null; Start-Sleep 2 }
  if ($p.HasExited) { $e = Get-WinEvent -FilterHashtable @{LogName = 'Application'; Id = 1000 } -MaxEvents 1 -EA 0; Note "$name CRASH exit $('0x{0:X}' -f $p.ExitCode) $(($e.Message -split "`n")[0..3] -join ' ' -replace '\s+', ' ')" } else { Shot "$name-after" }
  check "$name Ext2Mgr running" (!$p.HasExited) $true; if (!$p.HasExited) { Stop-Process $p -Force }; Start-Sleep 2 }
function Volume($name, $list, $dy, $from, $to, $guid) {
  check "$name before" (ReadHello $from) bonjour; Change $name $list $dy 32784 $to; Note "letters: $(Letters)"
  check "$name old letter $from gone" (Dev $from) ''; check "$name readable at new letter $to" (ReadHello $to) bonjour
  foreach ($l in $from, $to) { if (Dev $l) { mountvol "${l}:\" /D; & C:\t\deldos.ps1 $l } }; mountvol "${from}:\" $guid; Start-Sleep 2 }
# rows of the lower list: one partition for each disk, 48 pixels; the upper list: 17 pixels
# Windows 11 has a recovery partition on the first disk: one more row in both lists
$x = @(Get-Partition -DiskNumber (Get-Partition -DriveLetter C).DiskNumber).Count - 1; $xL = 16 * $x; $xU = 17 * $x; Note "other partitions on the disk of Windows: $x"
Volume 'ntfs-lower' 1007 (90 + $xL) $nt R $ntn
Volume 'fat-lower' 1007 (138 + $xL) $fa S $fan
Volume 'ntfs-upper' 1001 (44 + $xU) $nt T $ntn
Volume 'dvd-upper' 1001 (95 + $xU) $cd U $cdn
Change 'ext-lower' 1007 (186 + $xL) 32783 'V'; Note "letters: $(Letters)"
if (!(Dev V)) { Start-Sleep 10; Note "10 s later: $(Letters)"; (Get-Item HKLM:\SYSTEM\MountedDevices).Property | % { Note "  saved $_" }; $q = Get-Item "$k\Volumes"; $q.Property | % { Note "  volume $_ = $($q.GetValue($_))" }; mountvol | Select-String 'Volume\{|:\\|NO MOUNT|\*\*\*' | % { Note "  $_" } }
check 'ext4 readable at V' (ReadHello V) bonjour
# the line "DISK n" above the NTFS partition isn't a volume: no window must open
$p = Start-Process C:\t\Ext2Mgr.exe -PassThru; Start-Sleep 15; $m = [U]::Top($p.Id); [U]::SetForegroundWindow($m) | Out-Null
[U]::Click([U]::GetDlgItem($m, 1007), 120, 74 + $xL); Shot disk-row-selected; Cmd $m 32781; $d = [U]::Top($p.Id); check 'disk row opens a window' ($d -ne $m) $false
if ($d -ne $m) { Shot disk-row-window; Cmd $d 32784; Cmd $d 32783; Start-Sleep 3 }; check 'disk row Ext2Mgr running' (!$p.HasExited) $true; if (!$p.HasExited) { Stop-Process $p -Force }
Note "stop the service"; $t = Get-Date; sc.exe stop Ext2Srv | Out-Null; while ((Get-Service Ext2Srv).Status -ne 'Stopped' -and ((Get-Date) - $t).TotalSeconds -lt 20) { Start-Sleep -Milliseconds 200 }; Note "service $((Get-Service Ext2Srv).Status) after $([int]((Get-Date) - $t).TotalSeconds) s"
Note "failed: $bad"
Note ' FIN'
