. C:\t\note.ps1; . C:\t\driver.ps1; . C:\t\dialogs.ps1
trap { Note "ERROR $_ line $($_.InvocationInfo.ScriptLineNumber)"; continue }
$sys = 'C:\Windows\System32'; Get-Process ServerManager -EA 0 | Stop-Process -Force
if (Test-Path C:\t\uext.dll) { foreach ($n in 'uext2', 'uext3', 'uext4', 'uraw') { Copy-Item C:\t\uext.dll "$sys\$n.dll" }; Copy-Item C:\t\e2fsck.exe $sys }
Start-Ext2Fsd
function Shot($n) { Note "SHOT $n"; Start-Sleep 5 }
function Mon($c) { Note "MON $c"; Start-Sleep 3 }
function Dirty($l) { $o = (fsutil dirty query "${l}:") -join ' '; if ($o -match 'is NOT Dirty') { 'clean' } elseif ($o -match 'is Dirty') { 'DIRTY' } else { $o } }
function Go($exe, $a) { $o = & $sys\cmd.exe /c "`"$sys\$exe`" $a < C:\t\yes.txt 2>&1"; $script:rc = $LASTEXITCODE; $o | ? { $_ } | Select-Object -Last 6 | % { Note "   | $_" } }
"`r`nY`r`n" | Set-Content C:\t\yes.txt
$mode = (Get-Content C:\t\mode.txt).Trim()
if ($mode -notlike 'gui*') {
  foreach ($e in 'CLEAN2 clean', 'CLEAN3 clean', 'CLEAN4 clean', 'LIVE4 clean', 'LIVE3 clean', 'LIVE2 DIRTY', 'LIVENOJ DIRTY', 'LIVEERR DIRTY', 'ERR DIRTY', 'SBSUM DIRTY', 'JNL DIRTY') {
    $n, $x = $e.Split(' '); On $n; Note "$n file system $([IO.DriveInfo]::new('X').DriveFormat), $((Get-ChildItem X:\ -Recurse -File -EA 0).Count) files"; check "$n state" (Dirty X) $x; Off }
  # damage that is found while the volume is used, and the event that is sent then
  Add-Type -ReferencedAssemblies System.Windows.Forms -TypeDefinition @'
using System; using System.Runtime.InteropServices; using System.Windows.Forms;
public class Ev : NativeWindow { public static string Got = "";
  [DllImport("user32", SetLastError=true)] static extern IntPtr RegisterDeviceNotification(IntPtr w, IntPtr f, int g);
  [DllImport("kernel32", SetLastError=true, CharSet=CharSet.Unicode)] static extern IntPtr CreateFile(string n, uint a, int s, IntPtr p, int c, int f, IntPtr t);
  [DllImport("kernel32")] static extern bool CloseHandle(IntPtr h); IntPtr v;
  public Ev(string n) { CreateHandle(new CreateParams()); v = CreateFile(n, 0x80000000, 7, IntPtr.Zero, 3, 0, IntPtr.Zero);
    IntPtr f = Marshal.AllocHGlobal(80); for (int i = 0; i < 80; i++) Marshal.WriteByte(f, i, 0); Marshal.WriteInt32(f, 0, 56); Marshal.WriteInt32(f, 4, 6); Marshal.WriteIntPtr(f, 16, v);
    IntPtr r = RegisterDeviceNotification(Handle, f, 0); Got = "" + (r == IntPtr.Zero ? "not registered " + Marshal.GetLastWin32Error() : ""); }
  public void Close() { CloseHandle(v); }
  protected override void WndProc(ref Message m) { if (m.Msg == 0x219 && (int)m.WParam == 0x8006 && m.LParam != IntPtr.Zero) { byte[] b = new byte[16]; Marshal.Copy((IntPtr)((long)m.LParam + 32), b, 0, 16); Got += new Guid(b).ToString() + " "; } base.WndProc(ref m); } }
'@
  foreach ($n in 'INO', 'DIRB') { On $n; check "$n state" (Dirty X) clean; $ev = [Ev]::new('\\.\X:')
    if ($n -eq 'INO') { try { [void][IO.File]::ReadAllBytes('X:\f7') } catch { Note "f7: $_" } } else { try { [void](Get-ChildItem X:\d -EA Stop) } catch { Note "d: $_" } }
    for ($i = 0; $i -lt 20; $i++) { [Windows.Forms.Application]::DoEvents(); Start-Sleep -Milliseconds 100 }
    check "$n state after use" (Dirty X) DIRTY; Note "events: $([Ev]::Got)"; check "$n event" ([Ev]::Got -match '799a0960-0a0b-4e03-ad88-2fa7c6ce748a') True; $ev.Close(); [IO.File]::WriteAllText('X:\new.txt', 'x'); Off
    On $n; check "$n state, mounted again" (Dirty X) DIRTY; Off }
  On GSUM; check 'GSUM state' (Dirty X) DIRTY; Off
  On LIVE4; check 'LIVE4 file' ([IO.File]::ReadAllText('X:\hello.txt').Trim()) 'bonjour ext'; check 'LIVE4 second mount' (Dirty X) clean; Off
  # the repair of Windows needs the name of the filesystem also if the root directory is damaged
  foreach ($n in 'RI4 EXT4', 'RI3 EXT3', 'RI2 EXT2', 'RD4 EXT4', 'RD3 EXT3', 'RD2 EXT2') { $n, $f = $n.Split(' '); On $n; try { $g = [IO.DriveInfo]::new('X').DriveFormat } catch { $g = "$_" }; check "$n GetVolumeInformation" $g $f
    try { Note "$n $(@(Get-ChildItem X:\ -EA Stop).Count) entries" } catch { Note "${n}: $_" }; check "$n state" (Dirty X) DIRTY; Go chkdsk.exe 'X: /f'; Note "chkdsk $rc"; try { $g = [IO.DriveInfo]::new('X').DriveFormat } catch { $g = "$_" }; check "$n after chkdsk" "$g $(Dirty X)" "$f clean"; Off }
  Get-WinEvent -FilterHashtable @{ LogName = 'System'; Id = 55 } -EA 0 | ? ProviderName -eq 'Ext2Fsd' | % { Note "EVENT 55 $($_.ProviderName) level $($_.Level) $(($_.Properties | % Value | ? { $_ -is [string] }) -join ',')" }
  On SET4; check 'SET4 before' (Dirty X) clean; Note "fsutil: $((fsutil dirty set X:) -join ' ')"; check 'SET4 marked' (Dirty X) DIRTY; Off
  On SET4; check 'SET4 marked, mounted again' (Dirty X) DIRTY
  if (Test-Path C:\t\uext.dll) { Go chkdsk.exe 'X: /f'; Note "chkdsk $rc"; check 'SET4 after chkdsk' (Dirty X) clean; Off
    On ERR; Go chkdsk.exe 'X: /f'; Note "chkdsk $rc"; check 'ERR after chkdsk' (Dirty X) clean }
  Off
  # volumes that can't be mounted
  if (Get-Disk | ? { "$($_.SerialNumber)".Trim() -eq 'GD' }) { foreach ($n in 'GDE4 EXT4', 'GDE2 EXT2', 'GD EXT4') { $n, $f = $n.Split(' '); On $n; try { $g = [IO.DriveInfo]::new('X').DriveFormat } catch { $g = "$_" }; Note "$n before: file system '$g', state $(Dirty X)"
    cmd /c 'dir X:\ 2>&1' | select -Last 1 | % { Note "   $_" }; Go chkdsk.exe 'X: /f'; Note "chkdsk $rc"; Start-Sleep 2; try { $g = [IO.DriveInfo]::new('X').DriveFormat } catch { $g = "$_" }; if ($n -eq 'GD') { Note "GD after chkdsk $g" } else { check "$n after chkdsk" "$g $(Dirty X) $(@(Get-ChildItem X:\ -File -EA 0).Count) files" "$f clean 40 files" }; Off } }
  Note "failed: $bad"; Note ' FIN'; exit }

Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes
$ae = [Windows.Automation.AutomationElement]; $all = [Windows.Automation.Condition]::TrueCondition
# the texts of all windows except the console of this script, new ones only
$old = @{}
function Texts($e, $d) { if ($d -gt 9) { return }; foreach ($c in $e.FindAll('Children', $all)) { $k = $c.Current; if ($k.Name) { "$($k.ControlType.ProgrammaticName -replace 'ControlType.', ''):$($k.Name)" }; Texts $c ($d + 1) } }
function Windows($t) { try { Windows2 $t } catch { } }
function Windows2($t) { foreach ($w in $ae::RootElement.FindAll('Children', $all)) { $k = $w.Current; if ($k.ClassName -in 'ConsoleWindowClass', 'Shell_TrayWnd', 'Progman', 'CASCADIA_HOSTING_WINDOW_CLASS') { continue }
    $p = (Get-Process -Id $k.ProcessId -EA 0).ProcessName; $x = "[$p $($k.ClassName)] $($k.Name) : $(((Texts $w 0) | select -First 25) -join ' | ')"; if (!$old[$x]) { $old[$x] = 1; Note "WINDOW $t $x" } } }
function Find-Text($re) { try { Find-Text2 $re } catch { } }
function Find-Text2($re) { foreach ($w in $ae::RootElement.FindAll('Children', $all)) { if ($w.Current.ClassName -in 'ConsoleWindowClass', 'Shell_TrayWnd', 'Progman', 'CASCADIA_HOSTING_WINDOW_CLASS') { continue }; foreach ($c in $w.FindAll('Descendants', $all)) { if ($c.Current.Name -match $re) { return $c } } } }
Add-Type -Name M -Namespace N -MemberDefinition '[DllImport("user32")] public static extern bool SetCursorPos(int x, int y); [DllImport("user32")] public static extern void mouse_event(int f, int x, int y, int d, int e);'
# with the mouse, the buttons of the old dialogs can't be invoked
function Press($re, $try = 1) { [void][N.W]::ShowWindow([N.W]::GetConsoleWindow(), 0); for ($i = 0; $i -lt $try; $i++) { $c = Find-Text $re; if ($c) { break }; Start-Sleep -Milliseconds 400 }
  if (!$c) { Note "nothing to press for $re"; return $false }
  $r = $c.Current.BoundingRectangle; if ($r.IsEmpty -or $r.Width -lt 1) { Note "$($c.Current.Name) is not visible"; return $false }
  $x = [int]($r.X + $r.Width / 2); $y = [int]($r.Y + $r.Height / 2); Note "press $($c.Current.Name) at $x,$y"
  [void][N.M]::SetCursorPos($x, $y); Start-Sleep -Milliseconds 300; [N.M]::mouse_event(2, 0, 0, 0, 0); [N.M]::mouse_event(4, 0, 0, 0, 0); $true }
function Watch($t, $s) { $e = (Get-Date).AddSeconds($s); while ((Get-Date) -lt $e) { Windows $t; Start-Sleep -Milliseconds 500 } }
$fix = '^(Scan and fix.*|&?Repair drive|Scan drive|Scan and repair drive.*|Scan and repair)$'
function Repair($t) { if (Press $fix 6) { Watch "$t repair" 20; Shot "$t-repair"; if (Press $fix) { Watch "$t second" 20; Shot "$t-second" }; Note "$t state after the repair $(Dirty $l)"; [void](Press '^Close$') } }
function Plug($n) { Note "=== plug $n"; $script:v0 = @(Get-Volume | ? DriveLetter | % DriveLetter); Mon "drive_add 0 if=none,id=$n,format=raw,file=/mnt/usb/$n.raw"; Mon "device_add usb-storage,bus=xhci.0,drive=$n,id=u$n,removable=on"
  $script:toast = Press 'Select to choose|Tap to choose|problem with this drive|Scan the drive' 25
  $script:l = Get-Volume | ? { $_.DriveLetter -and $_.DriveLetter -notin $v0 } | % DriveLetter | select -First 1
  Note "$n letter '$l'"; if ($l) { Note "$n file system $([IO.DriveInfo]::new("$l").DriveFormat), state $(Dirty $l)" } }
function Unplug($n) { Get-Process | ? { $_.MainWindowTitle -match 'Properties|Error Checking' } | % { if ($_.ProcessName -ne 'explorer' -and $_.Id -ne $PID) { Stop-Process $_ -EA 0 } }
  (New-Object -ComObject Shell.Application).Windows() | % { try { $_.Quit() } catch { } }; if ($l) { Write-VolumeCache $l -EA 0 }; Start-Sleep 3; Mon "device_del u$n"; Start-Sleep 4 }
Add-Type -Name W -Namespace N -MemberDefinition '[DllImport("kernel32")] public static extern System.IntPtr GetConsoleWindow(); [DllImport("user32")] public static extern bool ShowWindow(System.IntPtr h, int n);'
[void][N.W]::ShowWindow([N.W]::GetConsoleWindow(), 0)
Windows start; $sh = New-Object -ComObject Shell.Application
if ($mode -eq 'gui') {
foreach ($n in 'FATBAD2', 'GUIPROP', 'GUI2') { Plug $n; Mon 'sendkey esc'
  # 2. AutoPlay from its menu, 3. the drive opened in the Explorer
  $it = $sh.NameSpace(17).ParseName("${l}:\"); Note "verbs of ${n}: $(($it.Verbs() | % Name) -join ', ')"
  Start-Process explorer.exe "${l}:\"; Watch "$n open" 8; Shot "$n-open"; if ($n -eq 'GD') { Unplug $n; continue }; $sh.Windows() | % { try { $_.Quit() } catch { } }
  # 4. Check, in the Tools page of the properties
  Start-Process powershell "-WindowStyle Hidden -c `$s = New-Object -ComObject Shell.Application; `$s.NameSpace(17).ParseName('${l}:\').InvokeVerb('properties'); Start-Sleep 90"; Watch "$n props" 6
  [void](Press '^File system:$' 5); Mon 'sendkey ctrl-tab'; Start-Sleep 2; Shot "$n-tools"; Mon 'sendkey alt-c'; Watch "$n check" 6; Shot "$n-check"; Repair "$n-check"; Note "$n state $(Dirty $l)"; Unplug $n }
}
function Look($n, $t, $rm) { Note "=== plug $n, $t"; Mon "drive_add 0 if=none,id=$n,format=raw,file=/mnt/usb/$n.raw"; $v0 = @(Get-Volume | ? DriveLetter | % DriveLetter); Mon "device_add usb-storage,bus=xhci.0,drive=$n,id=u$n,removable=$rm"
  Watch "$n $t" 25; $script:l = Get-Volume | ? { $_.DriveLetter -and $_.DriveLetter -notin $v0 } | % DriveLetter | select -First 1; Note "$n letter '$l', $((Get-Volume $l).DriveType), $(Dirty $l)"; Shot "$n-$t"; if ($n -notmatch 'OK') { Repair "$n-$t" }; Unplug $n }
if ($mode -eq 'gui2') { foreach ($n in 'FATOK', 'FATBAD', 'GUIOK', 'GUILIVE', 'GUIBAD', 'GUI2') { Look $n fixed off }
# as on a PC that was used before: what happens with removable drives was already chosen (open the folder)
$h = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\AutoplayHandlers'
foreach ($k in 'UserChosenExecuteHandlers', 'EventHandlersDefaultSelection') { $x = "$h\$k\StorageOnArrival"; New-Item $x -Force | Out-Null; Set-Item $x MSOpenFolder }
foreach ($n in 'FATOK3', 'FATBAD3', 'GUIOK3', 'GUIBAD3') { Look $n default on } }
if ($mode -in 'gui3', 'gui4', 'gui5', 'gui6', 'gui7') { [void][N.W]::ShowWindow([N.W]::GetConsoleWindow(), 0)
  # what Windows shows without another program : how often the notification comes, and if the repair works from there
  Add-Type -Name T -Namespace N -MemberDefinition '[DllImport("user32", CharSet=CharSet.Unicode)] static extern System.IntPtr FindWindowEx(System.IntPtr p, System.IntPtr a, string c, string t); [DllImport("dwmapi")] static extern int DwmGetWindowAttribute(System.IntPtr h, int a, out int v, int s); [DllImport("user32")] static extern bool IsWindowVisible(System.IntPtr h);
    [DllImport("user32")] static extern bool SystemParametersInfo(int a, int p, System.IntPtr v, int f); public static bool Duration(int s) { return SystemParametersInfo(0x2017, 0, (System.IntPtr)s, 0); }
    public static System.IntPtr Toast() { System.IntPtr h = System.IntPtr.Zero; while ((h = FindWindowEx(System.IntPtr.Zero, h, "Windows.UI.Core.CoreWindow", "New notification")) != System.IntPtr.Zero) { int c = 0; DwmGetWindowAttribute(h, 14, out c, 4); if (c == 0 && IsWindowVisible(h)) return h; } return System.IntPtr.Zero; }'
  function Toast-Text { $h = [N.T]::Toast(); if ($h -eq [IntPtr]::Zero) { return '' }; try { return 'toast: ' + ((Texts ($ae::FromHandle($h)) 0) -join ' | ') } catch { return 'toast' } }
  function Attach($n, $rm, $snap = 'off') { $script:v0 = @(Get-Volume | ? DriveLetter | % DriveLetter); $script:t0 = Get-Date; Mon "drive_add 0 if=none,id=$n,format=raw,file=/mnt/usb/$n.raw,snapshot=$snap"; Mon "device_add usb-storage,bus=xhci.0,drive=$n,id=u$n,removable=$rm" }
  function Age { [int]((Get-Date) - $t0).TotalSeconds }
  function Letter { $script:l = Get-Volume | ? { $_.DriveLetter -and $_.DriveLetter -notin $v0 } | % DriveLetter | select -First 1; if (!$l) { return 'no letter' }; "'$l' $((Get-Volume $l -EA 0).DriveType) $([IO.DriveInfo]::new("$l").DriveFormat) $(Dirty $l)" }
  function Events { @(Get-WinEvent -FilterHashtable @{ LogName = 'System'; Id = 55; StartTime = $t0 } -EA 0 | ? ProviderName -eq 'Ext2Fsd').Count }
  function Others { $r = foreach ($w in $ae::RootElement.FindAll('Children', $all)) { try { $k = $w.Current; if ($k.ClassName -notin 'ConsoleWindowClass', 'Shell_TrayWnd', 'Progman', 'WorkerW', 'CASCADIA_HOSTING_WINDOW_CLASS', 'Windows.UI.Core.CoreWindow') { "[$($k.ClassName)] $($k.Name)" } } catch { } }; @($r) -join ', ' }
  function Wait-Toast($s) { $x = ''; while ((Age) -lt $s) { $x = Toast-Text; if ($x) { break }; Start-Sleep -Milliseconds 300 }; if ($x) { Start-Sleep 1; $y = Toast-Text; if ($y) { $x = $y } }; $x }
  # a notification stays or the next one of a queue follows, so close all of them with their button
  function Gone { $q = 0; for ($i = 0; $i -lt 60 -and $q -lt 4; $i++) { $h = [N.T]::Toast(); if ($h -eq [IntPtr]::Zero) { $q++ } else { $q = 0
      try { $c = $ae::FromHandle($h).FindFirst('Descendants', [Windows.Automation.PropertyCondition]::new($ae::NameProperty, 'Dismiss this notification')); if ($i -lt 8) { $c.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke() } else {
        $b = $c.Current.BoundingRectangle; [void][N.M]::SetCursorPos([int]($b.X + $b.Width / 2), [int]($b.Y + $b.Height / 2)); Start-Sleep -Milliseconds 300; [N.M]::mouse_event(2, 0, 0, 0, 0); [N.M]::mouse_event(4, 0, 0, 0, 0); Start-Sleep -Milliseconds 300; [void][N.M]::SetCursorPos(20, 300) } } catch { } }; Start-Sleep -Milliseconds 700 }; if ($q -lt 4) { Note 'the notification stays' } }
  $label = @{ GUIBAD = 'GUIBAD'; VF4 = 'GUIBAD'; VFIX = 'GUIBAD'; GUI2 = 'GUI2'; VF2 = 'GUI2'; VFBOTH2 = 'GUI2'; INO = 'INO'; FATBAD = 'FATBAD'; FATBAD3 = 'FATBAD' }
  function Count($n, $rm, $times, $t) { $c = 0; Gone; for ($j = 1; $j -le $times; $j++) { Attach $n $rm; $x = Wait-Toast 45; $a = Age; $o = Others; $v = Letter; if ($x -match 'problem with this drive|Scan' -and $x -match $label[$n]) { $c++ }; Note "plug $n $rm $t $j : after $a s '$x', windows '$o', $v, event 55 $(Events)"
      if ($j -eq 1) { Shot "$n-$rm-$t" }; Unplug $n; Gone }; Note "COUNT $t $n removable=$rm : $c of $times" }
  if ($mode -in 'gui4', 'gui5', 'gui6', 'gui7') {
    # a letter is there 6 to 7 s after the disk was plugged in, on a slow machine later
    function Wait-Letter { for ($k = 0; $k -lt 60; $k++) { $v = Letter; if ($l) { return "$v after $([math]::Round(((Get-Date) - $t0).TotalSeconds, 1)) s" }; Start-Sleep -Milliseconds 500 }; 'no letter' }
    Add-Type -Name F -Namespace N -MemberDefinition '[DllImport("kernel32", CharSet=CharSet.Unicode, SetLastError=true)] public static extern IntPtr CreateFileW(string n, uint a, uint s, IntPtr p, uint c, uint f, IntPtr t); [DllImport("kernel32", SetLastError=true)] public static extern bool DeviceIoControl(IntPtr h, uint c, byte[] i, int il, byte[] o, int ol, out int n, IntPtr p); [DllImport("kernel32")] public static extern bool CloseHandle(IntPtr h);'
    function Send($c) { $h = [N.F]::CreateFileW("\\.\${l}:", 0x1000A0, 3, [IntPtr]::Zero, 3, 0, [IntPtr]::Zero); $n = 0; $r = [N.F]::DeviceIoControl($h, $c, $null, 0, $null, 0, [ref]$n, [IntPtr]::Zero); if (!$r) { Note ("FAIL send {0:X} {1}" -f $c, [Runtime.InteropServices.Marshal]::GetLastWin32Error()) }; [void][N.F]::CloseHandle($h) }
    # waits for the window or the notification, returns what came first and when
    function Alert($s) { $t = Get-Date; $seen = ''; while (((Get-Date) - $t).TotalSeconds -lt $s) { $g = [math]::Round(((Get-Date) - $t).TotalSeconds, 1); if (Find-Text '^Scan and fix') { return "window after $g s" }; $x = Toast-Text; if ($x -match 'problem with this drive|Scan') { return "notification after $g s for $(if ($x -match '(GUIBAD|GUI2|INO|FATBAD)') { $Matches[1] })" }; if ($x -and $x -ne $seen) { $seen = $x; Note "   other: $($x.Substring(0, [math]::Min(150, $x.Length)))" }; Start-Sleep -Milliseconds 300 }; 'nothing' }
    function Close-Alert { if (Find-Text '^Scan and fix') { Mon 'sendkey esc'; Start-Sleep 1; if (Find-Text '^Scan and fix') { [void](Press '^(Close|Cancel)$') } }; Gone; Start-Sleep 1 }
    function Signal($gap) { Send 0x92408; if ($gap) { Start-Sleep -Milliseconds $gap }; Send 0x92404 }
    function Mounts { @(Get-WinEvent -FilterHashtable @{ LogName = 'System'; Id = 55 } -EA 0 | ? ProviderName -eq 'Ext2Fsd').Count }
    [void][N.T]::Duration(5); $sm = 'C:\t\second.txt'
    if ($mode -eq 'gui7') { # is the folder closed by the removal or by the arrival ? how long does a letter stay after the disk was unplugged ?
      function Folders { @($sh.Windows() | % LocationURL) -join ', ' }
      Attach GUIBAD on on; $v = Wait-Letter; Start-Sleep 8; Gone
      foreach ($c in 'arrival', 'removal', 'both', 'arrival', 'removal', 'both', 'arrival', 'arrival') { Start-Process explorer.exe "${l}:\"; Start-Sleep 5; $b1 = Folders; if ($c -ne 'arrival') { Send 0x92408 }; if ($c -ne 'removal') { Send 0x92404 }; $x = Alert 12
        Note "COUNT ${c}: $x, folder before '$b1', after '$(Folders)'"; Close-Alert; $sh.Windows() | % { try { $_.Quit() } catch { } } }; Unplug GUIBAD; Gone
      foreach ($i in 1..8) { foreach ($n in 'INO', 'GUIOK', 'FATOK') { Attach $n on on; $v = Wait-Letter; if (!$l) { Note "FAIL $n $i no letter"; $bad++; Mon "device_del u$n"; continue }; if ($n -eq 'INO') { try { [void][IO.File]::ReadAllBytes("${l}:\f7") } catch { }; Start-Sleep -Milliseconds ($i * 600) } else { [void](Get-ChildItem "${l}:\"); Start-Sleep 2 }
        Note "MON device_del u$n"; $t1 = Get-Date; while ((Get-Volume | ? DriveLetter -eq $l) -and ((Get-Date) - $t1).TotalSeconds -lt 60) { Start-Sleep -Milliseconds 200 }; Note "COUNT unplugged $n ${i}: $v, letter gone after $([math]::Round(((Get-Date) - $t1).TotalSeconds, 1)) s"; Gone } }
      Attach INO on; $v = Wait-Letter; Start-Sleep 5; Gone; try { [void][IO.File]::ReadAllBytes("${l}:\f7") } catch { }; Note "INO saved: $(Alert 40)"; Close-Alert; Unplug INO; Gone; foreach ($i in 1..3) { Start-Sleep 5; Attach INO on; $x = Alert 30; Note "COUNT INO plugged again ${i}: $x, $(Wait-Letter)"; Close-Alert; Unplug INO; Gone }
      Note "failed: $bad"; Note ' FIN'; exit }
    if ($mode -eq 'gui6') { # Ext2Srv is installed as a service: 2 damaged volumes and a healthy one are plugged in when the user logs on
      $n = if (Test-Path $sm) { [int](Get-Content $sm) } else { 0 }
      if ($n -eq 0) { mkdir C:\t\srv | Out-Null; Copy-Item C:\t\Ext2Srv.exe, C:\t\vcruntime140.dll, C:\t\vcruntime140_1.dll, C:\t\msvcp140.dll C:\t\srv
        sc.exe config Ext2Fsd start= auto | Out-Null; sc.exe create Ext2Srv binPath= C:\t\srv\Ext2Srv.exe start= auto | Out-Null; Note "service: $(sc.exe start Ext2Srv | Select-String STATE, FAILED)"
        foreach ($d in 'GUI2', 'GUIBAD', 'GUIOK') { Attach $d on; Start-Sleep 12; Note "$d $(Letter)"; Gone } }
      else { $t0 = (Get-Process explorer | sort StartTime | select -First 1).StartTime; Note "=== logon $n, service $((Get-Service Ext2Srv).Status), explorer started $((Age)) s ago"
        # closes only the notification that is shown, another one can follow at once
        function Close-One { try { $ae::FromHandle([N.T]::Toast()).FindFirst('Descendants', [Windows.Automation.PropertyCondition]::new($ae::NameProperty, 'Dismiss this notification')).GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke() } catch { Note 'not closed' }; Start-Sleep 2 }
        foreach ($w in 120, 30, 30) { $x = Alert $w; Note "COUNT logon ${n}: $x, $((Age)) s after the start of explorer"; if ($w -eq 120) { Shot "logon$n" }; if ($x -eq 'nothing') { break }; Close-One }
        Gone; foreach ($d in 'E', 'F') { $script:l = $d; Send 0x92F08 }; foreach ($w in 30, 30, 30) { $x = Alert $w; Note "COUNT both at once ${n}: $x"; if ($x -eq 'nothing') { break }; Close-One }
        Note "volumes $(@(Get-Volume | ? DriveLetter | % { "$($_.DriveLetter) $($_.FileSystemLabel) $(Dirty $_.DriveLetter)" }) -join ', ')" }
      if ($n -lt 3) { Set-Content $sm ($n + 1); Note 'restart'; Restart-Computer -Force; Start-Sleep 300; exit }
      Note "failed: $bad"; Note ' FIN'; exit }
    if (Test-Path $sm) { # after a restart with the damaged disk plugged in
      $t0 = Get-Date; $l = (Get-Content $sm).Trim(); Note "=== logon with the damaged disk plugged in: $(Alert 90), $(Dirty $l), others '$(Others)'"; Shot logon; Close-Alert
      foreach ($i in 1..3) { Signal 1000; Note "after logon, signal ${i}: $(Alert 15)"; Close-Alert }; Remove-Item $sm
      if ($mode -eq 'gui5') { Unplug GUI2; Mon 'device_del uFATBAD'; Start-Sleep 4; Gone
      foreach ($i in 0..11) { Attach INO on on; $v = Wait-Letter; if (!$l) { Note "FAIL INO $i no letter"; $bad++; Mon 'device_del uINO'; Start-Sleep 9; continue }; Start-Sleep 2; try { [void][IO.File]::ReadAllBytes("${l}:\f7") } catch { }; Start-Sleep -Milliseconds ($i * 450); Note 'MON device_del uINO'; Start-Sleep 9; Note "COUNT unplugged ${i}: was $v, volumes left $(@(Get-Volume | ? DriveLetter).Count)"; Gone }
      Attach INO on; $v = Wait-Letter; Start-Sleep 4; Gone; try { [void][IO.File]::ReadAllBytes("${l}:\f7") } catch { }; Note "INO saved: $(Alert 40)"; Close-Alert; Unplug INO; Gone; foreach ($i in 1..3) { Attach INO on; $x = Alert 30; Note "COUNT INO plugged again ${i}: $x, $(Letter)"; Close-Alert; Unplug INO; Gone }
      }; Note "failed: $bad"; Note ' FIN'; exit }
    if ($mode -eq 'gui5') { function Folders { @($sh.Windows() | % LocationURL) -join ', ' }
      # damage found in use, then the same but the disk is unplugged before or while the signal is sent
      foreach ($i in 1..4) { Attach INO on on; $v = Wait-Letter; Start-Sleep 4; Gone; if ($i -ge 3) { Start-Process explorer.exe "${l}:\"; Start-Sleep 5 }; $b1 = Folders; $t0 = Get-Date; try { [void][IO.File]::ReadAllBytes("${l}:\f7") } catch { }; $x = Alert 40
        Note "COUNT in use ${i}: $x, was $v, is $(Dirty $l), event 55 $(Events), folder before '$b1', after '$(Folders)'"; if ($i -in 1, 3) { Shot "INO-use$i" }; Close-Alert; $sh.Windows() | % { try { $_.Quit() } catch { } }; Unplug INO; Gone }
      sc.exe config Ext2Fsd start= auto | Out-Null; Attach FATBAD on; Start-Sleep 8; Gone; Attach GUI2 on; Start-Sleep 12; [void](Letter); Close-Alert; Set-Content $sm $l; Note 'restart'; Restart-Computer -Force; Start-Sleep 300; exit }
    # 1. the signal sent by hand. The first volume also turns the automatic signal off
    foreach ($d in 'VF4 on 10', 'VF2 on 10', 'VFIX off 5') { $n, $rm, $k = $d.Split(' '); Note "=== signal $n removable=$rm"; Attach $n $rm; for ($i = 0; $i -lt 40 -and ((Letter) -notmatch "'\w'"); $i++) { Start-Sleep -Milliseconds 500 }; $v = Letter; Note "at plug in: $(Alert 30), $v"; Shot "$n-plug"; Close-Alert
      $e = Mounts; $c = 0; foreach ($i in 1..$k) { Signal $(if ($i % 2) { 1000 } else { 0 }); $x = Alert 15; if ($x -ne 'nothing') { $c++ }; Note "signal ${i}: $x"; if ($i -eq 1) { Shot "$n-signal" }; Close-Alert }
      Note "COUNT signal $n removable=$rm : $c of $k, mounted again $((Mounts) - $e) times"
      if ($n -ne 'VFIX') { # open file and folder, then the repair from the window
        Start-Process explorer.exe "${l}:\"; Start-Sleep 5; $b1 = @($sh.Windows() | % LocationURL) -join ', '; $f = [IO.File]::Open("${l}:\open.txt", 'Create', 'ReadWrite', 'ReadWrite'); $b = [Text.Encoding]::ASCII.GetBytes('before '); $f.Write($b, 0, $b.Length); $f.Flush($true)
        Signal 1000; Note "with an open file and folder: $(Alert 15)"; Close-Alert; $b = [Text.Encoding]::ASCII.GetBytes('after'); $f.Write($b, 0, $b.Length); $f.Flush($true); $f.Close(); check "$n open file" ([IO.File]::ReadAllText("${l}:\open.txt")) 'before after'
        Note "folder before '$b1', after '$(@($sh.Windows() | % LocationURL) -join ', ')'"; $w = $l; [void](Letter); check "$n letter" $l $w; $sh.Windows() | % { try { $_.Quit() } catch { } }
        Start-Process powershell "-WindowStyle Hidden -ExecutionPolicy Bypass -File C:\t\who.ps1"; Signal 1000; $x = Alert 15; Note "before the repair: $x"
        if ($x -match 'notification') { [void][N.M]::SetCursorPos(822, 655); Start-Sleep -Milliseconds 300; [N.M]::mouse_event(2, 0, 0, 0, 0); [N.M]::mouse_event(4, 0, 0, 0, 0); Start-Sleep 3 }; Repair "$n-window"
        check "$n repaired" (Dirty $l) clean; Note "used: $((Get-Content C:\t\proc.txt -EA 0 | sort -Unique) -join ', ')"; Remove-Item C:\t\proc.txt -EA 0; foreach ($i in 1..3) { Signal 1000; Note "repaired, signal ${i}: $(Alert 8)"; Close-Alert } }
      Unplug $n; Gone }
    Attach GUIOK on; Start-Sleep 8; [void](Letter); foreach ($i in 1..3) { Signal 1000; Note "healthy, signal ${i}: $(Alert 8)"; Close-Alert }; Unplug GUIOK; Gone
    # 2. the driver sends the signal by itself when damage is found in use, and it is still known at the next plug
    function Folders { @($sh.Windows() | % LocationURL) -join ', ' }
    # several times with the same healthy looking disk (snapshot=on), the 3rd to 5th time with an open folder
    foreach ($i in 1..5) { Attach INO on on; Start-Sleep 10; $v = Letter; Gone; if ($i -ge 3) { Start-Process explorer.exe "${l}:\"; Start-Sleep 5 }; $b1 = Folders; $t0 = Get-Date; try { [void][IO.File]::ReadAllBytes("${l}:\f7") } catch { }; $x = Alert 40
      Note "COUNT in use ${i}: $x, was $v, is $(Dirty $l), event 55 $(Events), folder before '$b1', after '$(Folders)'"; if ($i -in 1, 3) { Shot "INO-use$i" }; Close-Alert; $sh.Windows() | % { try { $_.Quit() } catch { } }; Unplug INO; Gone }
    # is the folder closed by the removal ? the arrival alone
    Attach GUIBAD on on; Start-Sleep 12; $v = Letter; Gone; foreach ($i in 1..4) { Start-Process explorer.exe "${l}:\"; Start-Sleep 5; $b1 = Folders; Send 0x92404; $x = Alert 20; Note "COUNT arrival alone ${i}: $x, $v, folder before '$b1', after '$(Folders)'"; Close-Alert; $sh.Windows() | % { try { $_.Quit() } catch { } } }; Unplug GUIBAD; Gone
    Note '=== in use'; Attach INO on; Start-Sleep 10; Note "INO at first: $(Alert 10), $(Letter)"; try { [void][IO.File]::ReadAllBytes("${l}:\f7") } catch { }; Note "after reading the damaged file: $(Alert 30), $(Dirty $l)"; Shot INO-auto; Close-Alert; Unplug INO; Gone; foreach ($i in 1..3) { Attach INO on; $x = Alert 30; Note "INO plugged again ${i}: $x, $(Letter)"; Close-Alert; Unplug INO; Gone }
    # 3. restart with a damaged disk
    sc.exe config Ext2Fsd start= auto | Out-Null; Attach GUI2 on; Start-Sleep 12; [void](Letter); Close-Alert; Set-Content $sm $l; Note 'restart'; Restart-Computer -Force; Start-Sleep 300 }
  # 1. from the notification to a repaired volume
  foreach ($d in 'VF4 on', 'VFBOTH2 off') { $n, $rm = $d.Split(' '); Note "=== repair $n removable=$rm"; Attach $n $rm; $x = Wait-Toast 60; Note "after $(Age) s '$x', $(Letter), event 55 $(Events)"; Shot "$n-toast"
    if ($x) { Start-Process powershell "-WindowStyle Hidden -ExecutionPolicy Bypass -File C:\t\who.ps1"
      [void][N.M]::SetCursorPos(822, 655); Start-Sleep -Milliseconds 300; [N.M]::mouse_event(2, 0, 0, 0, 0); [N.M]::mouse_event(4, 0, 0, 0, 0); Watch "$n pressed" 10; Shot "$n-pressed"; Repair "$n-pressed" }
    $f = (Get-ChildItem "${l}:\" -Recurse -File -EA 0).Count; check "$n after the repair" (Dirty $l) clean; Note "$f files, used: $((Get-Content C:\t\proc.txt -EA 0 | sort -Unique) -join ', ')"; Remove-Item C:\t\proc.txt -EA 0; Unplug $n; Gone }
  # 2. damage found while the volume is used, then at the next plug
  Note '=== in use'; Attach INO on; $x = Wait-Toast 20; Note "INO at first '$x', $(Letter)"; Gone; $t0 = Get-Date; try { [void][IO.File]::ReadAllBytes("${l}:\f7") } catch { Note "f7: $($_.Exception.InnerException.Message)" }
  $x = Wait-Toast 90; Note "in use after $(Age) s '$x', windows '$(Others)', $(Dirty $l), event 55 $(Events)"; Shot INO-use; Unplug INO; Gone; Count INO on 1 next
  # 3. how often
  [void][N.T]::Duration(5)
  foreach ($d in 'GUIBAD on', 'GUI2 on', 'GUIBAD off', 'GUI2 off') { $n, $rm = $d.Split(' '); Count $n $rm 10 new }; Count FATBAD on 3 new
  $label.GUIOK = $label.GUILIVE = '.'; Count GUIOK on 2 new; Count GUILIVE on 2 new
  # 4. AutoPlay set to open the folder, then switched off
  $h = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\AutoplayHandlers'
  foreach ($k in 'UserChosenExecuteHandlers', 'EventHandlersDefaultSelection') { $x = "$h\$k\StorageOnArrival"; New-Item $x -Force | Out-Null; Set-Item $x MSOpenFolder }
  foreach ($n in 'GUIBAD', 'GUI2', 'FATBAD') { Count $n on 4 folder }
  New-ItemProperty $h DisableAutoplay -Value 1 -PropertyType DWord -Force | Out-Null; foreach ($n in 'GUIBAD', 'GUI2', 'FATBAD') { Count $n on 4 off } }
Note "failed: $bad"; Note ' FIN'
