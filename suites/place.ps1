# dot-sourced by go.ps1, after dialogs.ps1 : puts the programs of C:\t in place for a test, and removes them. Only for the tests.
$placeDir = 'C:\Program Files\Ext2Fsd'; $menuKey = 'HKLM:\SOFTWARE\Classes\Drive\shell\Ext2Fsd.Check'; $chkKey = 'SOFTWARE\VolFormat\Checkers\ext2/ext3/ext4'
function Run($exe, $a) { $p = Start-Process $exe $a -PassThru; foreach ($i in 1..60) { if ($p.WaitForExit(1000)) { break }; Answer }; if (!$p.HasExited) { Note "TIMEOUT $exe $a" } }
function Inf($s) { Run C:\Windows\System32\rundll32.exe "setupapi.dll,InstallHinfSection $s 132 $placeDir\Ext2Fsd.inf" }
function Place-Programs {
  $s = 'C:\Windows\System32'; mkdir $placeDir -Force | Out-Null
  foreach ($f in 'Ext2Fsd.sys', 'Ext2Fsd.inf', 'Ext2Srv.exe', 'Ext2Mgr.exe', 'vcruntime140.dll', 'vcruntime140_1.dll', 'mfc140.dll') { Copy-Item C:\t\$f $placeDir -Force }
  foreach ($f in 'uext2', 'uext3', 'uext4') { Copy-Item C:\t\uext.dll "$s\$f.dll" -Force }; if (!(Test-Path $s\uraw.dll)) { Copy-Item C:\t\uext.dll $s\uraw.dll }
  Copy-Item C:\t\e2fsck.exe $s -Force; if (Test-Path C:\t\resize2fs.exe) { Copy-Item C:\t\resize2fs.exe $s -Force }; Inf DefaultInstall
  # the registry provider of PowerShell would split the name of this key at its slashes
  $k = [Microsoft.Win32.Registry]::LocalMachine.CreateSubKey($chkKey); $k.SetValue('Signatures', '1080:53EF+1100:00000000 1080:53EF+1100:01000000'); $k.SetValue('Library', "$s\uext4.dll"); $k.Close()
  New-Item "$menuKey\command" -Force | Out-Null; Set-Item $menuKey 'Check and repair (ext2, ext3, ext4)...'; Set-ItemProperty $menuKey Icon "$placeDir\Ext2Mgr.exe"; Set-Item "$menuKey\command" "`"$placeDir\Ext2Mgr.exe`" /check %1"
  Run "$placeDir\Ext2Srv.exe" /installasservice; Run net.exe 'start Ext2Fsd'; Run net.exe 'start Ext2Srv'
  if (Test-Path C:\t\extkey.dll) { Copy-Item C:\t\extkey.dll $placeDir -Force; Run $s\regsvr32.exe "/s `"$placeDir\extkey.dll`"" } }
function Remove-Programs {
  $s = 'C:\Windows\System32'; if (Test-Path $placeDir\extkey.dll) { Run $s\regsvr32.exe "/u /s `"$placeDir\extkey.dll`"" }; Run net.exe 'stop Ext2Srv'; Run "$placeDir\Ext2Srv.exe" /removeservice; Inf DefaultUninstall
  foreach ($f in 'uext2.dll', 'uext3.dll', 'uext4.dll', 'uraw.dll', 'e2fsck.exe', 'resize2fs.exe') { Remove-Item $s\$f -Force -EA 0 }
  [Microsoft.Win32.Registry]::LocalMachine.DeleteSubKeyTree($chkKey, $false); Remove-Item $menuKey -Recurse -Force -EA 0; Get-Process Ext2Mgr -EA 0 | Stop-Process -Force; Start-Sleep 2; Remove-Item $placeDir -Recurse -Force -EA 0 }
