. C:\t\note.ps1
Note "first logon, $([Environment]::OSVersion.VersionString)"
Set-ItemProperty HKLM:\SYSTEM\CurrentControlSet\Control\CrashControl AutoReboot 0; Set-ItemProperty HKLM:\SYSTEM\CurrentControlSet\Control\CrashControl CrashDumpEnabled 3
if ((Get-Content C:\t\mode.txt).Trim() -notlike 'gui*') { 'san policy=OfflineAll', 'automount disable' | Set-Content C:\t\dp.txt; diskpart /s C:\t\dp.txt | Out-Null }
# notifications stay for a minute
New-ItemProperty 'HKCU:\Control Panel\Accessibility' MessageDuration -Value 60 -PropertyType DWord -Force | Out-Null
schtasks /create /tn go /sc onlogon /ru Administrator /it /rl HIGHEST /tr 'powershell -ExecutionPolicy Bypass -File C:\t\go.ps1' | Out-Null
Restart-Computer -Force
