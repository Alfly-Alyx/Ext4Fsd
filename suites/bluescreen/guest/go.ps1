. C:\t\note.ps1
trap { Note "ERROR $_ line $($_.InvocationInfo.ScriptLineNumber)"; continue }
. C:\t\driver.ps1; Start-Ext2Fsd
On GOOD; check 'file system' ([IO.DriveInfo]::new('X').DriveFormat) EXT4; Note "files: $((Get-ChildItem X:\ | % Name) -join ' ')"
[IO.File]::WriteAllText('X:\w.txt', 'ecrit'); check 'write' ([IO.File]::ReadAllText('X:\w.txt')) ecrit; Off
foreach ($i in 1..5) { Note "damaged disk, attempt $i"; On BAD; try { Get-ChildItem X:\ -EA Stop | Out-Null; Note 'listed' } catch { Note "refused: $_" }; Start-Sleep 8; Off }
Start-Sleep 20; On GOOD; check 'read after the damaged disk' ([IO.File]::ReadAllText('X:\w.txt')) ecrit; Off
Note "failed: $bad"; Note ' FIN'
