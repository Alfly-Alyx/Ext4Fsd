# Runs once, at the end of the installation: leaves Windows ready for a test suite, then shuts it down.
function Say($m) { $p = New-Object IO.Ports.SerialPort COM1, 115200; $p.Open(); $p.WriteLine("BASE $m"); $p.Close() }
trap { Say "ERROR $_"; continue }
$v = Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion'
Say "$($v.ProductName) $($v.DisplayVersion) build $($v.CurrentBuild).$($v.UBR), user $env:USERNAME"
Say "$(bcdedit /set testsigning on)"
bcdedit /set '{current}' bootstatuspolicy ignoreallfailures; bcdedit /set '{current}' recoveryenabled no
powercfg /hibernate off; foreach ($x in 'standby', 'monitor', 'disk') { powercfg /change "$x-timeout-ac" 0 }
Set-Service wuauserv -StartupType Disabled; Set-Service DiagTrack -StartupType Disabled -EA 0
$w = 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Winlogon'
Set-ItemProperty $w AutoAdminLogon '1'; Set-ItemProperty $w DefaultUserName Administrator; Set-ItemProperty $w DefaultDomainName $env:COMPUTERNAME; Set-ItemProperty $w DefaultPassword 'Temp-Vm-Only-1'; Remove-ItemProperty $w AutoLogonCount -EA 0
schtasks /create /tn bench /sc onlogon /ru Administrator /it /rl HIGHEST /tr 'powershell -ExecutionPolicy Bypass -File C:\bench\start.ps1' | Out-Null
$g = Get-CimInstance -Namespace root\Microsoft\Windows\DeviceGuard Win32_DeviceGuard
Say "virtualization based security $($g.VirtualizationBasedSecurityStatus), services running $($g.SecurityServicesRunning -join ','), secure boot $(try { Confirm-SecureBootUEFI } catch { 'no' })"
Say 'READY'
shutdown /s /t 5
