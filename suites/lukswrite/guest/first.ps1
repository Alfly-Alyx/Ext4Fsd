. C:\t\note.ps1
Note "first logon, $([Environment]::OSVersion.VersionString)"
Note "$(bcdedit /set testsigning on)"
Set-ItemProperty HKLM:\SYSTEM\CurrentControlSet\Control\CrashControl AutoReboot 0; Set-ItemProperty HKLM:\SYSTEM\CurrentControlSet\Control\CrashControl CrashDumpEnabled 2; Set-ItemProperty HKLM:\SYSTEM\CurrentControlSet\Control\CrashControl NMICrashDump 1; Set-ItemProperty HKLM:\SYSTEM\CurrentControlSet\Control\CrashControl AlwaysKeepMemoryDump 1
Set-Service wuauserv -StartupType Disabled
'san policy=OfflineAll', 'automount disable' | Set-Content C:\t\dp.txt; diskpart /s C:\t\dp.txt | Out-Null
schtasks /create /tn go /sc onlogon /ru $env:USERNAME /it /rl HIGHEST /tr 'powershell -ExecutionPolicy Bypass -File C:\t\go.ps1' | Out-Null
Restart-Computer -Force
