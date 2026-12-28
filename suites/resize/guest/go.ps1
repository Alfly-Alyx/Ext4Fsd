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
function Ps($what, [scriptblock]$c) { try { $r = & $c; Note "POWERSHELL $what : ok $r" } catch { Note "POWERSHELL $what : $("$_".Trim() -replace '\s+', ' ')" }; Start-Sleep 2 }
function Supported { $s = Get-PartitionSupportedSize -DiskNumber $k.Number -PartitionNumber 1 -EA Stop; "min $([math]::Round($s.SizeMin/$MB)) max $([math]::Round($s.SizeMax/$MB)) MB" }
function Size($m) { Resize-Partition -DiskNumber $k.Number -PartitionNumber 1 -Size ($m*$MB) -EA Stop }
function Refused { Ps 'supported size' { Supported }; Dp 'shrink querymax' 'shrink querymax'; Dp 'extend' 'extend size=100'; State 'after diskpart extend'; Dp 'shrink' 'shrink desired=50 minimum=50'; State 'after diskpart shrink'
  Ps 'grow to 450' { Size 450 }; State 'after powershell grow'; Ps 'shrink to 200' { Size 200 }; State 'after powershell shrink' }
Note "Windows $([Environment]::OSVersion.Version) build $((Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion').CurrentBuild)"
Note '######## 1. without the driver'
On RAWGROW; State 'before'; Ps 'supported size' { Supported }; Dp 'extend' 'extend size=100'; State 'after diskpart extend'; Ps 'grow to 450' { Size 450 }; State 'after powershell grow'; Off
On RAWSHRK; State 'before'; Dp 'shrink querymax' 'shrink querymax'; Dp 'shrink' 'shrink desired=100 minimum=100'; State 'after diskpart shrink'; Off
On RAWPS; State 'before'; Ps 'supported size' { Supported }; Ps 'shrink to 200' { Size 200 }; State 'after powershell shrink'; Off
On RAWLNX; State 'before'; Refused; Off
Note '######## 2. with the driver, which refuses the requests as the present one does'
Start-Ext2Fsd; $par = 'HKLM:\SYSTEM\CurrentControlSet\Services\Ext2Fsd\Parameters'
function Mode($m) { New-ItemProperty $par ResizeStudy -Value $m -PropertyType DWord -Force | Out-Null; Note "MODE $m" }
Mode 0; foreach ($d in 'D4', 'D4L', 'D3', 'D2') { On $d; State 'before'; Refused; Off }
Note '######## 3. study: the driver accepts "extend" and "shrink" (it changes nothing), then also says its name is NTFS'
Mode 5; On S1; State 'before'; Refused; Off
Mode 3; On S3; State 'before'; Restart-Service vds -EA 0; Ps 'supported size' { Supported }; Dp 'extend' 'extend size=100'; State 'after diskpart extend'; Ps 'grow to 450' { Size 450 }; State 'after powershell grow'; Off
Mode 7; On S7; State 'before'; Restart-Service vds -EA 0; Dp 'shrink querymax' 'shrink querymax'; Dp 'shrink' 'shrink desired=50 minimum=50'; State 'after diskpart shrink'; Off
Note '######## 4. our own way: IOCTL_DISK_GROW_PARTITION and resize2fs'
Mode 0
function Tool($w, $exe, $a) { $o = & cmd /c "C:\t\$exe $a 2>&1"; Note "$w : exit $LASTEXITCODE : $(($o | ? { "$_".Trim() } | select -Last 3) -join ' | ')" }
foreach ($d in 'OWN4', 'OWN2', 'OWNL') { On $d; State 'before'; $dev = '\\.\X:'
  $r = [Vol]::Grow($dev, 1, 200*$MB); Note "OWN $d grow the partition by 200 MB, volume mounted : $r"; State 'partition grown'; Note "length seen by the volume $([Vol]::Len($dev)/$MB) MB"
  Tool "OWN $d e2fsck" e2fsck.exe '-f -y X:'; Tool "OWN $d resize2fs grow" resize2fs.exe 'X:'; Start-Sleep 2; State 'grown'
  [IO.File]::WriteAllBytes('X:\new.bin', (New-Object byte[] (300*$MB))); check "$d 300 MB file after growing" (Get-Item X:\new.bin).Length (300*$MB); Remove-Item X:\new.bin; Write-VolumeCache X -EA 0
  Tool "OWN $d e2fsck" e2fsck.exe '-f -y X:'; Tool "OWN $d resize2fs shrink" resize2fs.exe 'X: 150M'; Start-Sleep 2; State 'filesystem smaller'
  $r = [Vol]::Grow($dev, 1, -300*$MB); Note "OWN $d make the partition 300 MB smaller, volume mounted : $r"; State 'partition smaller'
  [IO.File]::WriteAllText('X:\last.txt', 'written after the resize'); check "$d write" ([IO.File]::ReadAllText('X:\last.txt')) 'written after the resize'; Off }
Note '######## 5. Disk Management'
On GUI; Get-Process ServerManager -EA 0 | Stop-Process -Force; (New-Object -ComObject Shell.Application).MinimizeAll()
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes, System.Windows.Forms; $A = [Windows.Automation.AutomationElement]; $T = [Windows.Automation.TreeScope]
Add-Type -Name M -Namespace W -MemberDefinition '[DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y); [DllImport("user32.dll")] public static extern void mouse_event(uint f, uint x, uint y, uint d, IntPtr e); [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);'
$p = Start-Process mmc.exe C:\Windows\System32\diskmgmt.msc -PassThru -WindowStyle Maximized; Start-Sleep 25; $p.Refresh(); [void][W.M]::SetForegroundWindow($p.MainWindowHandle); Start-Sleep 2
$w = $A::FromHandle($p.MainWindowHandle)
$it = $w.FindAll($T::Descendants, [Windows.Automation.Condition]::TrueCondition) | ? { $_.Current.Name -match '\(X:\)' } | select -First 1
if ($it) { $r = $it.Current.BoundingRectangle; Note "volume in the list: '$($it.Current.Name)' $($it.Current.ControlType.ProgrammaticName)"; [void][W.M]::SetCursorPos([int]($r.X + 25), [int]($r.Y + $r.Height/2)); foreach ($f in 2, 4, 8, 16) { [W.M]::mouse_event($f, 0, 0, 0, 0); Start-Sleep 1 }; Start-Sleep 3
  foreach ($m in $A::RootElement.FindAll($T::Descendants, (New-Object Windows.Automation.PropertyCondition $A::ControlTypeProperty, ([Windows.Automation.ControlType]::MenuItem)))) { if ($m.Current.Name -match 'Extend|Shrink|Format|Delete Vol') { Note "MENU '$($m.Current.Name)' enabled $($m.Current.IsEnabled)" } } } else { Note 'ERROR volume not found in Disk Management' }
Note 'SHOT diskmgmt'; Start-Sleep 8; Stop-Process -Id $p.Id -Force; State 'after Disk Management'; Off
Note "failed: $bad"; Note ' FIN'
