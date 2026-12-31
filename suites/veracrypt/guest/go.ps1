. C:\t\note.ps1; . C:\t\driver.ps1
trap { Note "ERROR $_ line $($_.InvocationInfo.ScriptLineNumber)"; continue }
$sys = 'C:\Windows\System32'; $pw = 'ext-test-0123456789-abcdef'; $vc = 'C:\Program Files\VeraCrypt\VeraCrypt.exe'; $mode = (Get-Content C:\t\mode.txt).Trim(); $df = 'C:\t\Ext2Defrag.exe'
if ($mode -eq 'full') { foreach ($n in 'uext2', 'uext3', 'uext4', 'uraw') { Copy-Item C:\t\uext.dll "$sys\$n.dll" }; Copy-Item C:\t\e2fsck.exe $sys }
"`r`nY`r`n" | Set-Content C:\t\yes.txt
# runs a program, prints its last lines, the exit code is $rc
function Go($exe, $a, $t = 180) { $p = Start-Process $sys\cmd.exe "/c `"`"$exe`" $a < C:\t\yes.txt > C:\t\out.txt 2>&1`"" -PassThru -WindowStyle Hidden; $null = $p.Handle
  if (!$p.WaitForExit($t * 1000)) { Note "TIMEOUT $exe $a"; $script:rc = 'timeout'; return }; $script:rc = $p.ExitCode; Note "> $(Split-Path $exe -Leaf) $a : $rc"; (Get-Content C:\t\out.txt) -split "`r" | ? { $_.Trim() } | select -Last 9 | % { Note "   | $_" } }
$two = Test-Path C:\t\second
if (!$two) { $p = Start-Process msiexec '/i C:\t\VeraCrypt.msi /qn /norestart /l*v C:\t\msi.log ACCEPTLICENSE=YES' -PassThru; $null = $p.Handle; [void]$p.WaitForExit(300000); Note "VeraCrypt installed: $($p.ExitCode), $(Test-Path $vc)" }
Get-Process VeraCrypt -EA 0 | Stop-Process -Force
# options of the driver of VeraCrypt: 0x80 TRIM, 0x200 more requests of Windows ("defragmenter")
function VcDriver($f) { sc.exe stop veracrypt | Out-Null; Start-Sleep 2; New-ItemProperty HKLM:\SYSTEM\CurrentControlSet\Services\veracrypt VeraCryptConfig -Value $f -PropertyType DWord -Force | Out-Null; Note "VeraCrypt driver, options $('{0:x}' -f $f): $(sc.exe start veracrypt | Select-String STATE, FAILED)" }
Start-Ext2Fsd
function Vm($dev, $l, $o = '') { $p = Start-Process $vc "/q /s /v `"$dev`" /l $l /p $pw /pim 1 /hash sha512 $o" -PassThru; $null = $p.Handle; if (!$p.WaitForExit(120000)) { Note "TIMEOUT mount $dev"; Note 'SHOT mount'; Start-Sleep 5; $p.Kill(); return }; Start-Sleep 2
  $script:mounted = !$p.ExitCode; if ($p.ExitCode -or !(Test-Path "\\.\${l}:")) { Note "mount $dev : exit $($p.ExitCode)" } }
function Vd($l) { $t = Get-Date; $p = Start-Process $vc "/q /s /d $l" -PassThru; $null = $p.Handle; if (!$p.WaitForExit(120000)) { Note "TIMEOUT dismount $l"; Note 'SHOT dismount'; Start-Sleep 5; $p.Kill(); return }; check "dismount $l" $p.ExitCode 0; Note "   $([int]((Get-Date) - $t).TotalSeconds) s" }
function Fs($l) { try { [IO.DriveInfo]::new($l).DriveFormat } catch { "$_" } }
# files that are not as expected
function Differ($l, $list) { $n = 0; $c = 0; foreach ($x in [IO.File]::ReadAllLines("${l}:\$list")) { $h, $f = $x -split '  ', 2; $c++; try { $s = [IO.File]::OpenRead("${l}:\" + $f.Substring(2).Replace('/', '\')); $g = [BitConverter]::ToString($sha.ComputeHash($s)).Replace('-', '').ToLower(); $s.Close() } catch { $g = "$_" }; if ($g -ne $h) { $n++; if ($n -lt 4) { Note "   $f : $g" } } }; if (!$c) { 'no files' } else { $n } }
$sha = [Security.Cryptography.SHA256]::Create(); $rnd = [Random]::new(5)
function Bytes($n) { $b = [byte[]]::new($n); $rnd.NextBytes($b); , $b }
function Work($l) { $d = "${l}:\win"; if (Test-Path $d) { [IO.Directory]::Delete($d, $true) }; mkdir "$d\a\b" -Force | Out-Null
  for ($i = 0; $i -lt 60; $i++) { [IO.File]::WriteAllBytes("$d\n$i.bin", (Bytes ($i * 1777 + 1))) }
  [IO.File]::WriteAllBytes("$d\grand.bin", (Bytes 12000000)); [IO.File]::WriteAllText("$d\a\é $([char]0x4e2d) $([char]::ConvertFromUtf32(0x1F600)).txt", 'bonjour')
  for ($i = 0; $i -lt 60; $i += 3) { [IO.File]::Delete("$d\n$i.bin") }; for ($i = 1; $i -lt 60; $i += 3) { [IO.File]::Move("$d\n$i.bin", "$d\a\b\r$i.bin") }
  $s = [IO.File]::Open("$d\n2.bin", 'Append'); $s.Write((Bytes 50000), 0, 50000); $s.Close(); $s = [IO.File]::Open("$d\n5.bin", 'Open'); $s.SetLength(1000); $s.Close(); $s = [IO.File]::Open("$d\grand.bin", 'Open'); [void]$s.Seek(5000000, 0); $s.Write((Bytes 70000), 0, 70000); $s.Close()
  $o = foreach ($f in [IO.Directory]::GetFiles($d, '*', 'AllDirectories')) { $s = [IO.File]::OpenRead($f); $h = [BitConverter]::ToString($sha.ComputeHash($s)).Replace('-', '').ToLower(); $s.Close(); "$h  ./$($f.Substring(3).Replace('\', '/'))" }
  [IO.File]::WriteAllText("${l}:\wsums.txt", ($o -join "`n") + "`n", [Text.UTF8Encoding]::new($false)) }
function Dev($s) { $script:k = Get-Disk | ? { "$($_.SerialNumber)".Trim() -eq $s }; Set-Disk $k.Number -IsOffline $false; Set-Disk $k.Number -IsReadOnly $false; Start-Sleep 2; "\Device\Harddisk$($k.Number)\Partition1" }
# mount, read, write, dismount, mount again, read
function Cycle($name, $dev, $fs, $o = '') { Note "=== $name $dev $o"; Vm $dev V $o; check "$name file system" (Fs V) $fs; if ((Fs V) -ne $fs) { Vd V; return }
  check "$name files of Linux that differ" (Differ V sums.txt) 0; Work V; check "$name files of Windows that differ" (Differ V wsums.txt) 0; Vd V
  Vm $dev V $o; check "$name mounted again, files of Linux that differ" (Differ V sums.txt) 0; check "$name mounted again, files of Windows that differ" (Differ V wsums.txt) 0; Vd V }
function State($l) { Note "$l type $([IO.DriveInfo]::new($l).DriveType), free $([IO.DriveInfo]::new($l).AvailableFreeSpace)" }
# a big file is deleted: with TRIM allowed by VeraCrypt, the SSD must get its space back
function Big($n) { Note "=== $n, a big file is deleted"; Vm (Dev $n) V; [IO.File]::WriteAllBytes('V:\gros.bin', (Bytes 90000000)); Write-VolumeCache V; Start-Sleep 3; [IO.File]::Delete('V:\gros.bin'); Write-VolumeCache V; Start-Sleep 12; State V }
if ($two) { Note "second start, VeraCrypt driver with options $((Get-ItemProperty HKLM:\SYSTEM\CurrentControlSet\Services\veracrypt).VeraCryptConfig): $(sc.exe query veracrypt | Select-String STATE)" } else { VcDriver 0 }
$h = Dev HOST; Start-Sleep 3; $hl = (Get-Partition -DiskNumber $k.Number -PartitionNumber 1).DriveLetter; if (!$hl -or $hl -eq [char]0) { Set-Partition -DiskNumber $k.Number -PartitionNumber 1 -NewDriveLetter H; $hl = 'H' }; Note "container files on ${hl}:, $((dir "${hl}:\*.hc").Name -join ' ')"
if (!$two) {
foreach ($n in 'C4 EXT4', 'C3 EXT3', 'C2 EXT2') { $n, $f = $n.Split(' '); Cycle $n "${hl}:\$n.hc" $f }
foreach ($n in 'HDD EXT4', 'P3 EXT3', 'P2 EXT2') { $n, $f = $n.Split(' '); Cycle $n (Dev $n) $f }
Cycle 'C4 removable' "${hl}:\C4.hc" EXT4 '/m rm'
Note '=== read-only, journal not recovered'; Vm "${hl}:\RO.hc" V '/m ro'; check 'RO mounted by VeraCrypt' $mounted True; check 'RO file system' (Fs V) EXT4; Note "RO files that differ: $(Differ V sums.txt)"; try { [IO.File]::WriteAllText('V:\x.txt', 'x'); check 'RO write' 'possible' 'refused' } catch { Note "RO write: $_" }; Vd V
if ($mode -eq 'full') {
  foreach ($n in 'CBAD', 'PBAD') { Note "=== repair $n"; $d = if ($n -eq 'CBAD') { "${hl}:\CBAD.hc" } else { Dev PBAD }; Vm $d V; check "$n file system" (Fs V) EXT4; Go $sys\chkdsk.exe 'V:'; check "$n chkdsk" $rc 3; Go $sys\chkdsk.exe 'V: /f'; check "$n chkdsk /f" $rc 1; Go $sys\chkdsk.exe 'V:'; check "$n chkdsk again" $rc 0
    check "$n files of Linux that differ" (Differ V sums.txt) 0; Work V; Vd V }
  Note '=== format'; Vm "${hl}:\NEW.hc" V; Note "NEW before: $(Fs V)"; Go $sys\format.com 'V: /fs:ext4 /q /y /v:NEUF'; check 'NEW format' $rc 0; check 'NEW file system' (Fs V) EXT4; Work V; check 'NEW files that differ' (Differ V wsums.txt) 0; Go $sys\chkdsk.exe 'V:'; check 'NEW chkdsk' $rc 0; Vd V }
Cycle SSD0 (Dev SSD0) EXT4; Big SSD0
if (Test-Path $df) { Go $df 'V: /A'; check 'SSD0 analyze' $rc 0; Go $df 'V: /L'; Go $df 'V:'; Go $df '/AUTO' }; check 'SSD0 files that differ' (Differ V sums.txt) 0; Vd V
if (Test-Path $df) { Note '=== hard disk, defragmentation'; Vm (Dev HDD) V; Go $df 'V: /A'; Go $df '/AUTO'; Go $df 'V:' 600; check 'HDD defragmentation' $rc 0; Go $df 'V: /A'; check 'HDD files of Linux that differ' (Differ V sums.txt) 0; check 'HDD files of Windows that differ' (Differ V wsums.txt) 0; Vd V
  Note '=== two at the same time'; Vm (Dev SSD0) V; $a = Start-Process $df 'V: /D' -PassThru -WindowStyle Hidden; $null = $a.Handle; Start-Sleep -Milliseconds 300; $alive = !$a.HasExited; Go $df 'V: /D'; if ($alive) { check 'second one' $rc 1 } else { Note 'the first one was already finished' }; [void]$a.WaitForExit(300000); check 'first one' $a.ExitCode 0; check 'SSD0 files of Linux that differ' (Differ V sums.txt) 0; Vd V
  Note '=== container file, defragmentation and TRIM'; Vm "${hl}:\C4.hc" V; Go $df 'V: /A'; Go $df 'V: /D'; check 'C4 defragmentation' $rc 0; Go $df 'V: /L'; Go $df 'V:'; check 'C4 files that differ' (Differ V sums.txt) 0; Vd V }
# the driver of VeraCrypt can't be stopped after it was used
New-ItemProperty HKLM:\SYSTEM\CurrentControlSet\Services\veracrypt VeraCryptConfig -Value 0x280 -PropertyType DWord -Force | Out-Null; 'x' > C:\t\second; Note "failed: $bad, Windows starts again"
Get-Disk | ? { $_.Number } | % { Set-Disk $_.Number -IsOffline $true }; Start-Sleep 3; Restart-Computer -Force; exit }
Cycle SSD (Dev SSD) EXT4; Big SSD; if (Test-Path $df) { Go $df 'V: /L'; check 'SSD trim' $rc 0; Go $df 'V:'; check 'SSD best' $rc 0; Go $df '/AUTO' }; check 'SSD files of Linux that differ' (Differ V sums.txt) 0; Vd V
Vm (Dev SSD) V; check 'SSD mounted again, files of Linux that differ' (Differ V sums.txt) 0; check 'SSD mounted again, files of Windows that differ' (Differ V wsums.txt) 0; Vd V
if (Test-Path $df) { Note '=== hard disk, automatic, with more requests allowed by VeraCrypt'; Vm (Dev HDD) V; Go $df '/AUTO'; Vd V }
# still locked: nothing may be written there
foreach ($n in 'LOCK', 'LUKS') { Note "=== $n, locked"; [void](Dev $n); $l = (Get-Partition -DiskNumber $k.Number -PartitionNumber 1).DriveLetter; if (!$l -or $l -eq [char]0) { Set-Partition -DiskNumber $k.Number -PartitionNumber 1 -NewDriveLetter L; $l = 'L' }
  Note "$n letter $l, file system '$(Fs $l)'"; cmd /c "dir ${l}:\ 2>&1" | select -Last 1 | % { Note "   $_" }; if ($mode -eq 'full') { Go $sys\chkdsk.exe "${l}: /f"; if (Test-Path $df) { Go $df "${l}: /D"; Go $df "${l}: /L" } } }
# pulled out while files are written: SERIAL, then volume, letter and name of each one that is on it
function Pull($serial, $list) { Note "=== $serial pulled out while files are written"; Remove-Item C:\t\pulled, C:\t\ready-* -EA 0; $ps = foreach ($x in $list) { Vm $x[0] $x[1]; check "$($x[2]) mounted" $mounted True; Note "$($x[2]) file system $(Fs $x[1])"; $q = Start-Process powershell "-ExecutionPolicy Bypass -File C:\t\writer.ps1 $($x[1]) $($x[2])" -PassThru -WindowStyle Hidden; $null = $q.Handle; $q }
  for ($i = 0; $i -lt 60 -and @(dir C:\t\ready-* -EA 0).Count -lt $list.Count; $i++) { Start-Sleep 1 }; Start-Sleep 3; Note "PULL $serial"; Start-Sleep 5; 'x' > C:\t\pulled
  foreach ($q in $ps) { if (!$q.WaitForExit(120000)) { Note "TIMEOUT writer on $serial"; Note 'SHOT writer' } }; foreach ($x in $list) { if (Test-Path "C:\t\ack-$($x[2]).txt") { Get-Content "C:\t\ack-$($x[2]).txt" -Encoding UTF8 | % { Note $_ } }
    $q = Start-Process $vc "/q /s /f /d $($x[1])" -PassThru; $null = $q.Handle; if ($q.WaitForExit(60000)) { Note "$($x[2]) forced dismount: exit $($q.ExitCode)" } else { Note "TIMEOUT forced dismount $($x[2])"; Note 'SHOT dismount'; Start-Sleep 5; $q.Kill() } }
  Get-WinEvent -FilterHashtable @{ LogName = 'System'; StartTime = (Get-Date).AddMinutes(-4) } -EA 0 | ? { $_.Id -in 50, 55, 57, 140, 157 } | group ProviderName, Id | % { Note "   event $($_.Name): $($_.Count)" } }
Pull UEXT @(, @((Dev UEXT), 'V', 'UEXT')); Pull UNTFS @(, @((Dev UNTFS), 'V', 'UNTFS'))
[void](Dev UHOST); $ul = (Get-Partition -DiskNumber $k.Number -PartitionNumber 1).DriveLetter; if (!$ul -or $ul -eq [char]0) { Set-Partition -DiskNumber $k.Number -PartitionNumber 1 -NewDriveLetter U; $ul = 'U' }
Pull UHOST @(@("${ul}:\VE.hc", 'V', 'VE'), @("${ul}:\VN.hc", 'W', 'VN'))
Note 'SHOT end'; Start-Sleep 3
Get-Disk | ? { $_.Number } | % { Set-Disk $_.Number -IsOffline $true }; Start-Sleep 3; Note "failed: $bad"; Note ' FIN'
