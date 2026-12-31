. C:\t\note.ps1
trap { Note "ERROR $_ line $($_.InvocationInfo.ScriptLineNumber)"; continue }
. C:\t\driver.ps1; $MB = 1MB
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
function Files { if (!(Test-Path X:\all.md5)) { return 'not readable' }; $n = 0; $b = 0
  foreach ($l in [IO.File]::ReadAllLines('X:\all.md5')) { $h, $f = $l -split '  ', 2; $n++; try { if ((Get-FileHash -Algorithm MD5 ("X:\" + $f.Substring(2).Replace('/', '\')) -EA Stop).Hash -ne $h) { $b++ } } catch { $b++ } }; "$($n-$b) of $n" }
function State($w) { $p = Get-Partition -DiskNumber $k.Number -PartitionNumber 1 -EA 0; $v = Get-Volume -DriveLetter X -EA 0
  Note "STATE $($k.SerialNumber.Trim()) $w : partition $([math]::Round($p.Size/$MB)) MB, volume $([math]::Round($v.Size/$MB)) MB $($v.FileSystem)($($v.FileSystemType)), files $(Files)" }
function Dp($what, [string[]]$c) { @("select disk $($k.Number)", 'select partition 1') + $c | Set-Content C:\t\dp.txt; $j = Start-Job { diskpart /s C:\t\dp.txt }; if (!(Wait-Job $j -Timeout 120)) { Note "TIMEOUT diskpart $what" }
  $o = @(Receive-Job $j | ? { "$_".Trim() } | select -Skip 5); Remove-Job $j -Force; Note "DISKPART $what : $($o -join ' | ')"; Start-Sleep 2 }
function Resz($what, [scriptblock]$c) { try { $r = & $c; Note "POWERSHELL $what : ok $r" } catch { Note "POWERSHELL $what : $("$_".Trim() -replace '\s+', ' ')" }; Start-Sleep 2 }
function Supported { $s = Get-PartitionSupportedSize -DiskNumber $k.Number -PartitionNumber 1 -EA Stop; "min $([math]::Round($s.SizeMin/$MB)) max $([math]::Round($s.SizeMax/$MB)) MB" }
function Size($m) { Resize-Partition -DiskNumber $k.Number -PartitionNumber 1 -Size ($m*$MB) -EA Stop }
Note "Windows $([Environment]::OSVersion.Version) build $((Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion').CurrentBuild)"
Start-Ext2Fsd; $par = 'HKLM:\SYSTEM\CurrentControlSet\Services\Ext2Fsd\Parameters'
# bits of the study driver: 1 accept extend, 4 accept shrink, 128 answers of NTFS, NTFS as the name for 2 all, 8 vds, 16 svchost, 32 WmiPrvSE, 64 mmc, 256 defragsvc
function Mode($m) { New-ItemProperty $par ResizeStudy -Value $m -PropertyType DWord -Force | Out-Null; Restart-Service vds -EA 0; Note "######## MODE $m" }
function Pids { Get-CimInstance Win32_Service | ? { $_.ProcessId -and $_.PathName -match 'svchost' } | % { Note "PID $($_.ProcessId) $($_.Name)" } }
function Free { "$([IO.DriveInfo]::new('X').DriveFormat), free $([math]::Round([IO.DriveInfo]::new('X').AvailableFreeSpace/$MB)) MB" }
function Grow { Resz 'supported size' { Supported }; Dp 'extend' 'extend size=100'; State 'after diskpart extend'; Resz 'grow to 450' { Size 450 }; State 'after powershell grow' }
function Shrink { Resz 'supported size' { Supported }; Dp 'shrink querymax' 'shrink querymax'; Dp 'shrink' 'shrink desired=50 minimum=50'; State 'after diskpart shrink'; Resz 'shrink to 200' { Size 200 }; State 'after powershell shrink' }
foreach ($x in @('E1', 9), @('E2', 41)) { Mode $x[1]; On $x[0]; State 'before'; Grow; Off }
foreach ($x in @('R1', 396), @('R2', 428), @('R3', 156)) { Mode $x[1]; On $x[0]; State 'before'; Shrink; Off }
Pids
Note '######## the optimization of Windows'
function Run-It($w, $exe, $a) { $t = Get-Date; $p = Start-Process C:\Windows\System32\cmd.exe "/c $exe $a > C:\t\d.txt 2>&1" -PassThru -WindowStyle Hidden; $null = $p.Handle; if (!$p.WaitForExit(300000)) { Note "TIMEOUT $w"; $p.Kill() }
  Note "OPTIMIZE $w : exit $($p.ExitCode), $([int]((Get-Date) - $t).TotalSeconds) s : $((Get-Content C:\t\d.txt | ? { $_.Trim() } | % { $_.Trim() }) -join ' | ')"; Note "files $(Files), $(Free)" }
foreach ($x in @('F0', 0), @('F1', 384), @('F2', 144)) { Mode $x[1]; Restart-Service defragsvc -EA 0; On $x[0]; State 'before'; Run-It "$($x[0]) analysis" defrag.exe 'X: /A /V'; Run-It "$($x[0]) defragment" defrag.exe 'X: /D /V'; Run-It "$($x[0]) optimize" defrag.exe 'X: /O /V'; Run-It "$($x[0]) trim" defrag.exe 'X: /L /V'; Run-It "$($x[0]) consolidate" defrag.exe 'X: /X /V'
  $n = (Get-ScheduledTask ScheduledDefrag).Actions[0]; Note "scheduled: $($n.Execute) $($n.Arguments)"; Run-It "$($x[0]) as scheduled" defrag.exe '-c -h -o'
  [IO.File]::WriteAllText('X:\last.txt', 'written afterwards'); State 'after the optimization'; Off }
Pids
Note '######## Disk Management'
(New-Object -ComObject Shell.Application).MinimizeAll(); Get-Process ServerManager -EA 0 | Stop-Process -Force
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes, System.Windows.Forms; $A = [Windows.Automation.AutomationElement]; $T = [Windows.Automation.TreeScope]
Add-Type -Name M -Namespace W -MemberDefinition '[DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y); [DllImport("user32.dll")] public static extern void mouse_event(uint f, uint x, uint y, uint d, IntPtr e); [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);'
function Gui($w) { $p = Start-Process mmc.exe C:\Windows\System32\diskmgmt.msc -PassThru -WindowStyle Maximized; Start-Sleep 25; $p.Refresh(); [void][W.M]::SetForegroundWindow($p.MainWindowHandle); Start-Sleep 2
# the list has the focus: typing its name selects the volume, then the menu of the volume is opened with the keyboard
[Windows.Forms.SendKeys]::SendWait('{(}X'); Start-Sleep 3; [Windows.Forms.SendKeys]::SendWait('+{F10}'); Start-Sleep 4; Note "SHOT menu$w"; Start-Sleep 6
foreach ($m in $A::RootElement.FindAll($T::Descendants, (New-Object Windows.Automation.PropertyCondition $A::ControlTypeProperty, ([Windows.Automation.ControlType]::MenuItem)))) { if ($m.Current.Name -match 'Extend|Shrink|Format|Delete Vol') { Note "MENU '$($m.Current.Name)' enabled $($m.Current.IsEnabled)" } } [Windows.Forms.SendKeys]::SendWait('{ESC}{ESC}'); Stop-Process -Id $p.Id -Force }
foreach ($x in @('GE', 9), @('GR', 396), @('GA', 477)) { Mode $x[1]; On $x[0]; Gui $x[0]; State 'after Disk Management'; Off }
Note "failed: $bad"; Note ' FIN'
