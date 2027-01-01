. C:\t\note.ps1
trap { Note "ERROR $_ line $($_.InvocationInfo.ScriptLineNumber)"; continue }
'san policy=OnlineAll', 'automount enable' | Set-Content C:\t\dp.txt; diskpart /s C:\t\dp.txt | Out-Null
. C:\t\driver.ps1; Start-Ext2Fsd; . C:\t\objects.ps1 | Out-Null
$L = @{ VPB1 = 'P'; VPB2 = 'Q'; VPB3 = 'R' }; $num = @{}
foreach ($s in 'VPB1', 'VPB2', 'VPB3') {
  $d = Get-Disk | ? { "$($_.SerialNumber)".Trim() -eq $s }; $num[$s] = $d.Number; Set-Disk $d.Number -IsOffline $false; Set-Disk $d.Number -IsReadOnly $false; Start-Sleep 2
  "select disk $($d.Number)", 'select partition 1', 'remove all noerr', "assign letter=$($L[$s])" | Set-Content C:\t\dp.txt; Note ((diskpart /s C:\t\dp.txt | Select -Last 2) -join ' '); Start-Sleep 2
  check "$s mounted" ([IO.DriveInfo]::new($L[$s]).DriveFormat -like 'EXT*') $true }
# the ext4 volume VPB3, to put it back after it was formatted
Set-Disk $num.VPB3 -IsOffline $true; Start-Sleep 2; $img = New-Object byte[] (127MB)
$f = [IO.File]::Open("\\.\PhysicalDrive$($num.VPB3)", 'Open', 'Read', 'ReadWrite'); $f.Position = 1MB; $o = 0; while ($o -lt $img.Length) { $r = $f.Read($img, $o, 1MB); if (!$r) { break }; $o += $r }; $f.Close(); check 'copy of the volume' $o $img.Length
Set-Disk $num.VPB3 -IsOffline $false; Start-Sleep 2
1..3 | % { Start-Process powershell -WindowStyle Hidden -ArgumentList '-ExecutionPolicy', 'Bypass', '-File', 'C:\t\hammer.ps1' }
Note "objects before: $([O]::Count())"
$t = Get-Date; $n = 0; $good = 0
while (((Get-Date) - $t).TotalMinutes -lt 21) { $n++
  foreach ($s in $num.Keys) { Set-Disk $num[$s] -IsOffline $true -EA 0; if ($n % 2) { Start-Sleep -Milliseconds ($n * 37 % 500) } }
  foreach ($s in $num.Keys) { Set-Disk $num[$s] -IsReadOnly ($n % 3 -eq 0) -EA 0; Set-Disk $num[$s] -IsOffline $false -EA 0; Set-Disk $num[$s] -IsReadOnly $false -EA 0 }
  Start-Sleep -Milliseconds ($n * 71 % 1500); $ok = 0
  foreach ($x in 'P', 'Q', 'R') { for ($i = 0; $i -lt 20; $i++) { if ([IO.Directory]::Exists("${x}:\many")) { $ok++; break }; Start-Sleep -Milliseconds 250 } }
  if ($ok -eq 3) { $good++ } else { Note "round ${n}: $ok volumes readable" }
  if ($n % 5 -eq 0) { foreach ($x in 'P', 'Q', 'R') { fsutil volume dismount "${x}:" | Out-Null } }
  if ($n % 20 -eq 0) { Note "online, round $n, all readable $good, $([O]::Count())" } }
check 'online, rounds with all volumes readable' $good $n
$t = Get-Date; $n = 0; $good = 0; $back = 0; $d = $num.VPB3
while (((Get-Date) - $t).TotalMinutes -lt 21) { $n++; $fs = ('NTFS', 'FAT32')[$n % 2]
  if ($fs -eq 'FAT32') { $out = cmd /c "format R: /fs:FAT32 /q /y /x" 2>&1 } else { $out = cmd /c "format R: /fs:NTFS /q /y /x" 2>&1 }
  try { [IO.File]::WriteAllText('R:\a.txt', 'x'); $g = "$([IO.DriveInfo]::new('R').DriveFormat) $([IO.File]::ReadAllText('R:\a.txt'))" } catch { $g = "$_" }
  if ($g -eq "$fs x") { $good++ } else { Note "format $n ${fs}: $g $(($out | Select -Last 3) -join ' ')" }
  Set-Disk $d -IsOffline $true -EA 0; Start-Sleep 1
  $f = [IO.File]::Open("\\.\PhysicalDrive$d", 'Open', 'ReadWrite', 'ReadWrite'); $f.Position = 1MB; for ($o = 0; $o -lt $img.Length; $o += 1MB) { $f.Write($img, $o, 1MB) }; $f.Close()
  Set-Disk $d -IsOffline $false -EA 0; Set-Disk $d -IsReadOnly $false -EA 0
  for ($i = 0; $i -lt 40; $i++) { if ("$([IO.DriveInfo]::new('R').DriveFormat)" -like 'EXT*') { $back++; break }; Start-Sleep -Milliseconds 250 }
  if ($n % 10 -eq 0) { Note "format, round $n, formatted $good, ext again $back, $([O]::Count())" } }
check 'formatted as NTFS or FAT32' $good $n; check 'ext4 again' $back $n
Get-CimInstance Win32_Process -Filter "Name='powershell.exe'" | ? { $_.CommandLine -like '*hammer*' } | % { Stop-Process $_.ProcessId -Force }
Start-Sleep 30; Note "objects after: $([O]::Count())"
foreach ($x in 'P', 'Q', 'R') { Write-VolumeCache $x -EA 0 }; foreach ($s in $num.Keys) { Set-Disk $num[$s] -IsOffline $true -EA 0 }
Note "failed: $bad"; Note ' FIN'
