# writer.ps1 LETTER NAME : writes files until errors go on, C:\t\ack-NAME.txt says which ones Windows announced as written:
# "flush" were flushed (FlushFileBuffers) and closed, "close" only closed
param($l, $n)
$ok = @{ flush = @(); close = @() }; $err = @{ flush = 0; close = 0 }; $last = ''; $row = 0; $t = Get-Date; $after = @{ flush = 0; close = 0 }
for ($i = 0; ((Get-Date) - $t).TotalSeconds -lt 40 -and $row -lt 60; $i++) { $m = if ($i % 2) { 'close' } else { 'flush' }; $b = [byte[]]::new(50000); for ($j = 0; $j -lt 50000; $j += 500) { $b[$j] = $i -band 255; $b[$j + 1] = $i -shr 8; $b[$j + 2] = $j / 500; $b[$j + 3] = 77 }
  $pulled = Test-Path C:\t\pulled; $s = $null
  try { $s = [IO.File]::Create("${l}:\p$i.bin", 4096); $s.Write($b, 0, 50000); if ($m -eq 'flush') { $s.Flush($true) }; $s.Dispose(); $ok[$m] += $i; $row = 0; if ($pulled) { $after[$m]++ } } catch { $err[$m]++; $row++; $last = "$($_.Exception.InnerException.Message)"; try { if ($s) { $s.Dispose() } } catch {}; Start-Sleep -Milliseconds 100 }
  if (Test-Path "C:\t\ready-$n") {} elseif ($i -eq 20) { 'x' > "C:\t\ready-$n" } }
"ACK $n flush $($ok.flush -join ' ')", "ACK $n close $($ok.close -join ' ')", "$n written $($ok.flush.Count) flushed, $($ok.close.Count) only closed, of which begun more than 5 s after the removal $($after.flush) and $($after.close); errors $($err.flush) and $($err.close), last one: $last" | Set-Content "C:\t\ack-$n.txt" -Encoding UTF8
