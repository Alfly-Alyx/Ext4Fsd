. C:\t\note.ps1
$n = 1 + [int](Get-Content C:\t\n.txt -EA 0); "$n" | Set-Content C:\t\n.txt
if ($n -eq 1 -and (Test-Path C:\t\Ext2Fsd.sys)) { Import-Certificate -FilePath C:\t\test.cer -CertStoreLocation Cert:\LocalMachine\Root | Out-Null; Copy-Item C:\t\Ext2Fsd.sys C:\Windows\System32\drivers
  sc.exe create Ext2Fsd type= filesys start= system binPath= system32\drivers\Ext2Fsd.sys | Out-Null }
$e = @(Get-WinEvent -FilterHashtable @{ LogName = 'System'; ProviderName = 'Microsoft-Windows-WER-SystemErrorReporting' } -EA 0)
Note "boot $n, up since $((Get-CimInstance Win32_OperatingSystem).LastBootUpTime.ToString('HH:mm:ss')), Ext2Fsd $((Get-Service Ext2Fsd -EA 0).Status), blue screens $($e.Count)"
if ($e) { foreach ($x in $e) { Note "FAIL blue screen $($x.TimeCreated.ToString('HH:mm:ss')) $($x.Message)" }; Start-Sleep 20; Stop-Computer -Force; exit }
if ($n -ge 20) { Note 'failed: 0'; Note ' FIN'; exit }
Start-Sleep 30; Restart-Computer -Force
