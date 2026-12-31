. C:\t\note.ps1; . C:\t\driver.ps1
trap { Note "ERROR $_ line $($_.InvocationInfo.ScriptLineNumber)"; continue }
. C:\t\lib.ps1; . C:\t\vol.ps1
function Psize { [math]::Round((Get-Partition -DiskNumber $k.Number -PartitionNumber 1).Size/$MB) }
function Lock { Write-VolumeCache X -EA 0; (Item X).InvokeVerb('extlukslock'); Start-Sleep 9 }
function Again($w) { Lock; check "$w, locked" (Fs X) none; Unlock (Item X) 'premier-mot1' 30; check "$w, unlocked again" (Fs X) EXT4; Note "$w partition $(Psize) MB, $(Sz)"; check "$w files" (Differ X) 0 }
foreach ($n in 'R2', 'R1') { On $n; Unlock (Item X) 'premier-mot1' 30; Note "SHOT $n"; Start-Sleep 4; check "$n unlocked" (Fs X) EXT4; Note (Sz); check "$n files" (Differ X) 0
  Tool "$n e2fsck" e2fsck.exe '-f -y X:' 0, 1; Tool "$n resize2fs, smaller" resize2fs.exe 'X: 200M' 0; Note (Sz); check "$n smaller files" (Differ X) 0; Again "$n smaller"
  Tool "$n e2fsck" e2fsck.exe '-f -y X:' 0, 1; Tool "$n resize2fs, bigger" resize2fs.exe 'X:' 0; Note (Sz); check "$n bigger files" (Differ X) 0
  Lock; $r = [Vol]::Grow($dev, 1, 200*$MB); Note "$n grow the partition, locked: $r, partition $(Psize) MB"; Unlock (Item X) 'premier-mot1' 30; Note (Sz)
  Tool "$n e2fsck" e2fsck.exe '-f -y X:' 0, 1; Tool "$n resize2fs, partition grown" resize2fs.exe 'X:' 0; Note (Sz); Again "$n partition grown"
  try { [IO.File]::WriteAllBytes('X:\new.bin', (New-Object byte[] (300*$MB))); Write-VolumeCache X; check "$n 300 MB file" (Get-Item X:\new.bin).Length (300*$MB); Remove-Item X:\new.bin } catch { Note "FAIL $n 300 MB file: $_"; $bad++ }
  Tool "$n e2fsck" e2fsck.exe '-f -y X:' 0, 1; Tool "$n resize2fs, for a smaller partition" resize2fs.exe 'X: 200M' 0; $small = $rc -eq 0; Note (Sz); Lock
  if ($small) { $r = [Vol]::Grow($dev, 1, -250*$MB); Note "$n make the partition smaller, locked: $r, partition $(Psize) MB" }; Unlock (Item X) 'premier-mot1' 30; Note (Sz); check "$n smaller partition files" (Differ X) 0
  [IO.File]::WriteAllText('X:\w.txt', 'written after the resize'); Lock; Off }
Note "failed: $bad"; Note ' FIN'
