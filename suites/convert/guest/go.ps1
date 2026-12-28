. C:\t\common.ps1
$phase = [int](Get-Content C:\t\phase.txt); Note "phase $phase"; $pass = 'premier-mot1'
function Conv { $o = & C:\t\convert.exe @args 2>&1; $script:code = $LASTEXITCODE; Note "convert $($args[0]) $($args[1]): $code, $(($o | select -Last 2) -join ' / ')" }
function State($w, $e) { Conv state X:; check "$w state" $code $e }
if ($phase -eq 1) {
  On CB; check 'CB files that differ' (Differ X) 0; Conv encrypt X: $pass; check 'CB not smaller: refused' $code 10; Start-Sleep 2; check 'CB mounted again' (Fs X) EXT4; check 'CB files after it' (Differ X) 0; Set-Disk $k.Number -IsReadOnly $true; Off
  On CO; $f = [IO.File]::OpenRead('X:\big\big.bin'); Conv encrypt X: $pass; check 'CO open file: refused' $code 101; check 'CO files after it' (Differ X) 0; $f.Close(); Set-Disk $k.Number -IsReadOnly $true; Off
  On C1; check 'C1 files that differ' (Differ X) 0; State 'C1 before' 0; Conv encrypt X: $pass; check 'C1 encrypted' $code 0; State 'C1 after' 2; check 'C1 nothing mounted' (Fs X) none; Conv encrypt X: $pass; check 'C1 already encrypted: refused' $code 4; Off }
On C2
if ($phase -eq 1) { check 'C2 files that differ' (Differ X) 0 } else { State 'C2 begun' 1; check 'C2 nothing mounted' (Fs X) none; Conv encrypt X: 'faux'; check 'C2 wrong passphrase' $code 2 }
if ($phase -lt 3) { # stopped by the power cut
  $n = Get-Random -Minimum 5 -Maximum 40; Note "cut after $n parts"; $p = Start-Process C:\t\convert.exe "encrypt X: $pass" -RedirectStandardOutput C:\t\out.txt -PassThru -NoNewWindow
  for ($i = 0; $i -lt 6000; $i++) { $c = try { $s = [IO.File]::Open('C:\t\out.txt', 'Open', 'Read', 'ReadWrite'); $x = (New-Object IO.StreamReader $s).ReadToEnd(); $s.Close(); ($x -split "`n").Count - 1 } catch { 0 }; if ($c -ge $n -or $p.HasExited) { break }; Start-Sleep -Milliseconds 5 }
  Note "parts done $c, still running $(!$p.HasExited)"; Note 'the power is: CUT'; Start-Sleep 60; Note 'FAIL no power cut' }
Conv encrypt X: $pass; check 'C2 finished' $code 0; State 'C2 after' 2; Off
foreach ($d in 'C1', 'C2') { On $d; Unlock (Item X) $pass 25; Note "SHOT $d"; Start-Sleep 4; check "$d unlocked by the driver" (Fs X) EXT4; check "$d files that differ" (Differ X) 0; Off }
Note "failed: $bad"; Note ' FIN'
