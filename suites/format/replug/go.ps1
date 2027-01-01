# a partition that has the type of Linux, formatted in the window of VolFormat, keeps this type : Ext2Srv gives it its letter again when it comes back
. C:\t\note.ps1; . C:\t\dialogs.ps1; . C:\t\place.ps1
trap { Note "ERROR $_ line $($_.InvocationInfo.ScriptLineNumber)"; continue }
$bad = 0; function check($w, $g, $e) { if ("$g" -eq "$e") { Note "OK   $w = $g" } else { Note "FAIL $w = $g, expected $e"; $script:bad++ } }
Get-Process ServerManager -EA 0 | Stop-Process -Force
Import-Certificate -FilePath C:\t\test.cer -CertStoreLocation Cert:\LocalMachine\Root | Out-Null
Place-Programs; check 'driver' (Get-Service Ext2Fsd).Status Running; check 'service' (Get-Service Ext2Srv).Status Running
foreach ($n in 2, 3, 4) { $k = "HKLM:\SOFTWARE\VolFormat\FileSystems\ext$n"; New-Item $k -Force | Out-Null; Set-ItemProperty $k Library "C:\Windows\System32\uext$n.dll"; Set-ItemProperty $k BlockSizes '1024 2048 4096'; New-ItemProperty $k LabelMax -Value 16 -PropertyType DWord -Force | Out-Null }
Add-Type @'
using System; using System.Text; using System.Collections.Generic; using System.Runtime.InteropServices;
public static class UI { delegate bool EP(IntPtr h, IntPtr p); [DllImport("user32")] static extern bool EnumWindows(EP f, IntPtr p); [DllImport("user32")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid); [DllImport("user32")] static extern bool IsWindowVisible(IntPtr h);
 [DllImport("user32")] public static extern IntPtr GetDlgItem(IntPtr h, int id); [DllImport("user32")] public static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
 [DllImport("user32", CharSet=CharSet.Unicode)] public static extern IntPtr SendMessageW(IntPtr h, uint m, IntPtr w, string l); [DllImport("user32", CharSet=CharSet.Unicode)] public static extern IntPtr SendMessageW(IntPtr h, uint m, IntPtr w, StringBuilder l); [DllImport("user32", CharSet=CharSet.Unicode)] public static extern IntPtr SendMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
 [DllImport("kernel32", CharSet=CharSet.Unicode)] public static extern uint QueryDosDeviceW(string n, StringBuilder t, uint c);
 // the window of the program, or its message box, that has no list of drives
 public static IntPtr Window(int pid, bool box) { IntPtr r = IntPtr.Zero; EnumWindows((h, p) => { uint q; GetWindowThreadProcessId(h, out q); if (q == pid && IsWindowVisible(h) && (GetDlgItem(h, 1001) == IntPtr.Zero) == box) r = h; return true; }, IntPtr.Zero); return r; }
 public static string Text(IntPtr h) { var s = new StringBuilder(1024); SendMessageW(h, 0x0D, (IntPtr)1024, s); return s.ToString().Replace("\r", " ").Replace("\n", " "); }
 public static string Device(string n) { var s = new StringBuilder(512); QueryDosDeviceW(n, s, 512); return s.ToString(); } }
'@
function Fmt($n, $what, $label) { $p = Start-Process C:\t\VolFormat.exe $what -PassThru; $m = [IntPtr]::Zero
  foreach ($i in 1..100) { Start-Sleep -Milliseconds 200; $m = [UI]::Window($p.Id, $false); if ($m -ne 0) { break } }
  if ($m -eq 0) { Note "FAIL $n no window of VolFormat for $what : $([UI]::Text([UI]::GetDlgItem([UI]::Window($p.Id, $true), 0xFFFF)))"; $script:bad++; Note "SHOT $n"; Start-Sleep 5; Stop-Process $p -EA 0; return }
  $c = [UI]::GetDlgItem($m, 1002); $i = [int][UI]::SendMessageW($c, 0x158, [IntPtr](-1), 'ext4'); [void][UI]::SendMessageW($c, 0x14E, [IntPtr]$i, [IntPtr]0); [void][UI]::SendMessageW($m, 0x111, [IntPtr](0x10000 + 1002), $c)
  [void][UI]::SendMessageW([UI]::GetDlgItem($m, 1004), 0x0C, [IntPtr]0, $label); [void][UI]::SendMessageW([UI]::GetDlgItem($m, 1005), 0xF1, [IntPtr]1, [IntPtr]0)
  [void][UI]::PostMessageW($m, 0x111, [IntPtr]1, [IntPtr]0); $done = $false
  foreach ($j in 1..600) { Start-Sleep -Milliseconds 200; $b = [UI]::Window($p.Id, $true); if ($b -eq 0) { continue }
    $t = [UI]::Text([UI]::GetDlgItem($b, 0xFFFF)); Note "   | $t"; $yes = [UI]::GetDlgItem($b, 6) -ne 0; $done = $t -like '*Format complete*'
    [void][UI]::PostMessageW($b, 0x111, [IntPtr]$(if ($yes) { 6 } else { 2 }), [IntPtr]0); Start-Sleep 1; if (!$yes) { break } }
  check "$n formatted, index of ext4 in the list $i" $done True
  [void][UI]::PostMessageW($m, 0x111, [IntPtr]2, [IntPtr]0); if (!$p.WaitForExit(10000)) { Note "VolFormat is still open"; Stop-Process $p -EA 0 } }
function Letter($label, $sec) { $t = Get-Date; do { foreach ($d in [IO.DriveInfo]::GetDrives()) { try { if ($d.IsReady -and $d.VolumeLabel -eq $label) { Note "   $label = $($d.Name) $($d.DriveFormat) after $([int]((Get-Date) - $t).TotalSeconds) s"; return $d.Name.Substring(0, 1) } } catch { } }; Start-Sleep -Milliseconds 500 } while (((Get-Date) - $t).TotalSeconds -lt $sec); '' }
function Disk($s) { foreach ($i in 1..60) { $d = Get-Disk | ? { "$($_.SerialNumber)".Trim() -eq $s }; if ($d) { return $d.Number }; Start-Sleep 1 }; -1 }
function PartType($s) { $q = Get-Partition -DiskNumber (Disk $s) -PartitionNumber 1; if ($q.GptType) { $q.GptType } else { $q.MbrType } }
$linux = '{0fc63daf-8483-4772-8e79-3d69d8477de4}'
foreach ($c in @('UMBR', 'OLDMBR', 131), @('UGPT', 'OLDGPT', $linux), @('UNEW', '', $linux)) { $n, $old, $type = $c; $d = Disk $n; Note "=== $n disk $d"; check "$n type before" (PartType $n) $type
  if ($old) { $l = Letter $old 60; check "$n letter before" ([bool]$l) True; $what = "${l}:" }
  if (!$old -or !$l) { $what = [UI]::Device("Harddisk${d}Partition1") }
  Note "$n is $what"; Fmt $n $what "N$n"; check "$n type after the format" (PartType $n) $type
  # before this change nothing announces the new file system of a partition without a letter
  $l1 = Letter "N$n" 20; if ($old) { check "$n keeps its letter" $l1 $l } else { Note "$n letter right after the format, before it is replugged : '$l1'" }
  if ($l1) { $h = [IO.File]::Create("${l1}:\kept.txt"); $h.Write([byte[]](65, 66, 67), 0, 3); $h.Flush($true); $h.Close() }
  foreach ($i in 1, 2) { Note "PULL $n"; Start-Sleep 8; if ($l1) { check "$n letter gone, $i" ("${l1}:\" -in [IO.Directory]::GetLogicalDrives()) False }
    Note "MON drive_add 0 if=none,id=r$n$i,format=raw,file=/mnt/w/$n.raw,cache=writeback"; Note "MON device_add usb-storage,bus=xhci.0,id=$n,drive=r$n$i,serial=$n,removable=on"; Start-Sleep 5
    $l2 = Letter "N$n" 60; check "$n letter after replug $i" ([bool]$l2) True; check "$n type after replug $i" (PartType $n) $type
    if ($l1) { check "$n same letter, $i" $l2 $l1; check "$n file, $i" $(try { [IO.File]::ReadAllText("${l2}:\kept.txt") } catch { "$_" }) ABC }
    elseif ($l2) { $h = [IO.File]::Create("${l2}:\kept.txt"); $h.Write([byte[]](65, 66, 67), 0, 3); $h.Flush($true); $h.Close() }; if ($l2) { $l1 = $l2 } }
  Note "PULL $n"; Start-Sleep 6 }
Note "failed: $bad"; Note ' FIN'
