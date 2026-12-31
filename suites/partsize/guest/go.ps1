. C:\t\note.ps1
trap { Note "ERROR $_ line $($_.InvocationInfo.ScriptLineNumber)"; continue }
. C:\t\driver.ps1; Start-Ext2Fsd; $sys = 'C:\Windows\System32'
function Try-It($f) { try { & $f; 'done' } catch { 'refused' } }
function ReadAll { $good = 0; $bad = 0; $err = 0; try { $all = [IO.File]::ReadAllLines('X:\all.md5') } catch { return "the list is not readable: $_" }; foreach ($l in $all) { $h, $f = $l -split '  ', 2; if ($d[0] -eq 'S') { Note "reading $f" }; try { if ((Get-FileHash -Algorithm MD5 ("X:\" + $f.Substring(2).Replace('/', '\')) -EA Stop).Hash -eq $h) { $good++ } else { $bad++ } } catch { if (!$err++) { Note "first error: $($_.Exception.GetType().Name) $_" } } }; "$good good, $bad wrong, $err with an error" }
if (Test-Path C:\t\uext.dll) { foreach ($v in 'ext2', 'ext3', 'ext4') { Copy-Item C:\t\uext.dll "$sys\u$v.dll" }; Copy-Item C:\t\e2fsck.exe $sys
  foreach ($a in 'X:', 'X: /f') { On SC; $o = & cmd /c "chkdsk $a < nul 2>&1"; Note "chkdsk $a : exit $LASTEXITCODE"; $o | ? { "$_".Trim() } | select -Last 9 | % { Note "   | $_" }; Off } }
foreach ($d in 'B4', 'B2', 'S4', 'S4J', 'S2', 'S3') { On $d; $w = if ($d[0] -eq 'B') { 'done' } else { 'refused' }
  if (!(Test-Path X:\all.md5)) { Note "$d not mounted or not readable"; Off; continue }
  Note "$d size $([math]::Round([IO.DriveInfo]::new('X').TotalSize/1MB)) MB, $((fsutil fsinfo volumeinfo X: | Select-String 'Read' ) -join ' ')"
  Note "$d files: $(ReadAll)"
  check "$d new file" (Try-It { [IO.File]::WriteAllText('X:\new.txt', 'new') }) $w
  check "$d big file" (Try-It { [IO.File]::WriteAllBytes('X:\big.bin', (New-Object byte[] 90MB)); Write-VolumeCache X -EA Stop }) $w
  check "$d change a file" (Try-It { $s = [IO.File]::OpenWrite('X:\D1\f1'); try { $s.Position = 499990; $s.Write([byte[]](1..200), 0, 200) } finally { $s.Close() } }) $w
  check "$d rename" (Try-It { [IO.File]::Move('X:\D2\f2', 'X:\D2\g2') }) $w
  check "$d delete" (Try-It { [IO.File]::Delete('X:\D3\f3') }) $w
  if ($w -eq 'done') { [IO.File]::Delete('X:\big.bin') }; Off }
Note "failed: $bad"; Note ' FIN'
