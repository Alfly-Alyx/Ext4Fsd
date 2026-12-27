. C:\t\note.ps1
trap { Note "ERROR $_ line $($_.InvocationInfo.ScriptLineNumber)"; continue }
. C:\t\driver.ps1; Start-Ext2Fsd; $sys = 'C:\Windows\System32'
foreach ($v in 'ext2', 'ext3', 'ext4') { Copy-Item C:\t\uext.dll "$sys\u$v.dll" }
"`r`nY`r`n" | Set-Content C:\t\yes.txt
function Fmt($a) { $o = & $sys\cmd.exe /c "$sys\format.com X: $a < C:\t\yes.txt 2>&1"; $script:rc = $LASTEXITCODE; $o | ? { $_.Trim() } | Select -Last 4 | % { Note "   | $(($_ -split "`r")[-1])" } }
$data = New-Object byte[] 700000; (New-Object Random 7).NextBytes($data)
foreach ($c in @('F2', 'ext2', '/q'), @('F3', 'ext3', '/q'), @('F4', 'ext4', '/q'), @('L2', 'ext2', ''), @('L3', 'ext3', ''), @('L4', 'ext4', '')) { On $c[0]
  if ($c[2]) { Fmt '/fs:ntfs /q /y'; check "$($c[0]) ntfs first" $rc 0 }
  Fmt "/fs:$($c[1]) $($c[2]) /y /v:LBL$($c[0])"; check "$($c[0]) format $($c[1]) $($c[2])" $rc 0
  $i = [IO.DriveInfo]::new('X'); check "$($c[0]) seen by Windows" "$($i.DriveFormat) $($i.VolumeLabel)" "$($c[1].ToUpper()) LBL$($c[0])"
  mkdir X:\d | Out-Null; foreach ($n in 1..150) { try { [IO.File]::WriteAllText("X:\d\f$n", "file $n") } catch { Note "RETRY f$n : $_"; [IO.File]::WriteAllText("X:\d\f$n", "file $n") } }; [IO.File]::WriteAllBytes('X:\big', $data)
  check "$($c[0]) files" "$((Get-ChildItem X:\d).Count) $([IO.File]::ReadAllText('X:\d\f77')) $((Get-Item X:\big).Length)" '150 file 77 700000'; Off }
On NT; Fmt '/fs:ext4 /q /y'; check 'NT ext4' $rc 0; Fmt '/fs:ntfs /q /y'; check 'NT back to ntfs' "$rc $([IO.DriveInfo]::new('X').DriveFormat)" '0 NTFS'; Off
Note "failed: $bad"; Note ' FIN'
