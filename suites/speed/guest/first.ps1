bcdedit /set testsigning on
Set-ItemProperty HKLM:\SYSTEM\CurrentControlSet\Control\CrashControl AutoReboot 0
Set-ItemProperty HKLM:\SYSTEM\CurrentControlSet\Control\CrashControl CrashDumpEnabled 2
Set-ItemProperty HKLM:\SYSTEM\CurrentControlSet\Control\CrashControl NMICrashDump 1
Set-ItemProperty HKLM:\SYSTEM\CurrentControlSet\Control\CrashControl AlwaysKeepMemoryDump 1
Set-Service wuauserv -StartupType Disabled
bcdedit /set '{current}' bootstatuspolicy ignoreallfailures
bcdedit /set '{current}' recoveryenabled no
'san policy=OfflineAll', 'automount disable' | Set-Content C:\t\dp.txt; diskpart /s C:\t\dp.txt
schtasks /create /tn go /sc onstart /ru SYSTEM /rl HIGHEST /tr 'powershell -ExecutionPolicy Bypass -File C:\t\go.ps1'
Restart-Computer -Force
