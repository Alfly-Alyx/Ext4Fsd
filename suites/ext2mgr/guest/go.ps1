. C:\t\note.ps1
trap { Note "ERROR $_ line $($_.InvocationInfo.ScriptLineNumber)"; continue }
$bad = 0; function check($w, $g, $e) { if ("$g" -eq "$e") { Note "OK   $w = $g" } else { Note "FAIL $w = $g, expected $e"; $script:bad++ } }
function Shot($n) { Note "SHOT $n"; Start-Sleep 9 }
function Key($k) { Note "KEY $k"; Start-Sleep 5 }
function Mon($c) { Note "MON $c"; Start-Sleep 12 }
(New-Object -ComObject Shell.Application).MinimizeAll(); Start-Sleep 20; Get-Process ServerManager -EA 0 | Stop-Process -Force
foreach ($e in Get-WinEvent -FilterHashtable @{LogName='System'; Id=1001} -EA 0) { Note "bugcheck event: $($e.Message)" }
Add-Type -Name U -Namespace W -MemberDefinition @'
[DllImport("user32.dll")] public static extern IntPtr FindWindowEx(IntPtr p, IntPtr a, string c, string t);
[DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
[DllImport("user32.dll", CharSet=CharSet.Ansi)] public static extern IntPtr SendMessage(IntPtr h, uint m, IntPtr w, System.Text.StringBuilder l);
[DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr h, int id);
[DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
[DllImport("user32.dll")] public static extern IntPtr GetLastActivePopup(IntPtr h);
[DllImport("kernel32.dll", CharSet=CharSet.Ansi)] public static extern uint QueryDosDeviceA(string n, System.Text.StringBuilder b, uint l);
'@
Import-Certificate -FilePath C:\t\test.cer -CertStoreLocation Cert:\LocalMachine\Root | Out-Null
Copy-Item C:\t\Ext2Fsd.sys C:\Windows\System32\drivers\Ext2Fsd.sys
sc.exe create Ext2Fsd type= filesys start= demand binPath= C:\Windows\System32\drivers\Ext2Fsd.sys | Out-Null
$k = 'HKLM:\SYSTEM\CurrentControlSet\Services\Ext2Fsd'; New-Item "$k\Parameters", "$k\Volumes" -Force | Out-Null
foreach ($p in @{AutoMount = 1; CheckingBitmap = 0; Ext3ForceWriting = 1; WritingSupport = 1 }.GetEnumerator()) { New-ItemProperty "$k\Parameters" $p.Key -Value $p.Value -PropertyType DWord -Force | Out-Null }
New-ItemProperty "$k\Parameters" CodePage -Value utf8 | Out-Null
sc.exe start Ext2Fsd | Out-Null; check 'driver' (Get-Service Ext2Fsd).Status Running
sc.exe create Ext2Srv binPath= C:\t\Ext2Srv.exe start= auto | Out-Null; Start-Service Ext2Srv -EA 0; check 'Ext2Srv' (Get-Service Ext2Srv).Status Running
foreach ($d in Get-CimInstance Win32_DiskDrive | sort Index) { Note "disk $($d.Index): $($d.Model)" }
foreach ($d in Get-CimInstance Win32_CDROMDrive) { Note "cdrom $($d.Drive) $($d.Name)" }
$cd = (Get-CimInstance Win32_CDROMDrive | select -First 1).Drive.Substring(0, 1)
$fat = (Get-Volume | ? FileSystemLabel -eq 'FATCARD').DriveLetter; $ext = (Get-Volume | ? FileSystemLabel -eq 'EXTCARD').DriveLetter; Note "ext $ext dvd $cd fat card $fat"
function Letters { $r = @(); foreach ($c in 65..90) { $b = [Text.StringBuilder]::new(500); if ([W.U]::QueryDosDeviceA("$([char]$c):", $b, 500)) { $r += "$([char]$c)=$b" } }; $r -join ' ' }
function Has($l) { $b = [Text.StringBuilder]::new(500); [bool][W.U]::QueryDosDeviceA("${l}:", $b, 500) }
function ReadHello($l) { try { [IO.File]::ReadAllText("${l}:\HELLO.TXT").Trim() } catch { 'unreadable' } }
function Ejct { (New-Object -ComObject Shell.Application).NameSpace(17).ParseName("${cd}:\").InvokeVerb('Eject'); Start-Sleep 12 }
function Cycle($n, $want) {
  check "$n letter before" (Has $cd) $true; check "$n dvd before" (ReadHello $cd) bonjour
  Ejct; check "$n DVD letter after eject from Windows" (Has $cd) $want; check "$n dvd out" (ReadHello $cd) unreadable
  if ($n -ne 'closed') { Shot "$n-ejected" }
  Mon 'eject -f cd0'; Mon 'change cd0 /mnt/w/cd.iso raw'
  check "$n DVD letter after insertion" (Has $cd) $want; check "$n dvd readable again" (ReadHello $cd) $(if ($want) { 'bonjour' } else { 'unreadable' })
  if ($want) { Mon 'eject cd0'; check "$n DVD letter after eject with the button" (Has $cd) $true; Mon 'eject -f cd0'; Mon 'change cd0 /mnt/w/cd.iso raw'; check "$n dvd readable after button" (ReadHello $cd) bonjour }
  if ($fat) { check "$n card before" (ReadHello $fat) bonjour; Mon 'eject -f fatcard'; check "$n card letter after removal" (Has $fat) $want; Note "letters: $(Letters)"
    Mon 'change fatcard /mnt/w/fat.raw raw'; check "$n card letter after insertion" (Has $fat) $want; check "$n card readable again" (ReadHello $fat) $(if ($want) { 'bonjour' } else { 'unreadable' }) }
}
function ExtCard {
  Note "ext card out"; Mon 'eject -f extcard'; Note "letters: $(Letters)"; Mon 'change extcard /mnt/w/ext.raw raw'; Note "letters: $(Letters)"
  $e = [IO.DriveInfo]::GetDrives() | ? { $_.IsReady -and $_.DriveFormat -like 'EXT*' } | % { "$($_.Name)$($_.VolumeLabel)" }; Note "ext volumes: $($e -join ' ')"
}
function Props($n) {
  [W.U]::SetForegroundWindow($p.MainWindowHandle) | Out-Null; Key down; [W.U]::PostMessage($p.MainWindowHandle, 0x111, [IntPtr]$ID_PROPERTY, 0) | Out-Null; Start-Sleep 5
  $h = [W.U]::GetLastActivePopup($p.MainWindowHandle); $r = @{}
  foreach ($i in $IDS.GetEnumerator()) { $b = [Text.StringBuilder]::new(300); [W.U]::SendMessage([W.U]::GetDlgItem($h, $i.Value), 13, [IntPtr]299, $b) | Out-Null; $r[$i.Key] = "$b"; Note "$n properties $($i.Key): '$b'" }
  Shot "$n-properties"; Key esc; $r }
$ID_PROPERTY = 32778; $IDS = @{ vendor = 1031; product = 1032; serial = 1033 }
Note "letters: $(Letters)"
$v = (Get-Content C:\t\version.txt).Trim(); if ($v -eq 'new') { Cycle closed $true }
if ($v -eq 'extcard') { Note "file: $(ReadHello $ext)"; foreach ($i in 1..4) { ExtCard }; Note ' FIN'; exit }
foreach ($v in $v) {
  Note "=== $v"; Copy-Item C:\t\Mgr-$v.exe C:\t\Ext2Mgr.exe -Force
  $p = Start-Process C:\t\Ext2Mgr.exe -PassThru; Start-Sleep 20; $p.Refresh(); Note "window '$($p.MainWindowTitle)' letters: $(Letters)"; Shot "$v-window"; Key tab; Key end; Shot "$v-window2"; Key shift-tab
  if ($v -ne 'pr110') { $r = Props $v; if ($v -eq 'new') { check 'new properties product' ($r.product -like 'QEMU HARDDISK*' -or $r.product -like 'WDC*') $true } }
  Cycle $v ($v -ne 'master')
  check "$v still running" (!$p.HasExited) $true; Shot "$v-after"; Note "failed: $bad"; ExtCard; Shot "$v-ext"; Stop-Process $p -Force -EA 0; Start-Sleep 3
}
Note "failed: $bad"
Note ' FIN'
