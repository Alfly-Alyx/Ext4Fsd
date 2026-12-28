. C:\t\note.ps1; . C:\t\driver.ps1
trap { Note "ERROR $_ line $($_.InvocationInfo.ScriptLineNumber)"; continue }
. C:\t\lib.ps1
Note "language $([Globalization.CultureInfo]::CurrentUICulture.Name)"
check 'menu of C' (Menu (Item C)) ''; check 'menu of This PC without LUKS' (Menu (Pc)) ''

On L1; $l = 'X'; check 'L1 locked' (Fs X) none; check 'menu locked' (Menu (Item X)) 'Unlock with Ext2Fsd...'; check 'menu of This PC' (Menu (Pc)) 'Unlock with Ext2Fsd'; $whole = [R]::Length('\\.\X:')
(Item X).InvokeVerb('extluksunlock'); Start-Sleep 12; Note 'SHOT prompt'; Start-Sleep 4; Note 'KEY esc'; Start-Sleep 5; check 'cancelled' (Fs X) none
Unlock (Item X) 'faux-mot1' 25; Note 'SHOT wrong'; Start-Sleep 4; check 'wrong passphrase' (Fs X) none
Type-It 'premier-mot1'; Start-Sleep 20; Note 'SHOT unlocked'; Start-Sleep 4; check 'L1 unlocked' (Fs X) EXT4; check 'L1 files that differ' (Differ X) 0; check 'menu unlocked' (Menu (Item X)) 'Lock'
check 'L1 random reads' ([R]::Storm('X:\big\big.bin', 8, 60)) ok
check 'volume read directly' ([R]::Magic('\\.\X:')) 'ffffef53 0'; $len = [R]::Length('\\.\X:'); check 'length without the header' ($whole - $len) 2097152
foreach ($b in @{ w = 'create'; d = { [IO.File]::WriteAllText('X:\new.txt', 'x') } }, @{ w = 'change'; d = { [IO.File]::OpenWrite('X:\big\big.bin').Close() } }, @{ w = 'delete'; d = { [IO.File]::Delete('X:\big\big.bin') } }) { $e = try { & $b.d; 'done' } catch { 'refused' }; check "$($b.w) refused" $e refused }; check 'direct write' ([R]::Write('\\.\X:')) refused
Note "dismount: $(fsutil volume dismount X: 2>&1)"; Start-Sleep 2; check 'still unlocked after a dismount' (Fs X) EXT4; check 'files that differ after a dismount' (Differ X) 0
Note "chkdsk: $((cmd /c 'chkdsk X: 2>&1') -join ' / ')"; Note "defrag: $((defrag X: /L 2>&1) -join ' / ')"; check 'files after them' (Differ X) 0
$f = [IO.File]::OpenRead('X:\big\big.bin'); (Item X).InvokeVerb('extlukslock'); Start-Sleep 9; Note 'SHOT busy'; Start-Sleep 4; Note 'KEY ret'; Start-Sleep 4; check 'not locked, a file is open' (Fs X) EXT4
(Item X).InvokeVerb('extlukslock'); Start-Sleep 9; Note 'KEY y'; Start-Sleep 6; check 'locked anyway' (Fs X) none; $f.Position = 50000000; $e = try { $x = New-Object byte[] 65536; "read $($f.Read($x, 0, 65536))" } catch { 'refused' }; Note "open file after the lock: $e"; try { $f.Close() } catch { }
check 'menu locked again' (Menu (Item X)) 'Unlock with Ext2Fsd...'; Unlock (Item X) 'deux-mot2' 20; check 'second passphrase' (Differ X) 0
Off; On L1; check 'locked after the disk was away' (Fs X) none; Off

# partitions of Linux, without a letter, from This PC
foreach ($d in @('L2', 'premier-mot1', 'EXT4', 45), @('L3', 'deux-mot2', 'EXT3', 25)) { $n = $d[0]; Online $n; check "$n no letter" (Letter) ''; check "$n menu of This PC" (Menu (Pc)) 'Unlock with Ext2Fsd'
  Unlock (Pc) $d[1] $d[3]; Note "SHOT $n"; Start-Sleep 4; $l = Letter; if (!$l) { $l = 'DEFGHIJKLMNOPQRSTUVWYZ'.ToCharArray() | ? { [R]::Target("${_}:") -match 'HarddiskVolume' } | select -Last 1 }; Note "letter $l"; check "$n unlocked" (Fs $l) $d[2]; check "$n files that differ" (Differ $l) 0; check "$n random reads" ([R]::Storm("${l}:\big\big.bin", 8, 40)) ok
  check "$n menu" (Menu (Item $l)) 'Lock'; Note "items: $(($shell.NameSpace(17).Items() | % Path) -join ' ')"; (Item $l).InvokeVerb('extlukslock'); Start-Sleep 8; Note "SHOT $n locked"; Start-Sleep 3; check "$n no letter left" ([R]::Target("${l}:")) ''; check "$n locked" (Fs $l) none
  Unlock (Pc) $d[1] $d[3]; $l = 'DEFGHIJKLMNOPQRSTUVWYZ'.ToCharArray() | ? { [R]::Target("${_}:") -match 'HarddiskVolume' -and (Fs $_) -like 'EXT*' } | select -First 1; check "$n unlocked again" (Differ $l) 0; Offline; check "$n gone" (Fs $l) none; Online $n; check "$n locked after it was away" (Menu (Pc)) 'Unlock with Ext2Fsd'; Offline }

# what this driver doesn't read stays locked
Online LX; Unlock (Pc) 'premier-mot1' 25; Note 'SHOT content'; Start-Sleep 4; Note 'KEY ret'; Start-Sleep 3; check 'LX still locked' (Menu (Pc)) 'Unlock with Ext2Fsd'; Offline
Online LC; (Pc).InvokeVerb('extluksunlock'); Start-Sleep 10; Note 'SHOT cipher'; Start-Sleep 4; Note 'KEY ret'; Start-Sleep 3; check 'LC still locked' (Menu (Pc)) 'Unlock with Ext2Fsd'; Offline
# two at once, and the real menu
Online L2; Online L3; Note '=== the Explorer'; $null = Start-Process explorer 'shell:Desktop' -PassThru; Start-Sleep 10; $win = $shell.Windows() | select -Last 1; $win.Navigate('::{20D04FE0-3AEA-1069-A2D8-08002B30309D}'); Start-Sleep 5; Note 'SHOT computer'; Start-Sleep 3; try { $win.Quit() } catch { }
foreach ($d in 'L2', 'L3') { $k = Get-Disk | ? { "$($_.SerialNumber)".Trim() -eq $d }; Offline }
$p = Start-Process regsvr32 '/s /u C:\Windows\System32\extkey.dll' -PassThru -Wait; check 'unregistration' $p.ExitCode 0; check 'nothing left in the registry' (Test-Path 'Registry::HKLM\SOFTWARE\Classes\CLSID\{20D04FE0-3AEA-1069-A2D8-08002B30309D}\shellex\ContextMenuHandlers\Ext2Fsd') False
Note "failed: $bad"; Note ' FIN'
