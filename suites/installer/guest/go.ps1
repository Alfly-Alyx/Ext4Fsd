. C:\t\note.ps1
trap { Note "ERROR $_ line $($_.InvocationInfo.ScriptLineNumber)"; continue }
. C:\t\driver.ps1; $sys = 'C:\Windows\System32'; Import-Certificate -FilePath C:\t\test.cer -CertStoreLocation Cert:\LocalMachine\Root | Out-Null
. C:\t\dialogs.ps1
function Key($k) { Note "KEY $k"; Start-Sleep 6 }; function Shot($n) { Note "SHOT $n"; Start-Sleep 6 }
function Setup($f = 'Ext2Fsd-setup.exe') { $p = Start-Process C:\t\$f $(if ($foreign) { '/S /D=C:\Other folder\Ext2' } else { '/S' }) -PassThru; foreach ($i in 1..100) { if ($p.WaitForExit(3000)) { break }; if ($i -in 40, 80) { Shot "setup$i" }; Answer }; if (!$p.HasExited) { 'timeout' } else { $p.ExitCode } }
function Chkr { ('Registry64', 'Registry32' | % { $k = [Microsoft.Win32.RegistryKey]::OpenBaseKey('LocalMachine', $_).OpenSubKey('Software\VolFormat\Checkers\ext2/ext3/ext4'); if ($k) { $k.GetValue('Library') } }) -join ' ' }
function Vf { Test-Path 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\VolFormat' }
function Reg { ('ext2', 'ext3', 'ext4' | ? { (Get-ItemProperty "HKLM:\SOFTWARE\WOW6432Node\VolFormat\FileSystems\$_" -EA 0).Library -eq "$sys\u$_.dll" }) -join ' ' }
# reinstall.txt : installs again after the restart that follows the uninstallation, step by step
function Next($n) { Set-Content C:\t\step.txt $n; Note "restart, then step $n"; Restart-Computer -Force; Start-Sleep 600 }
$step = [int](Get-Content C:\t\step.txt -EA 0)
if ($step -eq 2) { check 'driver removed by the restart' (Get-Service Ext2Fsd -EA 0).Status ''; check 'exit code after the restart' (Setup) 0; check 'driver installed again' (Get-Service Ext2Fsd).Status Running; Get-Process Ext2Mgr -EA 0 | Stop-Process; Next 3 }
if ($step -eq 3) { Start-Sleep 20; check 'driver after the last restart' (Get-Service Ext2Fsd -EA 0).Status Running; check 'driver file' (Test-Path $sys\drivers\Ext2Fsd.sys) True; check 'uext4.dll after the last restart' (Test-Path $sys\uext4.dll) True; check 'service Ext2Srv' ([bool](Get-Service Ext2Srv -EA 0)) True; Note ' FIN'; exit }
# update.txt : a version over another one, that is installed and running
$h = { param($f) (Get-FileHash $f -EA 0).Hash }
if ($step -eq 4) { Start-Sleep 20; foreach ($s in 'Ext2Fsd', 'Ext2Srv') { check "$s after the restart" (Get-Service $s -EA 0).Status Running }; check 'Ext2Srv.exe after the restart' (& $h 'C:\Program Files\Ext2Fsd\Ext2Srv.exe') (& $h C:\t\Ext2Srv.exe); check 'Ext2Fsd.sys after the restart' (& $h $sys\drivers\Ext2Fsd.sys) (& $h C:\t\Ext2Fsd.sys); Note ' FIN'; exit }
$foreign = Test-Path C:\t\foreign.txt; $vol = Test-Path C:\t\volformat.txt
if ($foreign) { Set-Content $sys\uraw.dll 'another program' }
if ($vol) { $hosts = "$sys\drivers\etc\hosts"; $old = Get-Content $hosts -Raw; Add-Content $hosts "`r`n127.0.0.1 github.com"; ipconfig /flushdns | Out-Null
  check 'offline: exit code' (Setup) 0; check 'offline: VolFormat' (Vf) False; check 'offline: registered' (Reg) ''; check 'offline: driver' (Get-Service Ext2Fsd).Status Running
  Set-Content $hosts $old; ipconfig /flushdns | Out-Null; Note "network: $((Test-NetConnection github.com -Port 443 -WarningAction SilentlyContinue).TcpTestSucceeded)"
  Get-Process Ext2Mgr, Ext2Srv -EA 0 | Stop-Process -Force }
function Apps { (Get-ItemProperty HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\*, HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\* -EA 0 | ? { "$($_.DisplayName) $($_.UninstallString)" -match 'Ext2|ExtFS' } | % DisplayName) -join ' | ' }
if (Test-Path C:\t\upgrade.txt) { check 'old version: exit code' (Setup 'old-setup.exe') 0; Note "programs: $(Apps)"; Get-Process Ext2Mgr -EA 0 | Stop-Process }
if (Test-Path C:\t\update.txt) { check 'old version: exit code' (Setup 'old-setup.exe') 0; Note "programs: $(Apps)"; Get-Process Ext2Mgr -EA 0 | Stop-Process; Start-Sleep 5; Note "before: Ext2Srv $((Get-Service Ext2Srv -EA 0).Status), Ext2Fsd $((Get-Service Ext2Fsd -EA 0).Status)"
  $srv = 0; check 'update: exit code' (Setup) 0; check 'update: windows of Ext2Srv' $srv 0; Start-Sleep 5; foreach ($s in 'Ext2Fsd', 'Ext2Srv') { check "update: $s" (Get-Service $s -EA 0).Status Running }
  check 'update: Ext2Srv.exe replaced' (& $h 'C:\Program Files\Ext2Fsd\Ext2Srv.exe') (& $h C:\t\Ext2Srv.exe); check 'one entry in the list of programs' @((Apps) -split ' \| ').Count 1; Note "programs: $(Apps)"; Get-Process Ext2Mgr -EA 0 | Stop-Process; Next 4 }
# page.txt : without /S, the only page with choices: its links, then an installation without VolFormat
if (Test-Path C:\t\page.txt) { Note "network: $((Test-NetConnection github.com -Port 443 -WarningAction SilentlyContinue).TcpTestSucceeded)"; $p = Start-Process C:\t\Ext2Fsd-setup.exe -PassThru; Start-Sleep 12; Shot components
  function Click($t) { $c = [Dlg]::Child($p.Id, $t); check "control '$t'" ($c -ne 0) True; [void][Dlg]::PostMessageW($c, 0xF5, 0, 0) }
  foreach ($l in @('Driver documentation (GitHub)', 'extfs-windows'), @('VolFormat documentation (GitHub)', 'VolFormat')) { Click $l[0]; Start-Sleep 20; $u = Get-CimInstance Win32_Process | % CommandLine | ? { $_ -match "https://github.com/\S*$($l[1])\S*" } | % { $Matches[0] } | select -First 1; Note "opened: $u"; check "browser for $($l[1])" ([bool]$u) True; Shot "link-$($l[1])"; Get-Process msedge -EA 0 | Stop-Process -Force; Start-Sleep 3 }
  Click 'VolFormat (formatting utility)'; Start-Sleep 2; Shot unchecked; Click 'Install'; foreach ($i in 1..60) { if ($p.WaitForExit(3000)) { break }; if ($i -eq 20) { Shot installing }; Answer; $c = [Dlg]::Child($p.Id, 'Close'); if ($c -ne 0) { [void][Dlg]::PostMessageW($c, 0xF5, 0, 0) } }; Shot installed
  check 'page: installer ended' $p.HasExited True; check 'page: driver' (Get-Service Ext2Fsd -EA 0).Status Running; check 'page: VolFormat not installed' (Vf) False; check 'page: windows of Ext2Srv' $srv 0; Note "failed: $bad"; Note ' FIN'; exit }
check 'exit code' (Setup) 0; if (Test-Path C:\t\reinstall.txt) { check 'windows of Ext2Srv' $srv 0 }; Note "programs: $(Apps)"; check 'one entry in the list of programs' @((Apps) -split ' \| ').Count 1; check 'driver' (Get-Service Ext2Fsd).Status Running; if (!$foreign) { check 'license of e2fsck' (Test-Path 'C:\Program Files\Ext2Fsd\Documents\e2fsck-licenses.txt') True }; check 'uext4.dll' (Test-Path $sys\uext4.dll) True
$menu = (Get-ItemProperty HKLM:\SOFTWARE\Classes\Drive\shell\Ext2Fsd.Check -EA 0).'(default)'; $name = (Get-ItemProperty HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\Ext2Fsd -EA 0).DisplayName
Note "language $((Get-UICulture).Name), right-click entry '$menu', program name '$name', start menu: $((Get-ChildItem "$env:ProgramData\Microsoft\Windows\Start Menu\Programs\Ext2Fsd" -Recurse -EA 0 | % BaseName) -join ', ')"
check 'chkdsk registration' (Chkr) $(if (Test-Path "$env:windir\SysWOW64\uext4.dll") { "$env:windir\System32\uext4.dll $env:windir\System32\uext4.dll" } else { "$env:windir\System32\uext4.dll" })  # the 64-bit installer only writes the 64-bit view
if ($vol) { check 'VolFormat installed' (Vf) True; check 'registered' (Reg) 'ext2 ext3 ext4'; Note "right-click: $((Get-ChildItem HKLM:\SOFTWARE\Classes\Drive\shell | % PSChildName) -join ' ')" }
if ($foreign) { check 'foreign uraw.dll kept' "$(Get-Content $sys\uraw.dll)" 'another program' }
$dir = Split-Path (Get-ChildItem 'C:\Program Files*', 'C:\Other folder' -Recurse -Filter Ext2Mgr.exe -EA 0 | select -First 1).FullName; Get-Process Ext2Mgr -EA 0 | Stop-Process; Note "installed in $dir"
Add-Type -AssemblyName System.Drawing; foreach ($f in 'C:\t\Ext2Fsd-setup.exe', "$dir\Uninstall.exe") { $m = New-Object IO.MemoryStream; [Drawing.Icon]::ExtractAssociatedIcon($f).ToBitmap().Save($m, [Drawing.Imaging.ImageFormat]::Png); Note "ICON $(Split-Path $f -Leaf) $([Convert]::ToBase64String($m.ToArray()))" }
$l = Get-ChildItem "$env:ProgramData\Microsoft\Windows\Start Menu\Programs\Ext2Fsd\*nstall*.lnk" | select -First 1; if ($l) { $c = (New-Object -ComObject WScript.Shell).CreateShortcut($l.FullName); Note "shortcut $($l.Name): $($c.TargetPath), icon $($c.IconLocation)" }
; if ($vol) { Set-Content "$dir\mine.txt" 'mine' }
Start-Process "$dir\Uninstall.exe"; Start-Sleep 6; Shot question; Key ret; foreach ($i in 1..30) { Start-Sleep 3; Answer; if (!(Test-Path "$dir\Uninstall.exe")) { break } }; Start-Sleep 6; Answer; Shot uninstalled; foreach ($w in [Dlg]::All()) { Note "still open: $($w[3])" }
check 'chkdsk registration removed' (Chkr) ''; check 'license of e2fsck removed' (Test-Path "$dir\Documents\e2fsck-licenses.txt") False; check 'uext4.dll removed' (Test-Path $sys\uext4.dll) False
if ($vol) { check 'entries removed' (Reg) ''; check 'VolFormat kept' (Vf) True }
if ($foreign) { check 'foreign uraw.dll kept after uninstall' "$(Get-Content $sys\uraw.dll)" 'another program' }
check 'left after uninstall' "$(Test-Path $dir) $((Get-ChildItem $dir -Recurse -EA 0 | % Name) -join ' ')".Trim() $(if ($vol) { 'True mine.txt' } else { 'False' })
Note "left in $dir : $((Get-ChildItem $dir -Recurse -EA 0 | % Name) -join ', ')"
if (Test-Path C:\t\reinstall.txt) { check 'windows of Ext2Srv, uninstallation too' $srv 0; check 'refused before the restart' (Setup) 350; check 'nothing installed' (Test-Path $sys\uext4.dll) False; Next 2 }
Note "failed: $bad"; Note ' FIN'
