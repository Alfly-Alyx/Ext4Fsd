# deleted blocks (TRIM) of a disk that says it is an SSD, in an unlocked BitLocker volume; a full volume; a partition that grows
. C:\t\vol.ps1
$limit = [Diagnostics.Stopwatch]::new()
function Timed($w, [scriptblock]$s) { $limit.Restart(); & $s; Note ("$w : {0:N1} s" -f $limit.Elapsed.TotalSeconds) }
function Places($w) { $p = Get-Partition -DiskNumber $k.Number -PartitionNumber 1; $d = [Raw]::new("\\.\PhysicalDrive$($k.Number)", $false); $s = $d.Read($p.Offset, 4096)
  $a = (0, 8, 16 | % { [BitConverter]::ToInt64($s, 176 + $_) }) -join ' '; $d.Dispose(); Note "$n places $w : $a, partition $($p.Size)"; $script:places = $a }
function Enc { Enable-BitLocker X: -EncryptionMethod XtsAes128 -PasswordProtector -Password $pw -UsedSpaceOnly -WarningAction SilentlyContinue -EA Stop | Out-Null
  foreach ($t in 1..120) { Start-Sleep 1; $v = Get-BitLockerVolume X:; if ($v.VolumeStatus -ne 'EncryptionInProgress') { break } }; Note "$n $($v.VolumeStatus)" }
$r = New-Object Random 9; $b = New-Object byte[] 4000000
function Put($f, $len) { $c = New-Object byte[] $len; $r.NextBytes($c); [IO.File]::WriteAllBytes($f, $c); $h[$f] = Hash $f }
function Same($w) { $wrong = 0; foreach ($f in $h.Keys) { $g = try { Hash $f } catch { "$_" }; if ($g -ne $h[$f]) { $wrong++ } }; check "$n damaged files of $($h.Count) $w" $wrong 0 }
function Unlock { Unlock-BitLocker X: -Password $pw -EA Stop | Out-Null; Start-Sleep 2 }
foreach ($c in @('SSDN', 'ntfs'), @('SSD4', 'ext4'), @('SSD3', 'ext3'), @('GROW', 'ext4')) { $n = $c[0]; $h = @{}; try { On $n
  Fmt '/fs:NTFS /q /y'; Enc; Places 'encrypted'
  if ($c[1] -ne 'ntfs') { check "$n format" ([Uext]::Format($c[1], '\??\X:', "LBL$n", $true)) 0; check "$n still encrypted" (Get-BitLockerVolume X:).VolumeStatus FullyEncrypted; Places 'after the format' }
  $i = [IO.DriveInfo]::new('X'); check "$n seen by Windows" $i.DriveFormat $c[1].ToUpper(); mkdir X:\d | Out-Null
  $cnt = 0; while ($i.AvailableFreeSpace -gt 20000000) { Put "X:\d\f$cnt" 4000000; $cnt++ }; Write-VolumeCache X; Note " DU $n"; Start-Sleep 3
  foreach ($q in 0..($cnt - 1)) { if ($q % 4) { Remove-Item "X:\d\f$q"; $h.Remove("X:\d\f$q") } }; Note "$n $cnt files of 4000000, $($h.Count) kept"; Write-VolumeCache X
  foreach ($t in 1..6) { Start-Sleep 10; Note " DU $n" }; Start-Sleep 3; Same 'after the deletion'
  if ($c[1] -ne 'ntfs' -and $n -ne 'GROW') {
    # lock just after a deletion, while the disk is told about it
    foreach ($t in 1..6) { foreach ($q in 1..20) { Put "X:\d\t$q" 4000000 }; Write-VolumeCache X; foreach ($q in 1..20) { if ($q % 4) { Remove-Item "X:\d\t$q"; $h.Remove("X:\d\t$q") } }
      Put "X:\d\n$t" 300000; if ($t % 2) { Write-VolumeCache X }; Timed "$n lock $t" { Lock-BitLocker X: -ForceDismount -EA Stop | Out-Null }; Timed "$n unlock $t" { Unlock }; Same "round $t" }
    Places 'after the locks'
    # 0 bytes free
    foreach ($len in 4000000, 100000, 4000, 500) { foreach ($q in 1..600) { if ($i.AvailableFreeSpace -lt $len) { break }; $f = "X:\d\z$len-$q"; try { Put $f $len } catch { Remove-Item $f -EA 0; $h.Remove($f); break } } }
    Note "$n full, free $($i.AvailableFreeSpace) $($h.Count) files"; Write-VolumeCache X; Timed "$n lock full" { Lock-BitLocker X: -ForceDismount -EA Stop | Out-Null }; Timed "$n unlock full" { Unlock }; Same 'full volume'; Places 'full' }
  if ($n -eq 'GROW') { $before = $places
    # the partition becomes larger while the volume is in use: does BitLocker move its copies to places that files use ?
    while ($i.AvailableFreeSpace -gt 9000000) { Put "X:\d\g$($h.Count)" 4000000 }; Write-VolumeCache X
    'select volume X', 'extend size=100' | Set-Content C:\t\dp.txt; Timed "$n diskpart extend" { Note ((diskpart /s C:\t\dp.txt | Select -Last 3) -join ' ') }; Places 'after diskpart extend'
    Note "grow: $([Vol]::Grow("\\.\PhysicalDrive$($k.Number)", 1, 104857600))"; Start-Sleep 30; Places 'after the partition grew'; Get-BitLockerVolume X: | % { Note "$n $($_.VolumeStatus) $($_.EncryptionPercentage) $($_.ProtectionStatus)" }
    Put 'X:\d\after' 3000000; Same 'after the partition grew'
    Timed "$n lock" { Lock-BitLocker X: -ForceDismount -EA Stop | Out-Null }; Timed "$n unlock" { Unlock }; Places 'after unlocking'; Same 'after unlocking'
    try { [IO.File]::WriteAllText('X:\w', 'x'); Note "$n writable" } catch { Note "$n not writable: $($_.Exception.InnerException.Message)" }
    Get-ChildItem 'X:\System Volume Information' -Force -EA 0 | % { Note "$n System Volume Information: $($_.Name)" } }
  if ($c[1] -ne 'ntfs') { ($h.Keys | ? { $_ -notlike '*\z4000000-1' } | sort | % { "$($h[$_].ToLower())  $($_.Substring(3).Replace('\', '/'))" }) -join "`n" | Set-Content C:\t\sums.txt; $f = @($h.Keys | ? { $_ -like '*\z4000000-1' }); if ($f) { Remove-Item $f[0] }; [IO.File]::WriteAllText('X:\sums', ([IO.File]::ReadAllText('C:\t\sums.txt').Trim() + "`n")) }
  Timed "$n last lock" { Lock-BitLocker X: -ForceDismount -EA Stop | Out-Null }
  } catch { Note "ERROR $n $_ line $($_.InvocationInfo.ScriptLineNumber)"; $bad++ }
  try { Off } catch { Note "off: $_" }; Stuck }
Note "failed: $bad"; Note ' FIN'
