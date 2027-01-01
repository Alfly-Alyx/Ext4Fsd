. C:\t\note.ps1
Note "started, test signing: $((bcdedit | Select-String testsigning) -replace '\s+', ' ')"
Import-Certificate -FilePath C:\t\test.cer -CertStoreLocation Cert:\LocalMachine\Root | Out-Null
foreach ($k in Get-Disk | ? Number -ne 0) { if (!$k.IsOffline) { Set-Disk $k.Number -IsOffline $true }; Note "disk $($k.Number) $($k.SerialNumber.Trim()) $($k.Size)" }
Copy-Item C:\t\Ext2Fsd.sys C:\Windows\System32\drivers
sc.exe create Ext2Fsd type= filesys start= demand binPath= C:\Windows\System32\drivers\Ext2Fsd.sys | Out-Null
$k = 'HKLM:\SYSTEM\CurrentControlSet\Services\Ext2Fsd'; New-Item "$k\Parameters", "$k\Volumes" -Force | Out-Null
foreach ($p in @{ AutoMount = 1; CheckingBitmap = 0; Ext3ForceWriting = 1; WritingSupport = 1 }.GetEnumerator()) { New-ItemProperty "$k\Parameters" $p.Key -Value $p.Value -PropertyType DWord -Force | Out-Null }
New-ItemProperty "$k\Parameters" CodePage -Value utf8 | Out-Null
Note "$(sc.exe start Ext2Fsd)"
function Run($what, $sec, $cmd) { $p = Start-Process powershell -ArgumentList '-ExecutionPolicy', 'Bypass', '-File', 'C:\t\one.ps1', $cmd -PassThru
  if (!$p.WaitForExit($sec * 1000)) { Note "TIMEOUT $what after $sec s"; return $false }; return $true }
foreach ($d in 'LNK4', 'LNK3') {
  $k = Get-Disk | ? { $_.SerialNumber.Trim() -eq $d }; Note "=== $d disk $($k.Number)"
  Set-Disk $k.Number -IsOffline $false; Set-Disk $k.Number -IsReadOnly $false; Start-Sleep 2
  "select disk $($k.Number)", 'select partition 1', 'assign letter=X' | Set-Content C:\t\dp.txt; Note ((diskpart /s C:\t\dp.txt | Select-Object -Last 2) -join ' ')
  $ok = (Run "test $d" 420 $d) -and (!(Test-Path C:\t\all) -or ((Run "long $d" 300 "$d-long") -and (Run "extra $d" 420 "$d-extra") -and (Run "hard $d" 300 "$d-hard") -and (Run "path $d" 420 "$d-path") -and (Run "read-only $d" 420 "$d-ro"))) -and (Run "dismount $d" 90 'dismount')
  if (!$ok) { 'select volume X', 'remove letter=X' | Set-Content C:\t\dp.txt; $p = Start-Process diskpart '/s C:\t\dp.txt' -PassThru; if (!$p.WaitForExit(30000)) { Note 'letter X still in use, stopping'; break } }
}
Note 'FIN'
