. C:\t\note.ps1; . C:\t\driver.ps1
trap { Note "ERROR $_ line $($_.InvocationInfo.ScriptLineNumber)"; continue }
$sys = 'C:\Windows\System32'; $dll = Test-Path C:\t\uext.dll
if ($dll) { foreach ($n in 'uext2', 'uext3', 'uext4', 'uraw') { Copy-Item C:\t\uext.dll "$sys\$n.dll" }; Copy-Item C:\t\e2fsck.exe $sys }
Start-Ext2Fsd; "`r`nY`r`n" | Set-Content C:\t\yes.txt
function Dirty($l) { $o = (fsutil dirty query "${l}:") -join ' '; if ($o -match 'is NOT Dirty') { 'clean' } elseif ($o -match 'is Dirty') { 'DIRTY' } else { $o } }
function Go($a) { $o = & $sys\cmd.exe /c "`"$sys\chkdsk.exe`" $a < C:\t\yes.txt 2>&1"; $r = $LASTEXITCODE; $o | ? { $_ } | Select-Object -Last 5 | % { Note "   | $_" }; Note "chkdsk $a : $r" }
$list = 'OLD12', 'OLD11', 'OLD10', 'OLD90', 'OLDLVM', 'OLDLUKS1', 'OLDLUKS2', 'STR10', 'MIR10', 'MIR90', 'MIRLIVE', 'NEW12', 'NEW10', 'NEW90', 'ONEGRP'
# the versions without the check: the mirrors first, a blue screen ends the test
if ((Get-Content C:\t\mode.txt).Trim() -eq 'mirror') { $list = 'MIR10', 'MIR90', 'MIRLIVE', 'STR10', 'OLD90', 'OLD10', 'OLDLUKS1' }
foreach ($n in $list) {
  if ($n -eq 'ONEGRP' -and !$dll) { continue }   # blue screen without the fix of PR 114
  $e = if ($n -like 'OLD*' -or $n -eq 'STR10') { 'not mounted' } elseif ($n -like 'MIR*') { 'read only' } elseif ($n -like 'NEW*') { 'written' } else { 'not mounted' }
  On $n; try { $f = [IO.DriveInfo]::new('X').DriveFormat } catch { $f = '' }
  if ($f -notmatch '^EXT') { $g = 'not mounted' } else { $s = 'and copied'; $c = 0; foreach ($i in 1..40) { try { if ([IO.File]::ReadAllBytes("X:\f$i").Length -eq $i * 900) { $c++ } } catch { } }
    try { [IO.File]::WriteAllText('X:\new.txt', 'written by Windows'); $g = 'written' } catch { $g = 'read only'; Note "$($_.Exception.InnerException.Message)" }; Note "$n $f, $c files read" ; if ($n -match '^(MIR|NEW)') { check "$n files" $c 40 } }
  check "$n" $g $e; $d = Dirty X; if ($g -ne 'not mounted') { check "$n state" $d clean } else { Note "$n state: $d" }
  if ($dll -and $n -notlike 'NEW*') { Go 'X:'; Go 'X: /f' }; Off }
Get-WinEvent -FilterHashtable @{ LogName = 'System'; Id = 55 } -EA 0 | ? ProviderName -eq 'Ext2Fsd' | % { Note "EVENT 55 $($_.ProviderName)"; $bad++ }
Note "failed: $bad"; Note ' FIN'
