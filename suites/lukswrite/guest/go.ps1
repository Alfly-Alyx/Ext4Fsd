. C:\t\note.ps1; . C:\t\driver.ps1
trap { Note "ERROR $_ line $($_.InvocationInfo.ScriptLineNumber)"; continue }
. C:\t\lib.ps1; . C:\t\k.ps1
$sys = 'C:\Windows\System32'; "`r`nY`r`n" | Set-Content C:\t\yes.txt
function Go($exe, $a, $t = 180) { $p = Start-Process $sys\cmd.exe "/c `"`"$exe`" $a < C:\t\yes.txt > C:\t\out.txt 2>&1`"" -PassThru -WindowStyle Hidden; $null = $p.Handle
  if (!$p.WaitForExit($t * 1000)) { Note "TIMEOUT $exe $a"; $script:rc = 'timeout'; return }; $script:rc = $p.ExitCode; Note "> $(Split-Path $exe -Leaf) $a : $rc"; (Get-Content C:\t\out.txt) -split "`r" | ? { $_.Trim() } | select -Last 9 | % { Note "   | $_" } }
function Try-It($b) { try { $null = & $b; 0 } catch { $x = $_.Exception; while ($x.InnerException) { $x = $x.InnerException }; if ($x -is [ComponentModel.Win32Exception]) { $x.NativeErrorCode } elseif (($x.HResult -band 0xffff0000L) -eq 0x80070000L) { $x.HResult -band 0xffff } else { "$($x.GetType().Name) $('{0:x}' -f $x.HResult)" } } }
$rnd = New-Object Random 3; function Bytes($n) { $b = New-Object byte[] $n; $rnd.NextBytes($b); , $b }
# what each volume must have at the end, in its directory "win"
$all = @{}; function Put($l, $q, $n) { $b = Bytes $n; [IO.File]::WriteAllBytes("${l}:\win\$q", $b); $all[$l][$q] = [K]::Sha($b) }
function Wrong($l) { $w = 0; foreach ($q in $all[$l].Keys) { $g = $all[$l][$q]; if ($g -like 'link>*') { continue }; $h = try { [K]::Hash("${l}:\win\$q") } catch { "$($_.Exception.InnerException.Message)" }; if ($h -ne $g) { $w++; if ($w -le 5) { Note "   $q : $h" } } }; $w }
function Expected($l) { $o = foreach ($q in $all[$l].Keys) { "$($all[$l][$q])  win/$($q.Replace('\', '/'))" }; [IO.File]::WriteAllLines("${l}:\expected.txt", @($o)) }
# the usual work, then a storm of changes in all the ways
function Work($n, $l, $s = 40) { $all[$l] = @{}; $w = "${l}:\win"; $null = mkdir "$w\été\deep", "$w\many", "$w\storm"
  foreach ($i in 0, 1, 15, 16, 17, 511, 512, 513, 1024, 4095, 4096, 4097, 65536, 3000001) { Put $l "size $i.bin" $i }; Put $l 'été\deep\à lire 中.txt' 5000
  foreach ($i in 0..299) { Put $l "many\file $i.txt" ($i * 7) }; foreach ($i in 0..299) { $q = "many\file $i.txt"; if ($i % 3 -eq 0) { [IO.File]::Delete("$w\$q"); $all[$l].Remove($q) } elseif ($i % 3 -eq 1) { $z = "many\renamed $i"; [IO.File]::Move("$w\$q", "$w\$z"); $all[$l][$z] = $all[$l][$q]; $all[$l].Remove($q) } }
  $null = cmd /c mklink "$w\link" 'size 4096.bin' 2>&1; $all[$l]['link'] = 'link>size 4096.bin'; $t = 't' * 90; $null = cmd /c mklink "$w\long link" $t 2>&1; $all[$l]['long link'] = "link>$t"
  $t = Get-Date; Put $l 'big.bin' 50000000; Write-VolumeCache $l -EA 0; Note "$n 50 MB in $([int]((Get-Date) - $t).TotalMilliseconds) ms"
  $r = [K]::Storm("$w\storm", 6, $s, 1500000); check "$n random changes" $r ok; Note "$n $([K]::Ops) changes"; foreach ($e in [K]::Sums.GetEnumerator()) { $all[$l][$e.Key.Substring(7)] = $e.Value }
  check "$n files that differ" (Wrong $l) 0 }
function Full($n, $l) { $e = 0; $i = 0; $one = Bytes 8000000; while (!$e -and $i -lt 90) { $e = Try-It { [IO.File]::WriteAllBytes("${l}:\fill $i", $one) }; $i++ }; check "$n volume full" $e 112; Note "$n $i files"; 0..$i | % { [IO.File]::Delete("${l}:\fill $_") }; Put $l 'after full.bin' 3000000; check "$n files that differ after it was full" (Wrong $l) 0 }
# the power fails three times while files are written: "CUT" has the disk copied as it is, with Windows stopped
function Cuts($n, $labels, $letters) { foreach ($l in $letters) { $null = mkdir "${l}:\acked", "${l}:\storm2" }; [K]::Write([string[]]@($letters | % { "${_}:\acked" }), 4); $t = [K]::StormLater("$($letters[-1]):\storm2", 4, 50, 1500000)
  foreach ($c in 1..3) { Start-Sleep (3 + $c); for ($i = 0; $i -lt $labels.Count; $i++) { Note "ACKS $n.$c $($labels[$i]) $([K]::Counts($i))" }; Note "CUT $n.$c"; Start-Sleep 9 }
  check "$n flushed files" ([K]::Stop()) ok; for ($i = 0; $i -lt $labels.Count; $i++) { Note "ACKS $n.final $($labels[$i]) $([K]::Counts($i))" }; check "$n changes meanwhile" $t.Result ok; [IO.Directory]::Delete("$($letters[-1]):\storm2", $true) }
# what X: is, when a disk isn't unlocked
function Why { Note "X: target '$([R]::Target('X:'))', mountvol: $((mountvol X:\ /L 2>&1) -join ' '), read: $(try { [R]::Magic('\\.\X:') } catch { $_.Exception.InnerException.Message }), menu: $(Menu (Item X))"
  Note "partitions: $((Get-Partition | % { "$($_.DiskNumber).$($_.PartitionNumber)=$($_.DriveLetter) $($_.Type)" }) -join ' / ')"; $m = Get-ItemProperty HKLM:\SYSTEM\MountedDevices; Note "mounted devices: $(($m.PSObject.Properties | ? Name -like '\DosDevices*' | % { "$($_.Name)=$(($_.Value | select -First 24 | % { '{0:x2}' -f $_ }) -join '')" }) -join ' / ')"; Note "volumes: $((Get-Volume | % { "$($_.DriveLetter) $($_.UniqueId) $($_.FileSystem) $($_.OperationalStatus)" }) -join ' / ')" }
function Lock($l) { (Item $l).InvokeVerb('extlukslock'); Start-Sleep 9 }
function Letters { @('DEFGHIJKLMNOPQRSTUVWXYZ'.ToCharArray() | ? { [R]::Target("${_}:") -match 'Ext2LuksVolume' }) }
function Names { $r = @{}; foreach ($l in Letters) { $r[$(try { [IO.DriveInfo]::new($l).VolumeLabel } catch { "$_" })] = "$l" }; $r }

# no answer 90 s later: Windows is stopped with a memory dump, that shows who waits
function Pull($n) { Note "=== $n"; On $n; if ($n -eq 'UW') { Unlock (Item X) 'premier-mot1' 30 }; check "$n unlocked" (Fs X) EXT4; if ((Fs X) -eq 'none') { Why; return }
  [K]::Maps = $false; $null = mkdir X:\acked, X:\storm2; [K]::Write([string[]]@('X:\acked'), 4); $t = [K]::StormLater('X:\storm2', 3, 15, 1000000); Start-Sleep 9; Note "PULL $n"; Start-Sleep 25
  $w = [K]::StopIn(90); $e = $t.Wait(30000); if ($w -or !$e) { Note "FAIL $n no answer after it was pulled out: $w, changes ended: $e"; Note ' MON nmi'; Start-Sleep 600 }
  Note "writers: $([K]::Stop())"; Note "ACKS $n.final $n $([K]::Counts(0))"; Note "changes: $($t.Result)"; check "$n nothing to read" (Fs X) none; check "$n no device left" (Letters) ''; [K]::Maps = $true }

All-Offline
if ((Get-Content C:\t\mode.txt) -eq 'pull') { Pull UW; Pull UP; Note "failed: $bad"; Note ' FIN'; exit }
# control: a letter given to a partition of type Linux that stays locked, then taken away, as On and Off of driver.ps1 do. Does it stay on the disk that is offline?
Note '=== control'; Online WL; try { Set-Partition -DiskNumber $k.Number -PartitionNumber 1 -NewDriveLetter Y -EA Stop } catch { Note "control: $_" }; Start-Sleep 2; Note "control: Y: '$([R]::Target('Y:'))', $((Get-Partition -DiskNumber $k.Number -PartitionNumber 1).DriveLetter)"
mountvol Y: /D; Note "control: once taken away '$([R]::Target('Y:'))'"; Offline; Note "control: once offline '$([R]::Target('Y:'))'"
# without LUKS, to compare
Note '=== PL'; On PL; Work PL X; Full PL X; Cuts PL @('PL') @('X'); Expected X; Off
foreach ($n in 'W1', 'W2', 'W3') { Note "=== $n"; On $n; $d = 'X'; check "$n locked" (Fs X) none; Unlock (Item X) 'premier-mot1' 30; Note "SHOT $n"; Start-Sleep 4; check "$n unlocked" (Fs X) $(if ($n -eq 'W3') { 'EXT3' } else { 'EXT4' }); if ((Fs X) -eq 'none') { Why; Off; continue }; check "$n files of Linux that differ" (Differ X) 0
  Work $n X; Full $n X; Cuts $n @($n) @('X'); check "$n random reads" ([R]::Storm('X:\linux\big\big.bin', 8, 15)) ok
  # locked just after a write that isn't on the disk yet
  Put X 'just before the lock.bin' 20000000; Expected X; Lock X; check "$n locked" (Fs X) none; Unlock (Item X) 'premier-mot1' 30; check "$n files that differ once unlocked again" (Wrong X) 0; check "$n files of Linux" (Differ X) 0
  # locked while a program writes
  if ($n -eq 'W1') { $null = mkdir X:\acked2; [K]::Write([string[]]@('X:\acked2'), 3); Start-Sleep 3; (Item X).InvokeVerb('extlukslock'); Start-Sleep 9; Note 'SHOT busy'; Start-Sleep 4; Note 'KEY y'; Start-Sleep 8; check 'locked while files are written' (Fs X) none; Note "writers: $([K]::Stop())" } ; Off }

# a damaged volume, repaired by Windows
Note '=== WD'; On WD; Unlock (Item X) 'premier-mot1' 30; check 'WD unlocked' (Fs X) EXT4; if ((Fs X) -eq 'none') { Why }; Go $sys\chkdsk.exe 'X:'; check 'WD chkdsk' $rc 3; Go $sys\chkdsk.exe 'X: /f'; check 'WD chkdsk /f' $rc 1; Go $sys\chkdsk.exe 'X:'; check 'WD chkdsk again' $rc 0; check 'WD still unlocked' (Fs X) EXT4; check 'WD files of Linux' (Differ X) 0; Work WD X 10; Expected X; Lock X; Off
# formatted by Windows once unlocked: still encrypted
Note '=== WF'; On WF; Unlock (Item X) 'premier-mot1' 30; check 'WF unlocked' (Fs X) EXT4; if ((Fs X) -eq 'none') { Why }; Go $sys\format.com 'X: /fs:ext4 /q /y /v:NEUF'; check 'WF format' $rc 0; check 'WF file system' (Fs X) EXT4; check 'WF empty' ([IO.File]::Exists('X:\linux\n 1')) False; Work WF X 15; Go $sys\chkdsk.exe 'X:'; check 'WF chkdsk' $rc 0; Expected X; Lock X; check 'WF locked' (Fs X) none; Off
# TRIM, only if the volume allows it
foreach ($n in 'SSDT', 'SSDN') { Note "=== $n"; On $n; Unlock (Item X) 'premier-mot1' 30; check "$n unlocked" (Fs X) EXT4; if ((Fs X) -eq 'none') { Why; Off; continue }; Work $n X 10; [IO.File]::WriteAllBytes('X:\trim.bin', (Bytes 400000000)); Write-VolumeCache X -EA 0; Start-Sleep 3; [IO.File]::Delete('X:\trim.bin'); Write-VolumeCache X -EA 0; Start-Sleep 15; Note "defrag: $((defrag X: /L 2>&1) -join ' / ')"; check "$n files after TRIM" (Wrong X) 0; check "$n files of Linux" (Differ X) 0; Expected X; Lock X; Off }

# LVM: two volumes at once, one of them in two pieces
Note '=== WL'; Online WL; Unlock (Pc) 'premier-mot1' 40; Note 'SHOT WL'; Start-Sleep 4; $at = Names; check 'WL volumes' (($at.Keys | sort) -join ' ') 'home root'; $r = $at['root']; $h = $at['home']
foreach ($n in 'root', 'home') { check "$n files of Linux" (Differ $at[$n]) 0; Work $n $at[$n] 25 }; Full root $r; Cuts WL @('root', 'home') @($r, $h); foreach ($n in 'root', 'home') { Go $sys\chkdsk.exe "$($at[$n]):"; check "$n chkdsk" $rc 0 }
Put $r 'just before the lock.bin' 20000000; Expected $r; Expected $h; Lock $h; check 'WL locked' (Letters) ''; $a1 = $all[$r]; $a2 = $all[$h]; Unlock (Pc) 'premier-mot1' 40; $at = Names; check 'WL unlocked again' $at.Count 2; $all["$($at['root'])"] = $a1; $all["$($at['home'])"] = $a2; foreach ($n in 'root', 'home') { check "$n files that differ once unlocked again" (Wrong $at[$n]) 0 }; Lock $at['root']; Offline
# hibernated: read-only
Note '=== WH'; Online WH; Unlock (Pc) 'premier-mot1' 40; Note 'SHOT WH hibernated'; Start-Sleep 4; Note 'KEY ret'; Start-Sleep 3; $at = Names; check 'WH volumes' $at.Count 2; $l = $at['root']; check 'WH files of Linux' (Differ $l) 0; check 'WH create' (Try-It { [IO.File]::WriteAllText("${l}:\new.txt", 'x') }) 19; check 'WH direct write' ([R]::Write("\\.\${l}:")) refused; Lock $l; Offline

# pulled out while files are written, with LUKS and without (only these two if the mode is pull)
Pull UW; Pull UP
# with the service of the letters, then without the programs
Note '=== service'; Run net.exe 'start Ext2Srv'; On W1; Unlock (Item X) 'premier-mot1' 30; check 'service: unlocked' (Fs X) EXT4; check 'service: files of Linux' (Differ X) 0; Lock X; check 'service: locked' (Fs X) none; Off
Remove-Programs; check 'entries removed' (Test-Path $menuKeys) False
check 'driver alive' (Test-Path C:\t\go.ps1) True; Note "failed: $bad"; Note ' FIN'
