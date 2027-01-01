# N1 N2 : the size is possible for "resize2fs -P", but not enough space is left for what has to be moved: resize2fs stops in the middle
foreach ($d in @('N1', 38), @('N2', 27)) { $n = $d[0]; On $n; check "$n files before" (Files) 'all good'; Chg "$n not enough space" $d[1] 1
  check "$n stopped in the middle" ([bool](Select-String -Path C:\t\o.txt -SimpleMatch 'there is not enough free space for it')) True; check "$n partition the same" (Psize) 60; check "$n files after" (Files) 'all good'
  Off; On $n; check "$n files after it was connected again" (Files) 'all good'; $e = 'done'; try { [IO.File]::WriteAllText('X:\w.txt', 'written after it') } catch { $e = "$_" }; check "$n new file" $e 'done'; Chg "$n bigger" 200 0; check "$n partition" (Psize) 200; check "$n files at the end" (Files) 'all good'; Off }
# did "defrag -c -h -o" wait for our volume, or only need more than five minutes for C:
On N1; foreach ($a in 'X: /H /O', 'C: /H /O', '-c -h -o') { $t = Get-Date; $p = Start-Process defrag.exe $a -PassThru -WindowStyle Hidden; $null = $p.Handle; if ($p.WaitForExit(1200000)) { Note "defrag $a : exit $($p.ExitCode), $([int]((Get-Date) - $t).TotalSeconds) s" } else { Note "TIMEOUT defrag $a"; $p.Kill() } }
check 'N1 files after the optimization' (Files) 'all good'; Off
Remove-Programs; Note "failed: $bad"; Note ' FIN'
