. C:\t\note.ps1; . C:\t\driver.ps1; . C:\t\dialogs.ps1
trap { Note "ERROR $_ line $($_.InvocationInfo.ScriptLineNumber)"; continue }
$sys = 'C:\Windows\System32'; Get-Process ServerManager -EA 0 | Stop-Process -Force
if (Test-Path C:\t\uext.dll) { foreach ($n in 'uext2', 'uext3', 'uext4', 'uraw') { Copy-Item C:\t\uext.dll "$sys\$n.dll" }; Copy-Item C:\t\e2fsck.exe $sys }
Start-Ext2Fsd
function Shot($n) { Note "SHOT $n"; Start-Sleep 9 }
function Mon($c) { Note "MON $c"; Start-Sleep 3 }
function Dirty($l) { $o = (fsutil dirty query "${l}:") -join ' '; if ($o -match 'is NOT Dirty') { 'clean' } elseif ($o -match 'is Dirty') { 'DIRTY' } else { $o } }
function Go($exe, $a) { $o = & $sys\cmd.exe /c "`"$sys\$exe`" $a < C:\t\yes.txt 2>&1"; $script:rc = $LASTEXITCODE; $o | ? { $_ } | Select-Object -Last 6 | % { Note "   | $_" } }
"`r`nY`r`n" | Set-Content C:\t\yes.txt
if ((Get-Content C:\t\mode.txt).Trim() -ne 'gui') {
  foreach ($e in 'CLEAN2 clean', 'CLEAN3 clean', 'CLEAN4 clean', 'LIVE4 clean', 'LIVE3 clean', 'LIVE2 DIRTY', 'LIVENOJ DIRTY', 'LIVEERR DIRTY', 'ERR DIRTY', 'SBSUM DIRTY', 'JNL DIRTY') {
    $n, $x = $e.Split(' '); On $n; Note "$n file system $([IO.DriveInfo]::new('X').DriveFormat), $((Get-ChildItem X:\ -Recurse -File -EA 0).Count) files"; check "$n state" (Dirty X) $x; Off }
  On LIVE4; check 'LIVE4 file' ([IO.File]::ReadAllText('X:\hello.txt').Trim()) 'bonjour ext'; check 'LIVE4 second mount' (Dirty X) clean; Off
  On SET4; check 'SET4 before' (Dirty X) clean; Note "fsutil: $((fsutil dirty set X:) -join ' ')"; check 'SET4 marked' (Dirty X) DIRTY; Off
  On SET4; check 'SET4 marked, mounted again' (Dirty X) DIRTY
  if (Test-Path C:\t\uext.dll) { Go chkdsk.exe 'X: /f'; Note "chkdsk $rc"; check 'SET4 after chkdsk' (Dirty X) clean; Off
    On ERR; Go chkdsk.exe 'X: /f'; Note "chkdsk $rc"; check 'ERR after chkdsk' (Dirty X) clean }
  Off
  On GD; Note "GD file system $([IO.DriveInfo]::new('X').DriveFormat)"; Note "GD state $(Dirty X)"; try { Get-ChildItem X:\ -EA Stop | Out-Null; Note 'GD readable' } catch { Note "GD: $_" }; Off
  Note "failed: $bad"; Note ' FIN'; exit }

Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes
$ae = [Windows.Automation.AutomationElement]; $all = [Windows.Automation.Condition]::TrueCondition
# the texts of all windows except the console of this script, new ones only
$old = @{}
function Texts($e, $d) { if ($d -gt 9) { return }; foreach ($c in $e.FindAll('Children', $all)) { $k = $c.Current; if ($k.Name) { "$($k.ControlType.ProgrammaticName -replace 'ControlType.', ''):$($k.Name)" }; Texts $c ($d + 1) } }
function Windows($t) { foreach ($w in $ae::RootElement.FindAll('Children', $all)) { $k = $w.Current; if ($k.ClassName -in 'ConsoleWindowClass', 'Shell_TrayWnd', 'Progman', 'CASCADIA_HOSTING_WINDOW_CLASS') { continue }
    $p = (Get-Process -Id $k.ProcessId -EA 0).ProcessName; $x = "[$p $($k.ClassName)] $($k.Name) : $(((Texts $w 0) | select -First 25) -join ' | ')"; if (!$old[$x]) { $old[$x] = 1; Note "WINDOW $t $x" } } }
function Find-Text($re) { foreach ($w in $ae::RootElement.FindAll('Children', $all)) { if ($w.Current.ClassName -eq 'ConsoleWindowClass') { continue }; foreach ($c in $w.FindAll('Descendants', $all)) { if ($c.Current.Name -match $re) { return $c } } } }
function Press($re) { $c = Find-Text $re; while ($c) { $q = $null; if ($c.TryGetCurrentPattern([Windows.Automation.InvokePattern]::Pattern, [ref]$q)) { Note "press $($c.Current.Name)"; $q.Invoke(); return $true }; $c = [Windows.Automation.TreeWalker]::ControlViewWalker.GetParent($c); if ($c -eq $ae::RootElement) { break } }; Note "nothing to press for $re"; $false }
function Plug($n) { Note "=== plug $n"; $script:v0 = @(Get-Volume | ? DriveLetter | % DriveLetter); Mon "drive_add 0 if=none,id=$n,format=raw,file=/mnt/usb/$n.raw"; Mon "device_add usb-storage,bus=xhci.0,drive=$n,id=u$n,removable=on"
  for ($i = 0; $i -lt 10; $i++) { Start-Sleep 1; Windows $n }; $script:l = Get-Volume | ? { $_.DriveLetter -and $_.DriveLetter -notin $v0 } | % DriveLetter | select -First 1
  Note "$n letter '$l'"; if ($l) { Note "$n file system $([IO.DriveInfo]::new("$l").DriveFormat), state $(Dirty $l)" } }
function Unplug($n) { if ($l) { Write-VolumeCache $l -EA 0 }; Start-Sleep 3; Mon "device_del u$n"; Start-Sleep 4 }
(Get-Process -Id $PID) | Out-Null; Add-Type -Name W -Namespace N -MemberDefinition '[DllImport("kernel32")] public static extern System.IntPtr GetConsoleWindow(); [DllImport("user32")] public static extern bool ShowWindow(System.IntPtr h, int n);'; [void][N.W]::ShowWindow([N.W]::GetConsoleWindow(), 6)
Windows start
foreach ($n in 'FATOK', 'FATBAD', 'GUIOK', 'GUILIVE', 'GUIBAD', 'GUI2', 'GD') { Plug $n; Shot $n; Windows $n
  if ($n -in 'FATBAD', 'GUIBAD', 'GUI2') { if (Press 'problem with this drive|scan the drive|scan and fix|errors on') { for ($i = 0; $i -lt 6; $i++) { Start-Sleep 1; Windows "$n pressed" }; Shot "$n-pressed"
      if (Press '^(Repair drive|Scan drive|Scan and repair drive|Scan and fix.*|Repair.*)$') { for ($i = 0; $i -lt 20; $i++) { Start-Sleep 1; Windows "$n repair" }; Shot "$n-repair"; Note "$n state $(Dirty $l)"; [void](Press '^(Close|Show details)$') } } }
  Unplug $n }
# the same tool from the properties of the drive
Plug GUIPROP; (New-Object -ComObject Shell.Application).NameSpace(17).ParseName("${l}:\").InvokeVerb('properties'); Start-Sleep 4; Windows props
$tab = Find-Text '^Tools$'; if ($tab) { $q = $null; if ($tab.TryGetCurrentPattern([Windows.Automation.SelectionItemPattern]::Pattern, [ref]$q)) { $q.Select() } }; Start-Sleep 2; Shot props
if (Press '^Check$') { for ($i = 0; $i -lt 6; $i++) { Start-Sleep 1; Windows check }; Shot check; if (Press '^(Repair drive|Scan drive|Scan and repair drive|Start)$') { for ($i = 0; $i -lt 20; $i++) { Start-Sleep 1; Windows checked }; Shot checked } }
Note "GUIPROP state $(Dirty $l)"; Unplug GUIPROP
Note "failed: $bad"; Note ' FIN'
