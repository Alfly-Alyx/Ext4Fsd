. C:\t\note.ps1
Note "first logon, $([Environment]::OSVersion.VersionString)"
Note "$(bcdedit /set testsigning on)"
$c = 'HKLM:\SYSTEM\CurrentControlSet\Control\CrashControl'; Set-ItemProperty $c AutoReboot 1; Set-ItemProperty $c CrashDumpEnabled 3
Set-Service wuauserv -StartupType Disabled
schtasks /create /tn go /sc onlogon /ru $env:USERNAME /it /rl HIGHEST /tr 'powershell -ExecutionPolicy Bypass -File C:\t\go.ps1' | Out-Null
Restart-Computer -Force
