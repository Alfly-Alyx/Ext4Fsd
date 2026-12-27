. C:\t\note.ps1
Note "first logon, $([Environment]::OSVersion.VersionString)"
Note "$(bcdedit /set testsigning on)"; Import-Certificate -FilePath C:\t\test.cer -CertStoreLocation Cert:\LocalMachine\Root | Out-Null
Set-Service wuauserv -StartupType Disabled
Set-ItemProperty HKLM:\SYSTEM\CurrentControlSet\Control\CrashControl AutoReboot 0; Set-ItemProperty HKLM:\SYSTEM\CurrentControlSet\Control\CrashControl CrashDumpEnabled 3
Copy-Item C:\t\Ext2Fsd.sys C:\Windows\System32\drivers
sc.exe create Ext2Fsd type= filesys start= system binPath= C:\Windows\System32\drivers\Ext2Fsd.sys | Out-Null
$k = 'HKLM:\SYSTEM\CurrentControlSet\Services\Ext2Fsd'; New-Item "$k\Parameters", "$k\Volumes" -Force | Out-Null
foreach ($p in @{ AutoMount = 1; CheckingBitmap = 0; Ext3ForceWriting = 1; WritingSupport = 1 }.GetEnumerator()) { New-ItemProperty "$k\Parameters" $p.Key -Value $p.Value -PropertyType DWord -Force | Out-Null }
New-ItemProperty "$k\Parameters" CodePage -Value utf8 | Out-Null
function Id($i) { '{0' + "0-00-00-0$i" + ('-00' * 12) + '}' }
New-ItemProperty "$k\Volumes" (Id 2) -Value 'Ext3ForceWriting;MountPoint=Y:;CodePage=utf8;' | Out-Null
New-ItemProperty "$k\Volumes" (Id 3) -Value 'Ext3ForceWriting;CodePage=utf8;' | Out-Null
sc.exe create Ext2Srv start= auto binPath= C:\t\Ext2Srv.exe | Out-Null
Set-Content C:\t\step 1
schtasks /create /tn go /sc onstart /ru SYSTEM /rl HIGHEST /tr 'powershell -ExecutionPolicy Bypass -File C:\t\go.ps1' | Out-Null
Restart-Computer -Force
