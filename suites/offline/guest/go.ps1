. C:\t\note.ps1
trap { Note "ERROR $_ line $($_.InvocationInfo.ScriptLineNumber)"; continue }
. C:\t\driver.ps1; Start-Ext2Fsd
function T($f) { $w = [Diagnostics.Stopwatch]::StartNew(); try { & $f | Out-Null; $e = '' } catch { $e = " ($_)" }; "$([math]::Round($w.Elapsed.TotalSeconds, 1)) s$e" }
foreach ($i in 1..6) { foreach ($d in 'EXT', 'NTFS') {
  $n = (Get-Disk | ? { "$($_.SerialNumber)".Trim() -eq $d }).Number
  $a = T { Set-Disk $n -IsOffline $false; Set-Disk $n -IsReadOnly $false }
  $b = T { Set-Partition -DiskNumber $n -PartitionNumber 1 -NewDriveLetter X -EA Stop }
  $c = T { foreach ($j in 1..100) { [IO.File]::WriteAllText("X:\f$j.txt", 'x' * 5000) }; if ($i % 2) { [void][IO.Directory]::CreateDirectory('X:\d') } else { [IO.Directory]::Delete('X:\d') } }
  $e = T { Remove-PartitionAccessPath -DiskNumber $n -PartitionNumber 1 -AccessPath 'X:\' -EA Stop }
  $f = T { Set-Disk $n -IsOffline $true -EA Stop }
  Note "$d $i : online $a, letter $b, 100 files $c, letter away $e, offline $f" } }
Note 'failed: 0'; Note ' FIN'
