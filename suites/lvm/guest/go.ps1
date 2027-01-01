. C:\t\note.ps1; . C:\t\driver.ps1
trap { Note "ERROR $_ line $($_.InvocationInfo.ScriptLineNumber)"; continue }
. C:\t\lib.ps1
$volumes = @{}; foreach ($x in Get-Content C:\t\VOLUMES.txt) { $n, $f, $h = $x -split ' '; $volumes[$n] = @{ fs = $f.ToUpper(); hash = $h } }
# letters of the logical volumes, and which one it is, from its label
function Letters { @('DEFGHIJKLMNOPQRSTUVWXYZ'.ToCharArray() | ? { [R]::Target("${_}:") -match 'Ext2LuksVolume' }) }
function Label($l) { try { [IO.DriveInfo]::new($l).VolumeLabel } catch { "$_" } }
function Names { $r = @{}; foreach ($l in Letters) { $r[(Label $l)] = $l }; $r }
# everything that can be done with the ext volumes $names of a disk that is unlocked
function Test-Volumes($d, $names) { $script:at = Names; Note "$d letters: $(($at.GetEnumerator() | % { "$($_.Key)=$($_.Value) $([R]::Target("$($_.Value):"))" }) -join ', ')"; check "$d volumes" (($at.Keys | sort) -join ' ') (($names | sort) -join ' ')
  foreach ($n in $names) { $l = $at[$n]; if (!$l) { continue }; $v = $volumes[$n]; check "$n file system" (Fs $l) $v.fs; check "$n files that differ" (Differ $l) 0; check "$n menu" (Menu (Item $l)) 'Lock'
    $h = [R]::Hash("\\.\${l}:", 3149824); check "$n whole volume read" $h.Length 64; Note "$n same as before it was mounted: $($h -eq $v.hash)"; check "$n random reads" ([R]::Storm("${l}:\big\big.bin", 8, 30)) ok
    [IO.File]::WriteAllText("${l}:\new.txt", $n); check "$n written" ([IO.File]::ReadAllText("${l}:\new.txt")) $n; [IO.File]::Delete("${l}:\new.txt"); check "$n deleted" ([IO.File]::Exists("${l}:\new.txt")) False } }
Note "language $([Globalization.CultureInfo]::CurrentUICulture.Name)"

# as Ubuntu installs it
All-Offline; Online V1; check 'V1 no volume yet' (Letters) ''; Unlock (Pc) 'premier-mot1' 40; Note 'SHOT V1'; Start-Sleep 4; Test-Volumes V1 @('ubuntu-lv'); $l = $at['ubuntu-lv']
Note "volumes of Windows: $((mountvol | ? { $_.Trim() }) -join ' / ')"; Note "chkdsk: $((cmd /c "chkdsk ${l}: 2>&1") -join ' / ')"; Note "fsutil: $((fsutil fsinfo volumeinfo "${l}:\" 2>&1) -join ' / ')"; Note "sectors: $((fsutil fsinfo sectorinfo "${l}:" 2>&1) -join ' / ')"
Note "dismount: $(fsutil volume dismount "${l}:" 2>&1)"; Start-Sleep 2; check 'files that differ after a dismount' (Differ $l) 0
$f = [IO.File]::OpenRead("${l}:\big\big.bin"); (Item $l).InvokeVerb('extlukslock'); Start-Sleep 9; Note 'SHOT busy'; Start-Sleep 4; Note 'KEY ret'; Start-Sleep 4; check 'not locked, a file is open' (Fs $l) EXT4; check 'still readable' (Differ $l) 0
(Item $l).InvokeVerb('extlukslock'); Start-Sleep 9; Note 'KEY y'; Start-Sleep 8; check 'locked anyway, no letter' (Letters) ''; check 'nothing to read' (Fs $l) none; $f.Position = 50000000; $e = try { $x = New-Object byte[] 65536; "read $($f.Read($x, 0, 65536))" } catch { 'refused' }; Note "open file after the lock: $e"; try { $f.Close() } catch { }
check 'V1 menu locked again' (Menu (Pc)) 'Unlock with ExtFS'; Offline; check 'offline once locked' (Get-Disk $k.Number).IsOffline True

# as Debian does, with a volume in two pieces
Online V2; Unlock (Pc) 'premier-mot1' 40; Note 'SHOT V2'; Start-Sleep 4; Test-Volumes V2 @('root', 'home', 'var')
$f = [IO.File]::OpenRead("$($at['home']):\big\big.bin"); (Item $at['root']).InvokeVerb('extlukslock'); Start-Sleep 9; Note 'KEY ret'; Start-Sleep 4; check 'a file of one volume is open, none is locked' (Letters).Count 3; foreach ($n in 'root', 'home', 'var') { check "$n still readable" (Differ $at[$n]) 0 }
$e = try { Set-Disk $k.Number -IsOffline $true -EA Stop; 'offline' } catch { 'refused' }; Note "disk offline while a file is open: $e, volumes left: $((Letters).Count)"; $f.Close(); Start-Sleep 2
if ((Letters).Count) { (Item $at['var']).InvokeVerb('extlukslock'); Start-Sleep 9 }; check 'all locked by one of them' (Letters) ''; Set-Disk $k.Number -IsOffline $false; Start-Sleep 4
for ($i = 1; $i -le 3; $i++) { Unlock (Pc) 'premier-mot1' 30; $at = Names; check "round $i volumes" $at.Count 3; if ($at.Count -eq 3) { check "round $i files" (Differ $at['root']) 0; (Item $at['home']).InvokeVerb('extlukslock'); Start-Sleep 9 }; check "round $i locked" (Letters) '' }
Unlock (Pc) 'premier-mot1' 30; check 'unlocked before the disk goes away' (Letters).Count 3; Offline; check 'disk offline, nothing open' (Get-Disk $k.Number).IsOffline True; check 'its volumes are gone' (Letters) ''; Online V2; check 'locked after it was away' (Letters) ''; check 'V2 menu' (Menu (Pc)) 'Unlock with ExtFS'; Offline

# one volume is also on a disk that isn't there
Online V3; Unlock (Pc) 'premier-mot1' 40; Note 'SHOT V3 skipped'; Start-Sleep 4; Note 'KEY ret'; Start-Sleep 3; Test-Volumes V3 @('here'); (Item $at['here']).InvokeVerb('extlukslock'); Start-Sleep 9; Offline
Online V4; Unlock (Pc) 'premier-mot1' 40; Note 'SHOT V4 nothing'; Start-Sleep 4; Note 'KEY ret'; Start-Sleep 3; check 'V4 no volume' (Letters) ''; check 'V4 still locked' (Menu (Pc)) 'Unlock with ExtFS'; Offline
Online V5; # the USB disk can't be offline: without a list, it's the only one
$m = [M]::List((Pc)); Note "menu: $m"; check 'LVM without LUKS: no entry' ($m -match 'ExtFS > ') False; check 'LVM without LUKS: no volume' (Letters) ''; Offline

# two at once, then a USB disk pulled out while it is read
Online V1; $a = $k; Unlock (Pc) 'premier-mot1' 40; Online UV; $t = Menu (Pc)
$v1 = (Names)['ubuntu-lv']; check 'V1 unlocked' ([bool]$v1) True; (Item $v1).InvokeVerb('extlukslock'); Start-Sleep 9; Set-Disk $a.Number -IsOffline $true; Start-Sleep 3
Unlock (Pc) 'premier-mot1' 40; Test-Volumes UV @('usb'); $l = $at['usb']
# the card is replaced by another one while the volume is written: first without a moment when there is none, then after 2 seconds without a card, as in a reader (QEMU can stop on this eject: last) (run.sh shows what is written on the new one)
foreach ($c in 'UX', 'UY') {
$w = Start-Job { param($l) $r = New-Object byte[] 1048576; (New-Object Random 1).NextBytes($r); $ok = 0; $no = ''; $end = (Get-Date).AddSeconds(40); while ((Get-Date) -lt $end) { try { $s = [IO.FileStream]::new("${l}:\card.bin", 'OpenOrCreate', 'Write', 'ReadWrite', 4096, 'WriteThrough'); for ($i = 0; $i -lt 50; $i++) { $s.Write($r, 0, $r.Length); $ok++ }; $s.Close() } catch { $no = "$_"; Start-Sleep -Milliseconds 300 } }; "written $ok times, last refusal: $no" } -ArgumentList $l
Start-Sleep 12; if ($c -eq 'UY') { Note ' MON eject -f dUV'; Start-Sleep 2 }; Note " MON change dUV /mnt/w/$c.raw raw"; Start-Sleep 35; Note "$c while the card was replaced: $($w | Wait-Job -Timeout 120 | Receive-Job)"; $w | Remove-Job -Force
check "$c other card: nothing of the volume" (Fs $l) none; check "$c other card: write" $(try { [IO.File]::WriteAllText("${l}:\other.txt", 'x'); 'written' } catch { 'refused' }) refused
Note 'MON change dUV /mnt/w/UV.raw raw'; Start-Sleep 10; Note "first card again: $(Fs $l), menu $(Menu (Pc))"; if ((Names)['usb']) { (Item (Names)['usb']).InvokeVerb('extlukslock'); Start-Sleep 9; Note 'KEY y'; Start-Sleep 8 }
Unlock (Pc) 'premier-mot1' 40; $at = Names; check 'first card unlocked again' ([bool]$at['usb']) True; $l = $at['usb']; check 'first card: files that differ' (Differ $l) 0 }
$f = [IO.File]::OpenRead("${l}:\big\big.bin"); $j = Start-Job { param($l) for ($i = 0; $i -lt 1000; $i++) { [IO.File]::ReadAllBytes("${l}:\big\big.bin").Length } } -ArgumentList $l; Start-Sleep 5
Note 'PULL UV'; Start-Sleep 25; check 'pulled out: no letter' (Letters) ''; check 'pulled out: nothing to read' (Fs $l) none; $e = try { $f.Position = 5000000; $x = New-Object byte[] 65536; "read $($f.Read($x, 0, 65536))" } catch { 'refused' }; Note "open file after it: $e"; try { $f.Close() } catch { }; $j | Stop-Job -PassThru | Remove-Job -Force
$k = $a; Set-Disk $a.Number -IsOffline $false; Start-Sleep 4; Unlock (Pc) 'premier-mot1' 40; Test-Volumes V1 @('ubuntu-lv'); (Item $at['ubuntu-lv']).InvokeVerb('extlukslock'); Start-Sleep 9; check 'last lock' (Letters) ''
Note "failed: $bad"; Note ' FIN'
