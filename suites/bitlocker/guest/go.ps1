. C:\t\note.ps1
trap { Note "ERROR $_ line $($_.InvocationInfo.ScriptLineNumber)"; continue }
. C:\t\driver.ps1; Start-Ext2Fsd; $sys = 'C:\Windows\System32'
Add-Type -TypeDefinition (Get-Content -Raw C:\t\raw.cs)
foreach ($v in 'ext2', 'ext3', 'ext4') { Copy-Item C:\t\uext.dll "$sys\u$v.dll" }
"`r`nY`r`n" | Set-Content C:\t\yes.txt
$pw = ConvertTo-SecureString 'Test-1234-abcd' -AsPlainText -Force
function Fmt($a) { $o = & $sys\cmd.exe /c "$sys\format.com X: $a < C:\t\yes.txt 2>&1"; $script:rc = $LASTEXITCODE; $o | ? { $_.Trim() } | Select -Last 4 | % { Note "   | $(($_ -split "`r")[-1])" } }
function Hash($f) { $m = [Security.Cryptography.SHA256]::Create(); $s = [IO.File]::OpenRead($f); try { [BitConverter]::ToString($m.ComputeHash($s)).Replace('-', '') } finally { $s.Dispose() } }
function Relock { Write-VolumeCache X -EA 0; Lock-BitLocker X: -ForceDismount -EA Stop | Out-Null; Start-Sleep 1; Note "lock: $((Get-BitLockerVolume X:).LockStatus)" }
Add-Type -TypeDefinition @'
using System; using System.Runtime.InteropServices;
public static class Uext4 {
  [StructLayout(LayoutKind.Sequential)] public struct DString { public IntPtr Table, Reserved, Text; }
  [DllImport("uext4.dll", SetLastError = true)] static extern bool FormatEx(ref DString v, IntPtr m, IntPtr o, uint t);
  public static int Format(string volume) { DString d = new DString(); d.Text = Marshal.StringToHGlobalUni(volume); return FormatEx(ref d, IntPtr.Zero, IntPtr.Zero, 0) ? 0 : Marshal.GetLastWin32Error(); } }
'@
function Zones($n) { $w = New-Object IO.StringWriter; $old = [Console]::Out; [Console]::SetOut($w); $p = Get-Partition -DiskNumber $k.Number -PartitionNumber 1
  try { $d = [Raw]::new("\\.\PhysicalDrive$($k.Number)", $false); $s = $d.Read($p.Offset, 4096); $d.Dispose()
    $v = [Raw]::new('\\.\X:', $true); $v.LockDismount() | Out-Null; $v.Ctl(0x90083, $null) | Out-Null; $v.Scan(0xAA); $v.Scan(0); $len = $v.Length(); $v.Dispose() } finally { [Console]::SetOut($old) }
  Note "$n first sector '$([Text.Encoding]::ASCII.GetString($s, 3, 8))' partition $($p.Size) volume $len, at 160 $([Guid]::new([byte[]]$s[160..175])) at 424 $([Guid]::new([byte[]]$s[424..439]))"
  $w.ToString() -split "`r`n" | ? { $_ } | % { Note "$n refuses $_" } }
$list = if (Test-Path C:\t\control.txt) { @(,@('B1', 'NTFS', 'XtsAes128', 'ext4', '/q')) } else {
  @('B1', 'NTFS', 'XtsAes128', 'ext4', '/q'), @('B2', 'NTFS', 'Aes256', 'ext2', ''), @('B3', 'NTFS', 'XtsAes256', 'ext3', '/q'), @('B4', 'exFAT', 'XtsAes128', 'ext4', '/q'), @('B5', 'FAT32', 'Aes128', 'ext3', '/q'), @('K4', 'NTFS', 'XtsAes128', 'ext4', '/q'), @('T1', 'FAT32', 'XtsAes128', 'ext4', '/q'), @('T2', 'exFAT', 'Aes128', 'ext4', '/q') }
if (Test-Path C:\t\control.txt) { $list = @(,@('B1', 'NTFS', 'XtsAes128', 'ext4', '/q')) }
foreach ($c in $list) { $n = $c[0]; try { On $n
  Fmt "/fs:$($c[1]) /q /y"; check "$n $($c[1]) first" $rc 0
  Enable-BitLocker X: -EncryptionMethod $c[2] -PasswordProtector -Password $pw -UsedSpaceOnly -WarningAction SilentlyContinue -EA Stop | Out-Null
  foreach ($t in 1..120) { Start-Sleep 1; $v = Get-BitLockerVolume X:; if ($v.VolumeStatus -ne 'EncryptionInProgress') { break } }
  Note "$n $($v.VolumeStatus) $($v.EncryptionMethod) $($v.LockStatus)"
  Zones $n
  Fmt "/fs:$($c[3]) $($c[4]) /y /v:LBL$n"; check "$n format $($c[3]) $($c[4])" $rc 0
  $i = [IO.DriveInfo]::new('X'); check "$n seen by Windows" "$($i.DriveFormat) $($i.VolumeLabel)" "$($c[3].ToUpper()) LBL$n"
  # fill the volume
  mkdir X:\d | Out-Null; $r = New-Object Random 7; $h = @{}; $k = 0
  $b = New-Object byte[] 8000000
  while ($i.AvailableFreeSpace -gt 9000000 -and $k -lt 1000) { $r.NextBytes($b); $f = "X:\d\f$k"; try { [IO.File]::WriteAllBytes($f, $b) } catch { Note "$n f$k : $($_.Exception.InnerException.Message)"; Remove-Item $f -EA 0; break }; $m = [Security.Cryptography.SHA256]::Create(); $h[$f] = [BitConverter]::ToString($m.ComputeHash($b)).Replace('-', ''); $k++ }
  foreach ($j in 1..100) { $f = "X:\d\s$j"; [IO.File]::WriteAllText($f, "small $j"); $h[$f] = Hash $f }
  Note "$n $($h.Count) files, free $($i.AvailableFreeSpace)"
  Relock; Unlock-BitLocker X: -Password $pw -EA Stop | Out-Null; Start-Sleep 2
  check "$n after locking" ([IO.DriveInfo]::new('X').DriveFormat) $c[3].ToUpper()
  $wrong = 0; foreach ($f in $h.Keys) { $g = try { Hash $f } catch { "$_" }; if ($g -ne $h[$f]) { $wrong++ } }
  if (Test-Path C:\t\control.txt) { Note "CONTROL $n damaged files: $wrong of $($h.Count)" } else { check "$n damaged files" $wrong 0 }
  # for the comparison in Linux
  ($h.Keys | sort | % { "$($h[$_].ToLower())  $($_.Substring(3).Replace('\', '/'))" }) -join "`n" | Set-Content C:\t\sums.txt; [IO.File]::WriteAllText('X:\sums', ([IO.File]::ReadAllText('C:\t\sums.txt').Trim() + "`n"))
  Relock
  if ($n -eq 'B1' -and !(Test-Path C:\t\control.txt)) { $e = [Uext4]::Format('\??\X:'); Note ('locked: uext4.dll returns 0x{0:X8}' -f $e); check 'locked volume refused' ($e -ne 0) True
    Unlock-BitLocker X: -Password $pw -EA Stop | Out-Null; Start-Sleep 2; $wrong = 0; foreach ($f in $h.Keys) { $g = try { Hash $f } catch { "$_" }; if ($g -ne $h[$f]) { $wrong++ } }; check 'locked volume unchanged, damaged files' $wrong 0; Relock }
  } catch { Note "ERROR $n $_ line $($_.InvocationInfo.ScriptLineNumber)"; $bad++ }
  try { Off } catch { Note "off: $_" } }
Note "failed: $bad"; Note ' FIN'
