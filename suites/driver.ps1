# dot-sourced by go.ps1: installs C:\t\Ext2Fsd.sys and starts it
function Start-Ext2Fsd {
  Import-Certificate -FilePath C:\t\test.cer -CertStoreLocation Cert:\LocalMachine\Root | Out-Null; Copy-Item C:\t\Ext2Fsd.sys C:\Windows\System32\drivers
  sc.exe create Ext2Fsd type= filesys start= demand binPath= C:\Windows\System32\drivers\Ext2Fsd.sys | Out-Null
  $k = 'HKLM:\SYSTEM\CurrentControlSet\Services\Ext2Fsd'; New-Item "$k\Parameters", "$k\Volumes" -Force | Out-Null
  foreach ($p in @{ AutoMount = 1; CheckingBitmap = 0; Ext3ForceWriting = 1; WritingSupport = 1 }.GetEnumerator()) { New-ItemProperty "$k\Parameters" $p.Key -Value $p.Value -PropertyType DWord -Force | Out-Null }
  New-ItemProperty "$k\Parameters" CodePage -Value utf8 | Out-Null
  Note "driver: $(sc.exe start Ext2Fsd | Select-String STATE, FAILED)" }
# after a suite: a program still waits for a volume, stop Windows with a memory dump
function Stuck { if (Get-Process diskpart, mountvol -EA 0) { Note 'FAIL a program still waits for the volume'; Note ' MON nmi'; Start-Sleep 600 } }
# Windows gives another serial number for NVMe
function On($d) { $script:k = Get-Disk | ? { "$($_.SerialNumber)".Trim() -eq $d -or ($d -eq 'K4' -and $_.BusType -eq 'NVMe') }; Note "=== $d disk $($k.Number)"
  Set-Disk $k.Number -IsOffline $false; Set-Disk $k.Number -IsReadOnly $false; Start-Sleep 2
  if ((mountvol X:\ /L 2>&1) -match 'Volume\{') { mountvol X: /D; Note 'X was still in use' }
  "select disk $($k.Number)", 'select partition 1', 'assign letter=X' | Set-Content C:\t\dp.txt; Note ((diskpart /s C:\t\dp.txt | Select-Object -Last 2) -join ' '); Start-Sleep 2
  # diskpart sees no volume in a partition of type Linux
  if (!(Test-Path X:\) -and !(Get-Partition -DiskNumber $k.Number -PartitionNumber 1 -EA 0).DriveLetter) { try { Set-Partition -DiskNumber $k.Number -PartitionNumber 1 -NewDriveLetter X -EA Stop; Note 'letter X given by PowerShell' } catch { Note "no letter from PowerShell: $_" }; Start-Sleep 2 } }
function Off { Write-VolumeCache X -EA 0; 'select volume X', 'remove letter=X' | Set-Content C:\t\dp.txt; $p = Start-Process diskpart '/s C:\t\dp.txt' -PassThru; $w = Get-Date; if (!$p.WaitForExit(300000)) { Note 'TIMEOUT remove letter' } elseif ($p.ExitCode -or (Get-Date) - $w -gt '0:0:20') { Note "letter removed in $([int]((Get-Date) - $w).TotalSeconds) s, code $($p.ExitCode)" }
  # diskpart sees no volume in a partition of type Linux: its letter stays
  if ((Get-Partition -DiskNumber $k.Number -PartitionNumber 1 -EA 0).DriveLetter -eq 'X') { $p = Start-Process mountvol 'X: /D' -PassThru; if (!$p.WaitForExit(60000)) { Note 'TIMEOUT mountvol' } }
  $p = Start-Process powershell "-c Set-Disk $($k.Number) -IsOffline `$true" -PassThru; if (!$p.WaitForExit(60000)) { Note 'TIMEOUT offline' } }
$bad = 0; function check($w, $g, $e) { if ("$g" -eq "$e") { Note "OK   $w = $g" } else { Note "FAIL $w = $g, expected $e"; $script:bad++ } }
