. C:\t\note.ps1; . C:\t\dialogs.ps1
trap { Note "ERROR $_ line $($_.InvocationInfo.ScriptLineNumber)"; continue }
$bad = 0; function check($w, $g, $e) { if ("$g" -eq "$e") { Note "OK   $w = $g" } else { Note "FAIL $w = $g, expected $e"; $script:bad++ } }
function Shot($n) { Note "SHOT $n"; Start-Sleep 9 }
function Key($k) { Note "KEY $k"; Start-Sleep 6 }
$sys = 'C:\Windows\System32'
Get-Process ServerManager -EA 0 | Stop-Process -Force
Import-Certificate -FilePath C:\t\test.cer -CertStoreLocation Cert:\LocalMachine\Root | Out-Null
Note "test signing: $((bcdedit | Select-String testsigning) -replace '\s+', ' ')"
"--- installation" | % { Note $_ }
$p = Start-Process C:\t\Ext2Fsd-setup.exe /S -PassThru; if (!$p.WaitForExit(40000)) { Shot setup; Answer }; foreach ($i in 1..40) { if ($p.WaitForExit(3000)) { break }; Answer }; if (!$p.HasExited) { Note 'setup still running'; Shot setup }
check 'setup exit code' $p.ExitCode 0
foreach ($f in 'uext2.dll', 'uext3.dll', 'uext4.dll', 'uraw.dll') { check "installed $f" ((Get-FileHash $sys\$f -EA 0).Hash -eq (Get-FileHash C:\t\uext.dll).Hash) $true }
check 'installed e2fsck.exe' ((Get-FileHash $sys\e2fsck.exe -EA 0).Hash -eq (Get-FileHash C:\t\e2fsck.exe).Hash) $true
check 'installed driver' ((Get-FileHash $sys\drivers\Ext2Fsd.sys -EA 0).Hash -eq (Get-FileHash C:\t\Ext2Fsd.sys).Hash) $true
check 'driver running' (Get-Service Ext2Fsd).Status Running
$inst = (Get-ItemProperty HKLM:\Software\Classes\Drive\shell\Ext2Fsd.Check\command -EA 0).'(default)'; Note "right-click command: $inst"
function Go($exe, $a) { $o = & $sys\cmd.exe /c "`"$sys\$exe`" $a < C:\t\yes.txt 2>&1"; $script:rc = $LASTEXITCODE; $o | ? { $_ } | Select-Object -Last 7 | % { Note "   | $_" } }
"`r`nY`r`n" | Set-Content C:\t\yes.txt
function On($d) { $script:k = Get-Disk | ? { $_.SerialNumber.Trim() -eq $d }; Note "=== $d disk $($k.Number)"
  Set-Disk $k.Number -IsOffline $false; Set-Disk $k.Number -IsReadOnly $false; Start-Sleep 2
  "select disk $($k.Number)", 'select partition 1', 'assign letter=X' | Set-Content C:\t\dp.txt; diskpart /s C:\t\dp.txt | Out-Null; Start-Sleep 2; Note "file system $([IO.DriveInfo]::new('X').DriveFormat)" }
function Off { Write-VolumeCache X -EA 0; 'select volume X', 'remove letter=X' | Set-Content C:\t\dp.txt; $p = Start-Process diskpart '/s C:\t\dp.txt' -PassThru; if (!$p.WaitForExit(60000)) { Note 'TIMEOUT remove letter' }
  $p = Start-Process powershell "-c Set-Disk $($k.Number) -IsOffline `$true" -PassThru; if (!$p.WaitForExit(60000)) { Note 'TIMEOUT offline' } }
function Last { $h = [IO.File]::Open("\\.\X:", 'Open', 'Read', 'ReadWrite'); $b = [byte[]]::new(4096); $len = (Get-Partition -DriveLetter X).Size; $h.Position = $len - 4096; $n = $h.Read($b, 0, 4096); $h.Close(); "$n bytes, first $($b[0])" }
function Write-Test($w) { try { [IO.File]::WriteAllText('X:\w.txt', 'ecrit'); [IO.File]::ReadAllText('X:\w.txt') } catch { "refused" } }

if (Test-Path C:\t\limited.txt) {   # the right-click entry, used by an account that is not an administrator
  On GUI
  net user lim Lim-Pass-1 /add | Out-Null; icacls C:\t /grant '*S-1-5-32-545:(OI)(CI)F' /T | Out-Null
  $w = 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Winlogon'; Remove-ItemProperty $w AutoLogonCount -EA 0
  foreach ($x in @('AutoAdminLogon', '1'), @('DefaultUserName', 'lim'), @('DefaultPassword', 'Lim-Pass-1'), @('DefaultDomainName', $env:COMPUTERNAME)) { Set-ItemProperty $w $x[0] $x[1] }
  # the screenshots can't show the secure desktop, and a new account must not be asked about privacy
  $s = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Policies\System'; Set-ItemProperty $s PromptOnSecureDesktop 0; Set-ItemProperty $s EnableFirstLogonAnimation 0
  New-Item HKLM:\SOFTWARE\Policies\Microsoft\Windows\OOBE -Force | Out-Null; Set-ItemProperty HKLM:\SOFTWARE\Policies\Microsoft\Windows\OOBE DisablePrivacyExperience 1 -Type DWord
  Note "EnableLUA $((Get-ItemProperty $s).EnableLUA)"
  schtasks /delete /tn go /f | Out-Null; schtasks /create /tn lim /sc onlogon /ru lim /it /rl LIMITED /tr 'powershell -ExecutionPolicy Bypass -File C:\t\lim.ps1' | Out-Null
  Restart-Computer -Force; exit
}

On GPT
check 'GPT last 4096 bytes of the volume' (Last) '4096 bytes, first 90'
Go chkdsk.exe 'X:'; check 'GPT chkdsk' $rc 3
Go chkdsk.exe 'X: /f'; check 'GPT chkdsk /f' $rc 1
Go chkdsk.exe 'X:'; check 'GPT chkdsk again' $rc 0
check 'GPT write' (Write-Test) 'ecrit'
Off
On GPTFMT
Go format.com 'X: /fs:ext4 /q /y /v:NEUF'; check 'GPT format' $rc 0
check 'GPT format write' (Write-Test) 'ecrit'
Go chkdsk.exe 'X:'; check 'GPT format chkdsk' $rc 0
Off
On RO
check 'RO write before repair' (Write-Test) 'refused'
Go chkdsk.exe 'X: /f'; check 'RO chkdsk /f' $rc 1
Go chkdsk.exe 'X:'; check 'RO chkdsk again' $rc 0
check 'RO still read-only' (Write-Test) 'refused'
check 'RO read' ([IO.File]::ReadAllText('X:\d\hello.txt').Trim()) 'bonjour ext'
Off
On ROFMT
check 'ROFMT write before' (Write-Test) 'refused'
Go format.com 'X: /fs:ext3 /q /y /v:NEUF3'; check 'ROFMT format' $rc 0
check 'ROFMT write' (Write-Test) 'ecrit'
Off
On JNL
Note "JNL write before repair: $(Write-Test)"
Go chkdsk.exe 'X: /f'; check 'JNL chkdsk /f' $rc 1
Go chkdsk.exe 'X:'; check 'JNL chkdsk again' $rc 0
check 'JNL write after repair' (Write-Test) 'ecrit'
Off

On GUI
$v = (New-Object -ComObject Shell.Application).NameSpace(17).ParseName('X:\').Verbs(); Note "verbs: $(($v | % Name) -join ' | ')"
$m = $v | ? { $_.Name -like 'Check and repair*' }; check 'right-click entry' "$($m.Name)" 'Check and repair (ext2, ext3, ext4)...'
if ($m) { $m.DoIt(); Start-Sleep 5; Note "question in front: $((New-Object -ComObject WScript.Shell).AppActivate('Check volume'))"; Shot question; Key y; Start-Sleep 6; Shot console; Key ret }
Go chkdsk.exe 'X:'; check 'GUI repaired by the right-click entry' $rc 0
$mgr = "$(Split-Path ($inst -split '"')[1])\Ext2Mgr.exe"; $p = Start-Process $mgr -PassThru; Start-Sleep 12; Shot manager
Add-Type -AssemblyName System.Windows.Forms; (New-Object -ComObject WScript.Shell).AppActivate($p.Id) | Out-Null
Key down; Key alt-t; Shot tools; Key k; Shot refused; Key ret; Key down; Key alt-t; Key k; Shot mgrcheck; Key n; Shot mgrconsole; Key ret
Stop-Process $p -Force -EA 0
Start-Process explorer 'shell:MyComputerFolder'; Start-Sleep 6; Shot explorer
Off
foreach ($w in @((New-Object -ComObject Shell.Application).Windows())) { $w.Quit() }
"--- uninstallation" | % { Note $_ }
$dir = Split-Path $mgr; $p = Start-Process "$dir\Uninstall.exe" -PassThru; Start-Sleep 6; $u = Get-Process | ? { $_.MainWindowTitle -like '*Uninstall*' } | select -First 1; Note "uninstaller: $($u.ProcessName) $($u.MainWindowTitle)"; if ($u) { (New-Object -ComObject WScript.Shell).AppActivate($u.Id) | Out-Null; Start-Sleep 1 }; Shot uninstall; Key y; foreach ($i in 1..30) { Start-Sleep 3; Answer; if (!(Test-Path "$dir\Uninstall.exe")) { break } }; Start-Sleep 6; Answer; Shot uninstalled
foreach ($f in 'uext2.dll', 'uext3.dll', 'uext4.dll', 'uraw.dll', 'e2fsck.exe') { check "removed $f" (Test-Path $sys\$f) $false }
check 'removed right-click entry' (Test-Path HKLM:\Software\Classes\Drive\shell\Ext2Fsd.Check) $false
Note "left in $dir : $((Get-ChildItem $dir -Recurse -EA 0 | % Name) -join ', ')"
Note "failed: $bad"
Note ' FIN'
