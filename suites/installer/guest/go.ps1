. C:\t\note.ps1
trap { Note "ERROR $_ line $($_.InvocationInfo.ScriptLineNumber)"; continue }
. C:\t\driver.ps1; $sys = 'C:\Windows\System32'; Import-Certificate -FilePath C:\t\test.cer -CertStoreLocation Cert:\LocalMachine\Root | Out-Null
Add-Type -TypeDefinition @'
using System; using System.Text; using System.Collections.Generic; using System.Runtime.InteropServices;
public static class Dlg { delegate bool EP(IntPtr h, IntPtr l); [DllImport("user32")] static extern bool EnumWindows(EP f, IntPtr l); [DllImport("user32")] static extern bool EnumChildWindows(IntPtr p, EP f, IntPtr l);
 [DllImport("user32", CharSet=CharSet.Unicode)] static extern int GetClassNameW(IntPtr h, StringBuilder b, int n); [DllImport("user32", CharSet=CharSet.Unicode)] static extern int GetWindowTextW(IntPtr h, StringBuilder b, int n);
 [DllImport("user32")] static extern int GetWindowThreadProcessId(IntPtr h, out int p); [DllImport("user32")] static extern bool IsWindowVisible(IntPtr h); [DllImport("user32")] static extern IntPtr GetForegroundWindow();
 [DllImport("user32")] public static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
 static string T(IntPtr h) { var b = new StringBuilder(200); GetWindowTextW(h, b, 200); return b.ToString().Replace("\r", " ").Replace("\n", " "); }
 // the visible dialogs : handle, process, in front or behind, texts
 public static List<object[]> All() { var r = new List<object[]>(); EnumWindows((h, l) => { var c = new StringBuilder(50); GetClassNameW(h, c, 50); if (c.ToString() == "#32770" && IsWindowVisible(h)) { int p; GetWindowThreadProcessId(h, out p);
   string t = T(h); EnumChildWindows(h, (k, m) => { string x = T(k); if (x != "") t += " / " + x; return true; }, IntPtr.Zero); r.Add(new object[] { h, p, h == GetForegroundWindow() ? "in front" : "BEHIND", t }); } return true; }, IntPtr.Zero); return r; } }
'@
# answers OK to the messages of Ext2Srv and "later" to the question of Windows about a restart, also when they are behind other windows
function Answer { foreach ($w in [Dlg]::All()) { $n = (Get-Process -Id $w[1] -EA 0).ProcessName
  if ($n -in 'Ext2Srv', 'rundll32') { Note "window of $n, $($w[2]) : $($w[3])"; if ($n -eq 'Ext2Srv') { [void][Dlg]::PostMessageW($w[0], 0x111, 1, 0) } else { [void][Dlg]::PostMessageW($w[0], 0x10, 0, 0) } } } }
function Key($k) { Note "KEY $k"; Start-Sleep 6 }; function Shot($n) { Note "SHOT $n"; Start-Sleep 6 }
function Setup($f = 'Ext2Fsd-setup.exe') { $p = Start-Process C:\t\$f $(if ($foreign) { '/S /D=C:\Other folder\Ext2' } else { '/S' }) -PassThru; foreach ($i in 1..100) { if ($p.WaitForExit(3000)) { break }; if ($i -in 40, 80) { Shot "setup$i" }; Answer }; if (!$p.HasExited) { 'timeout' } else { $p.ExitCode } }
function Chkr { ('Registry64', 'Registry32' | % { $k = [Microsoft.Win32.RegistryKey]::OpenBaseKey('LocalMachine', $_).OpenSubKey('Software\VolFormat\Checkers\ext2/ext3/ext4'); if ($k) { $k.GetValue('Library') } }) -join ' ' }
function Vf { Test-Path 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\VolFormat' }
function Reg { ('ext2', 'ext3', 'ext4' | ? { (Get-ItemProperty "HKLM:\SOFTWARE\WOW6432Node\VolFormat\FileSystems\$_" -EA 0).Library -eq "$sys\u$_.dll" }) -join ' ' }
$foreign = Test-Path C:\t\foreign.txt; $vol = Test-Path C:\t\volformat.txt
if ($foreign) { Set-Content $sys\uraw.dll 'another program' }
if ($vol) { $hosts = "$sys\drivers\etc\hosts"; $old = Get-Content $hosts -Raw; Add-Content $hosts "`r`n127.0.0.1 github.com"; ipconfig /flushdns | Out-Null
  check 'offline: exit code' (Setup) 0; check 'offline: VolFormat' (Vf) False; check 'offline: registered' (Reg) ''; check 'offline: driver' (Get-Service Ext2Fsd).Status Running
  Set-Content $hosts $old; ipconfig /flushdns | Out-Null; Note "network: $((Test-NetConnection github.com -Port 443 -WarningAction SilentlyContinue).TcpTestSucceeded)"
  Get-Process Ext2Mgr, Ext2Srv -EA 0 | Stop-Process -Force }
function Apps { (Get-ItemProperty HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\*, HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\* -EA 0 | ? { "$($_.DisplayName) $($_.UninstallString)" -match 'Ext2|ExtFS' } | % DisplayName) -join ' | ' }
if (Test-Path C:\t\upgrade.txt) { check 'old version: exit code' (Setup 'old-setup.exe') 0; Note "programs: $(Apps)"; Get-Process Ext2Mgr -EA 0 | Stop-Process }
check 'exit code' (Setup) 0; Note "programs: $(Apps)"; check 'one entry in the list of programs' @((Apps) -split ' \| ').Count 1; check 'driver' (Get-Service Ext2Fsd).Status Running; if (!$foreign) { check 'license of e2fsck' (Test-Path 'C:\Program Files\Ext2Fsd\Documents\e2fsck-licenses.txt') True }; check 'uext4.dll' (Test-Path $sys\uext4.dll) True
$menu = (Get-ItemProperty HKLM:\SOFTWARE\Classes\Drive\shell\Ext2Fsd.Check -EA 0).'(default)'; $name = (Get-ItemProperty HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\Ext2Fsd -EA 0).DisplayName
Note "language $((Get-UICulture).Name), right-click entry '$menu', program name '$name', start menu: $((Get-ChildItem "$env:ProgramData\Microsoft\Windows\Start Menu\Programs\Ext2Fsd" -Recurse -EA 0 | % BaseName) -join ', ')"
check 'chkdsk registration' (Chkr) "$env:windir\System32\uext4.dll $env:windir\System32\uext4.dll"
if ($vol) { check 'VolFormat installed' (Vf) True; check 'registered' (Reg) 'ext2 ext3 ext4'; Note "right-click: $((Get-ChildItem HKLM:\SOFTWARE\Classes\Drive\shell | % PSChildName) -join ' ')" }
if ($foreign) { check 'foreign uraw.dll kept' "$(Get-Content $sys\uraw.dll)" 'another program' }
$dir = Split-Path (Get-ChildItem 'C:\Program Files*', 'C:\Other folder' -Recurse -Filter Ext2Mgr.exe -EA 0 | select -First 1).FullName; Get-Process Ext2Mgr -EA 0 | Stop-Process; Note "installed in $dir"; if ($vol) { Set-Content "$dir\mine.txt" 'mine' }
Start-Process "$dir\Uninstall.exe"; Start-Sleep 6; Shot question; Key ret; foreach ($i in 1..30) { Start-Sleep 3; Answer; if (!(Test-Path "$dir\Uninstall.exe")) { break } }; Start-Sleep 6; Answer; Shot uninstalled; foreach ($w in [Dlg]::All()) { Note "still open: $($w[3])" }
check 'chkdsk registration removed' (Chkr) ''; check 'license of e2fsck removed' (Test-Path "$dir\Documents\e2fsck-licenses.txt") False; check 'uext4.dll removed' (Test-Path $sys\uext4.dll) False
if ($vol) { check 'entries removed' (Reg) ''; check 'VolFormat kept' (Vf) True }
if ($foreign) { check 'foreign uraw.dll kept after uninstall' "$(Get-Content $sys\uraw.dll)" 'another program' }
check 'left after uninstall' "$(Test-Path $dir) $((Get-ChildItem $dir -Recurse -EA 0 | % Name) -join ' ')".Trim() $(if ($vol) { 'True mine.txt' } else { 'False' })
Note "left in $dir : $((Get-ChildItem $dir -Recurse -EA 0 | % Name) -join ', ')"
Note "failed: $bad"; Note ' FIN'
