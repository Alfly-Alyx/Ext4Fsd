. C:\t\note.ps1
trap { Note "ERROR $_ line $($_.InvocationInfo.ScriptLineNumber)"; continue }
. C:\t\driver.ps1; . C:\t\vol.ps1; Start-Ext2Fsd
foreach ($d in 'G2', 'G3', 'G4') { On $d; check "$d files before" (Files) 'all good'; Note "$d $(Sz)"
  Tool "$d e2fsck" e2fsck.exe '-f -y X:' 0, 1; check "$d grow the partition" ([Vol]::Grow($dev, 1, 150*$MB)) ok; Tool "$d resize2fs" resize2fs.exe 'X:'; Start-Sleep 1; Note "$d $(Sz)"; check "$d files after" (Files) 'all good'; Off }
foreach ($d in 'S2', 'S3', 'S4') { On $d; check "$d files before" (Files) 'all good'; Note "$d $(Sz)"
  Tool "$d e2fsck" e2fsck.exe '-f -y X:' 0, 1; Tool "$d resize2fs" resize2fs.exe 'X: 130M'; if ($rc) { Off; continue }; check "$d make the partition smaller" ([Vol]::Grow($dev, 1, -170*$MB)) ok; Start-Sleep 1; Note "$d $(Sz)"; check "$d files after" (Files) 'all good'; Off }
Note "failed: $bad"; Note ' FIN'
