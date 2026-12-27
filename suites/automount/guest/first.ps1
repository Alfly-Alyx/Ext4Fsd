. C:\t\note.ps1
Set-ItemProperty HKLM:\SYSTEM\CurrentControlSet\Control\CrashControl AutoReboot 0; Set-ItemProperty HKLM:\SYSTEM\CurrentControlSet\Control\CrashControl CrashDumpEnabled 3
mkdir C:\t\bin\old, C:\t\bin\new, C:\t\disks | Out-Null; Move-Item C:\t\*.vhd, C:\t\*.uuid C:\t\disks; Move-Item C:\t\Ext2Srv-old.exe C:\t\bin\old\Ext2Srv.exe; Move-Item C:\t\Ext2Srv-new.exe C:\t\bin\new\Ext2Srv.exe; foreach ($d in 'old', 'new') { Copy-Item C:\t\*140*.dll "C:\t\bin\$d" }
schtasks /create /tn go /sc onlogon /ru $env:USERNAME /it /rl HIGHEST /tr 'powershell -ExecutionPolicy Bypass -File C:\t\go.ps1' | Out-Null
Restart-Computer -Force
