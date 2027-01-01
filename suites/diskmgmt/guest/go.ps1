. C:\t\note.ps1
trap { Note "ERROR $_ line $($_.InvocationInfo.ScriptLineNumber)"; continue }
. C:\t\driver.ps1; . C:\t\vol.ps1; . C:\t\dialogs.ps1; . C:\t\place.ps1
Import-Certificate -FilePath C:\t\test.cer -CertStoreLocation Cert:\LocalMachine\Root | Out-Null; Place-Programs; Start-Sleep 5; Note "driver $((Get-Service Ext2Fsd).Status), service $((Get-Service Ext2Srv).Status), build $([Environment]::OSVersion.Version)"
$pn = 1; $since = Get-Date
function Psize { [math]::Round((Get-Partition -DiskNumber $k.Number -PartitionNumber $pn).Size/$MB) }
function Fs { [math]::Round([IO.DriveInfo]::new('X').TotalSize/$MB) }
# the source has no entry in the registry, and Get-WinEvent refuses to look for its name
function Events { @(Get-EventLog Application -After $since -EA 0 | ? { $_.Source -eq 'Ext2Srv' } | sort TimeGenerated) | % { Note "   event: $($_.ReplacementStrings -join ' ' -replace '\s+', ' ')" }; $script:since = Get-Date }
# diskpart with the volume or the partition selected
function Dp($w, [string[]]$c, $sel = 'select volume X') { $t = Get-Date; @("select disk $($k.Number)") + $sel + $c | Set-Content C:\t\dp.txt; $p = Start-Process diskpart '/s C:\t\dp.txt' -PassThru -WindowStyle Hidden -RedirectStandardOutput C:\t\o.txt; $null = $p.Handle
  if (!$p.WaitForExit(600000)) { Note "TIMEOUT diskpart $w"; Note 'SHOT timeout'; $p.Kill() }; $script:out = (@(Get-Content C:\t\o.txt | ? { $_.Trim() } | select -Skip 5) -join ' | ') -replace '\s+', ' '
  Note "DISKPART $w : exit $($p.ExitCode), $([int]((Get-Date) - $t).TotalSeconds) s : $out"; Start-Sleep 3; Note "   partition $(Psize) MB, $(if (Test-Path X:\) { Sz } else { 'no X' })"; Events }
# the service that finds the smallest size. It once refused everything after the first request, see the state before and after it is started again
function Svc { ((& sc.exe queryex defragsvc) -match 'STATE|PID|EXIT_CODE' | % { $_.Trim() -replace '\s+', ' ' }) -join ', ' }
function Shr($w, $c) { Dp $w $c; if ($script:out -match 'disabled' -or !$script:out) { Note "   FAIL defragsvc refuses: $(Svc)"; $script:bad++; $i = (Get-CimInstance Win32_Service -Filter "Name='defragsvc'").ProcessId; if ($i) { Stop-Process -Id $i -Force -EA 0; Start-Sleep 3 }; Note "   now $(Svc)"; Dp "$w again" $c } else { Note "   defragsvc $(Svc)" } }
function Filled($d) { check "$d filesystem fills the partition" ((Psize) - (Fs) -lt 20) True; check "$d files after" (Files) 'all good' }
# NTFS, to compare: does Windows itself refuse the second request?
@('create vdisk file=C:\t\n.vhd maximum=300', 'attach vdisk', 'create partition primary', 'format fs=ntfs quick', 'assign letter=N') | Set-Content C:\t\v.txt; & diskpart /s C:\t\v.txt | Out-Null
foreach ($i in 1..2) { $o = ("select volume N`nshrink querymax" | & diskpart) -match 'maximum|error|disabled' -join ' | '; Note "NTFS querymax $i : $o, defragsvc $(Svc)"; Start-Sleep 20 }; 'select vdisk file=C:\t\n.vhd', 'detach vdisk' | & diskpart | Out-Null; Note "NTFS removed, defragsvc $(Svc)"
On G4; check 'name for other programs' ([IO.DriveInfo]::new('X').DriveFormat) EXT4; Dp 'G4 detail' 'detail volume'; Off
foreach ($d in 'G2', 'G3', 'G4') { On $d; check "$d files before" (Files) 'all good'; Dp "$d extend" extend; check "$d is bigger" ((Psize) -gt 395) True; Filled $d; Off }
foreach ($d in 'S2', 'S3', 'S4') { On $d; check "$d files before" (Files) 'all good'; Shr "$d querymax" 'shrink querymax'
  if ($d -eq 'S4') { $f = [IO.File]::Open('X:\D1\f1', 'Open', 'Read'); Shr 'S4 with an open file' 'shrink desired=100 minimum=100'; $f.Dispose(); check 'S4 partition the same' (Psize) 300; check 'S4 files' (Files) 'all good'
    Shr 'S4 more than possible' 'shrink desired=290 minimum=280'; check 'S4 partition the same' (Psize) 300; check 'S4 files' (Files) 'all good' }
  Shr "$d shrink" 'shrink desired=150 minimum=100'; check "$d is smaller" ((Psize) -le 200) True; check "$d filesystem fits" ((Fs) -le (Psize)) True; check "$d files after" (Files) 'all good'; [IO.File]::WriteAllText('X:\w.txt', 'written after the resize'); Off }
On MR; Dp 'MR extend' 'extend size=200'; check 'MR partition' (Psize) 500; Filled MR; Shr 'MR shrink' 'shrink desired=300 minimum=200'; check 'MR is smaller' ((Psize) -le 300) True; check 'MR files' (Files) 'all good'; Off
On OP; $f = [IO.File]::Open('X:\d\f1', 'Open', 'Read'); Dp 'OP extend with an open file' 'extend size=100'; $f.Dispose(); check 'OP files' (Files) 'all good'; Note "OP partition $(Psize), filesystem $(Fs)"
$p = Start-Process "$placeDir\Ext2Mgr.exe" "/resize X: $(Psize)" -PassThru; $null = $p.Handle; if (!$p.WaitForExit(300000)) { Note 'TIMEOUT OP Ext2Mgr'; $p.Kill() }; Start-Sleep 2; Note "OP Ext2Mgr exit $($p.ExitCode)"; Filled OP; Off
On NL; mountvol X: /D; Dp 'NL extend without a letter' 'extend size=100' 'select partition 1'; Off; On NL; check 'NL partition' (Psize) 400; Filled NL
# a folder stays open, as in a window of the Explorer, and would be deleted when it's closed: not any more with the metadata from before the new size
Add-Type -Name H -Namespace W -MemberDefinition '[DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)] public static extern Microsoft.Win32.SafeHandles.SafeFileHandle CreateFileW(string n, uint a, uint s, IntPtr p, uint d, uint f, IntPtr t);'
[void][IO.Directory]::CreateDirectory('X:\open'); $h = [W.H]::CreateFileW('X:\open', 0x10001, 7, [IntPtr]::Zero, 3, 0x06000000, [IntPtr]::Zero); Note "NL open folder, valid $(!$h.IsInvalid)"; Dp 'NL extend with an open folder' 'extend size=100'; $h.Dispose(); Start-Sleep 2
check 'NL partition with an open folder' (Psize) 500; Filled NL; check 'NL the folder is still there' ([IO.Directory]::Exists('X:\open')) True; Off
On OS; Run net.exe 'stop Ext2Srv'; Restart-Service vds -EA 0; Dp 'OS the service is stopped, extend' 'extend size=100'; Dp 'OS the service is stopped, shrink' 'shrink desired=100 minimum=50'; check 'OS partition the same' (Psize) 300; check 'OS files' (Files) 'all good'; Run net.exe 'start Ext2Srv'; Start-Sleep 5
# right after vds has used the volume, Windows optimizes it
Shr 'OS querymax' 'shrink querymax'; foreach ($a in 'X: /D', 'X: /O', 'X: /L', '-c -h -o') { $p = Start-Process C:\Windows\System32\cmd.exe "/c defrag.exe $a > C:\t\d.txt 2>&1" -PassThru -WindowStyle Hidden; $null = $p.Handle; if (!$p.WaitForExit(300000)) { Note "TIMEOUT defrag $a"; $p.Kill() }; Note "defrag $a : exit $($p.ExitCode) $((Get-Content C:\t\d.txt | ? { $_.Trim() } | select -Last 3 | % { $_.Trim() }) -join ' | ')" }; check 'OS files after the optimization' (Files) 'all good'; Off
On LX; Dp 'LX extend, type Linux' 'extend size=100' 'select partition 1'; check 'LX files' (Files) 'all good'; Note "LX partition $(Psize)"; Off
Note '######## the window'
(New-Object -ComObject Shell.Application).MinimizeAll(); Get-Process ServerManager -EA 0 | Stop-Process -Force
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes, System.Windows.Forms; $A = [Windows.Automation.AutomationElement]; $T = [Windows.Automation.TreeScope]; $C = [Windows.Automation.ControlType]
Add-Type -Name M -Namespace W -MemberDefinition '[DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h); [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y); [DllImport("user32.dll")] public static extern void mouse_event(uint f, int x, int y, uint d, IntPtr i);'
function Find($type, $re, $sec = 5) { $end = (Get-Date).AddSeconds($sec); do { foreach ($e in $A::RootElement.FindAll($T::Descendants, (New-Object Windows.Automation.PropertyCondition $A::ControlTypeProperty, $type))) { if ($e.Current.Name -match $re -and $e.Current.IsEnabled) { return $e } }; Start-Sleep 1 } while ((Get-Date) -lt $end) }
function Click($type, $re, $sec = 5) { $e = Find $type $re $sec; if (!$e) { Note "FAIL no '$re'"; $script:bad++; Note 'SHOT missing'; Start-Sleep 5; return }; Note "click '$($e.Current.Name)'"; try { $e.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke() } catch { $e.SetFocus(); [Windows.Forms.SendKeys]::SendWait('{ENTER}') }; Start-Sleep 3 }
function Shot($n) { foreach ($w in [Dlg]::All()) { Note "   window $($w[3])" }; Note "SHOT $n"; Start-Sleep 6 }
function Open-Menu { $script:p = Start-Process mmc.exe C:\Windows\System32\diskmgmt.msc -PassThru -WindowStyle Maximized; Start-Sleep 25; $p.Refresh(); [void][W.M]::SetForegroundWindow($p.MainWindowHandle); Start-Sleep 2; Note 'SHOT window'; Start-Sleep 4
  # a click on the name of the volume in the list, then its menu
  $e = Find $C::ListItem '^\(X:\)' 20; if (!$e) { $e = Find $C::DataItem '^\(X:\)' 5 }; if (!$e) { Note 'FAIL X is not in the list'; $script:bad++; return }
  $b = $e.Current.BoundingRectangle; [void][W.M]::SetCursorPos([int]$b.Left + 30, [int]($b.Top + $b.Height / 2)); foreach ($m in 2, 4, 8, 16) { Start-Sleep -Milliseconds 300; [W.M]::mouse_event($m, 0, 0, 0, [IntPtr]::Zero) }; Start-Sleep 4; Note 'SHOT menu'; Start-Sleep 5 }
function Settle($old) { foreach ($i in 1..60) { Start-Sleep 3; if ((Psize) -ne $old) { break } }; Start-Sleep 10; Events }
On GX; Open-Menu; Click $C::MenuItem '^Extend Volume'; Shot extend1; Click $C::Button '^Next'; Shot extend2; Click $C::Button '^Next'; Shot extend3; Click $C::Button '^Finish'; Settle 300; Shot extend4; Stop-Process -Id $p.Id -Force; Note "GX partition $(Psize), $(Sz)"; check 'GX is bigger' ((Psize) -gt 690) True; Filled GX; Off
On SX; Open-Menu; Click $C::MenuItem '^Shrink Volume'; $b = Find $C::Button '^Shrink$' 120; Shot shrink1
$e = Find $C::Edit 'amount of space to shrink' 3; if ($e) { try { $e.GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern).SetValue('100') } catch { Note "the amount: $_" } }; Click $C::Button '^Shrink$'; Shot shrink2; Settle 300; Shot shrink3; Stop-Process -Id $p.Id -Force; Note "SX partition $(Psize), $(Sz)"; check 'SX is smaller' ((Psize) -lt 300) True; check 'SX filesystem fits' ((Fs) -le (Psize)) True; check 'SX files after' (Files) 'all good'; Off
Remove-Programs; Note "failed: $bad"; Note ' FIN'
