. C:\t\note.ps1
trap { Note "ERROR $_ line $($_.InvocationInfo.ScriptLineNumber)"; continue }
. C:\t\driver.ps1; . C:\t\vol.ps1; . C:\t\dialogs.ps1; . C:\t\place.ps1
Import-Certificate -FilePath C:\t\test.cer -CertStoreLocation Cert:\LocalMachine\Root | Out-Null; Place-Programs; Run net.exe 'stop Ext2Srv'; Note "driver $((Get-Service Ext2Fsd).Status)"
$mgr = "$placeDir\Ext2Mgr.exe"
function Psize { [math]::Round((Get-Partition -DiskNumber $k.Number -PartitionNumber $pn).Size/$MB) }
# "Ext2Mgr /resize X: SIZE" : exit code
function Chg($w, $size, $want) { $t = Get-Date; $p = Start-Process $mgr "/resize X: $size" -PassThru -RedirectStandardOutput C:\t\o.txt; $null = $p.Handle; if (!$p.WaitForExit(600000)) { Note "TIMEOUT $w"; Note 'SHOT timeout'; $p.Kill() }
  Get-Content C:\t\o.txt | ? { $_.Trim() } | % { Note "   | $_" }; Start-Sleep 2; Note "$w : $([int]((Get-Date) - $t).TotalSeconds) s, partition $(Psize) MB, $(Sz)"; check "$w exit code" $p.ExitCode $want }
$pn = 1
foreach ($d in 'G2', 'G3', 'G4') { On $d; check "$d files before" (Files) 'all good'; Chg "$d bigger" 'max' 0; check "$d is bigger" ((Psize) -gt 395) True; check "$d filesystem fills the partition" ([Vol]::Len($dev)/$MB - [IO.DriveInfo]::new('X').TotalSize/$MB -lt 20) True; check "$d files after" (Files) 'all good'; Off }
foreach ($d in 'S2', 'S3', 'S4') { On $d; check "$d files before" (Files) 'all good'
  if ($d -eq 'S4') { $f = [IO.File]::Open('X:\D1\f1', 'Open', 'Read'); Chg 'S4 with an open file' 135 1; $f.Dispose(); check 'S4 partition the same' (Psize) 300; Chg 'S4 smaller than its files' 60 1; check 'S4 partition the same' (Psize) 300; check 'S4 files' (Files) 'all good'; Chg 'S4 more than the disk has' 900 1 }
  Chg "$d smaller" 135 0; check "$d partition" (Psize) 135; check "$d files after" (Files) 'all good'; [IO.File]::WriteAllText('X:\w.txt', 'written after the resize'); Off }
On MB; Chg 'MB until the next partition' max 0; check 'MB partition' (Psize) 160; check 'MB files' (Files) 'all good'; Off
On ML; $pn = (Get-Partition -DiskNumber $k.Number | ? DriveLetter -eq 'X').PartitionNumber; Note "ML partition $pn"; Get-Partition -DiskNumber $k.Number | % { Note "   | $($_.PartitionNumber) $($_.Offset/$MB) $($_.Size/$MB) $($_.Type)" }
if (Test-Path X:\all.md5) { Chg 'ML logical partition' max 0; check 'ML files' (Files) 'all good'; Chg 'ML smaller' 80 0; check 'ML files' (Files) 'all good' } else { Note 'FAIL ML has no letter'; $bad++ }; Off; $pn = 1
On TS; Note "TS $(Sz), files: $(Files)"; Chg 'TS too small for the filesystem' 250 1; Chg 'TS its old size' 300 0; check 'TS files' (Files) 'all good'; Off
On DM; Chg 'DM damaged' max 1; check 'DM partition the same' (Psize) 100; Off
# the window
On G4; $p = Start-Process $mgr '/resize X:' -PassThru; Start-Sleep 12; Note 'SHOT window'; Start-Sleep 3; foreach ($w in [Dlg]::All()) { if ($w[1] -eq $p.Id) { Note "window: $($w[3])" } }; check 'window open' $p.HasExited False; if (!$p.HasExited) { $p.Kill() }; Off
Remove-Programs; Note "failed: $bad"; Note ' FIN'
