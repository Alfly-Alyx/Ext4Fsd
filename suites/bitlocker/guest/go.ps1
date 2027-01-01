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
# format.com, diskpart and the Explorer remove BitLocker first; VolFormat calls the library directly, like this
Add-Type -TypeDefinition @'
using System; using System.Runtime.InteropServices;
public static class Uext {
  [StructLayout(LayoutKind.Sequential)] public struct DString { public IntPtr Table, Reserved, Text; }
  [StructLayout(LayoutKind.Sequential)] public struct Options { public ushort A, B; public uint Flags; public IntPtr Label; }
  [DllImport("uext2.dll", EntryPoint = "FormatEx", SetLastError = true)] static extern bool F2(ref DString v, IntPtr m, ref Options o, uint t);
  [DllImport("uext3.dll", EntryPoint = "FormatEx", SetLastError = true)] static extern bool F3(ref DString v, IntPtr m, ref Options o, uint t);
  [DllImport("uext4.dll", EntryPoint = "FormatEx", SetLastError = true)] static extern bool F4(ref DString v, IntPtr m, ref Options o, uint t);
  public static int Format(string fs, string volume, string label, bool quick) { DString d = new DString(), l = new DString(); d.Text = Marshal.StringToHGlobalUni(volume); l.Text = Marshal.StringToHGlobalUni(label);
    IntPtr p = Marshal.AllocHGlobal(Marshal.SizeOf(typeof(DString))); Marshal.StructureToPtr(l, p, false); Options o = new Options(); o.Flags = quick ? 5u : 4u; o.Label = p;
    bool ok = fs == "ext2" ? F2(ref d, IntPtr.Zero, ref o, 0) : fs == "ext3" ? F3(ref d, IntPtr.Zero, ref o, 0) : F4(ref d, IntPtr.Zero, ref o, 0); return ok ? 0 : Marshal.GetLastWin32Error(); } }
'@
function Zones($n) { [Raw]::Step = if ($n -eq 'K4') { 4096 } else { 512 }; $w = New-Object IO.StringWriter; $old = [Console]::Out; [Console]::SetOut($w); $p = Get-Partition -DiskNumber $k.Number -PartitionNumber 1
  try { $d = [Raw]::new("\\.\PhysicalDrive$($k.Number)", $false); $s = $d.Read($p.Offset, 4096); $d.Dispose()
    $v = [Raw]::new('\\.\X:', $true); $v.LockDismount() | Out-Null; $v.Ctl(0x90083, $null) | Out-Null; $v.Scan(0xAA); $v.Scan(0); $len = $v.Length(); $v.Dispose() } finally { [Console]::SetOut($old) }
  Note "$n first sector '$([Text.Encoding]::ASCII.GetString($s, 3, 8))' partition $($p.Size) volume $len, at 160 $([Guid]::new([byte[]]$s[160..175])) at 424 $([Guid]::new([byte[]]$s[424..439]))"
  $t = if ([Text.Encoding]::ASCII.GetString($s, 3, 8) -eq 'MSWIN4.1') { 440 } else { 176 }; $d = [Raw]::new("\\.\PhysicalDrive$($k.Number)", $false); $f = $d.Read($p.Offset + [BitConverter]::ToInt64($s, $t), 4096); $d.Dispose()
  Note "$n areas $((0, 8, 16 | % { [BitConverter]::ToInt64($s, $t + $_) }) -join ' '), start of the volume at $([BitConverter]::ToInt64($f, 56)), $([BitConverter]::ToUInt32($f, 28)) sectors"
  $w.ToString() -split "`r`n" | ? { $_ } | % { Note "$n refuses $_" } }
if (Test-Path C:\t\trim.txt) { . C:\t\trim.ps1; return }
$list = if (Test-Path C:\t\control.txt) { @(,@('B1', 'NTFS', 'XtsAes128', 'ext4', '/q')) } else {
  @('B1', 'NTFS', 'XtsAes128', 'ext4', '/q'), @('B3', 'NTFS', 'XtsAes256', 'ext3', '/q'), @('B4', 'exFAT', 'XtsAes128', 'ext4', '/q'), @('B5', 'FAT32', 'Aes128', 'ext3', '/q'), @('K4', 'NTFS', 'XtsAes128', 'ext4', '/q'), @('G1', 'exFAT', 'XtsAes128', 'ext4', '/q'), @('G3', 'exFAT', 'XtsAes128', 'ext3', '/q'), @('T1', 'FAT32', 'XtsAes128', 'ext4', '/q'), @('T2', 'exFAT', 'Aes128', 'ext4', '/q'), @('G2', 'FAT32', 'XtsAes128', 'ext2', ''), @('B2', 'NTFS', 'Aes256', 'ext2', '') }
if (Test-Path C:\t\defrag.txt) { $list = @('B1', 'NTFS', 'XtsAes128', 'ext4', '/q'), @('B3', 'NTFS', 'XtsAes256', 'ext4', '/q') }
if (Test-Path C:\t\control.txt) { $list = @(,@('B1', 'NTFS', 'XtsAes128', 'ext4', '/q')) }
if (Test-Path C:\t\only.txt) { $only = (Get-Content C:\t\only.txt) -split ' '; $list = @($list | ? { $_[0] -in $only }) }
foreach ($c in $list) { $n = $c[0]; try { On $n
  Fmt "/fs:$($c[1]) /q /y"; check "$n $($c[1]) first" $rc 0
  if ($n -like 'G*') { $w = Get-CimInstance -Namespace root\cimv2\Security\MicrosoftVolumeEncryption Win32_EncryptableVolume | ? DriveLetter -eq 'X:'
    Note ('To Go: prepare 0x{0:X8}' -f (Invoke-CimMethod -InputObject $w -MethodName PrepareVolume -Arguments @{ DiscoveryVolumeType = 'FAT32'; ForceEncryptionType = [uint32]0 }).ReturnValue)
    Note ('To Go: password 0x{0:X8}' -f (Invoke-CimMethod -InputObject $w -MethodName ProtectKeyWithPassphrase -Arguments @{ FriendlyName = 'x'; PassPhrase = 'Test-1234-abcd' }).ReturnValue)
    Note ('To Go: encrypt 0x{0:X8}' -f (Invoke-CimMethod -InputObject $w -MethodName Encrypt -Arguments @{ EncryptionMethod = [uint32]6; EncryptionFlags = [uint32]1 }).ReturnValue)
  } else { Enable-BitLocker X: -EncryptionMethod $c[2] -PasswordProtector -Password $pw -UsedSpaceOnly -WarningAction SilentlyContinue -EA Stop | Out-Null }
  foreach ($t in 1..120) { Start-Sleep 1; $v = Get-BitLockerVolume X:; if ($v.VolumeStatus -ne 'EncryptionInProgress') { break } }
  Note "$n $($v.VolumeStatus) $($v.EncryptionMethod) $($v.LockStatus)"
  if ($n -notlike 'T*') { Zones $n }
  check "$n format $($c[3]) $($c[4])" ([Uext]::Format($c[3], '\??\X:', "LBL$n", $c[4] -eq '/q')) 0
  check "$n still encrypted after the format" (Get-BitLockerVolume X:).VolumeStatus FullyEncrypted
  $i = [IO.DriveInfo]::new('X'); check "$n seen by Windows" "$($i.DriveFormat) $($i.VolumeLabel)" "$($c[3].ToUpper()) LBL$n"
  # fill the volume
  mkdir X:\d | Out-Null; $r = New-Object Random 7; $h = @{}; $cnt = 0
  $b = New-Object byte[] 8000000
  while ($i.AvailableFreeSpace -gt 9000000 -and $cnt -lt 1000) { $r.NextBytes($b); $f = "X:\d\f$cnt"; try { [IO.File]::WriteAllBytes($f, $b) } catch { Note "$n f$cnt : $($_.Exception.InnerException.Message)"; Remove-Item $f -EA 0; break }; $m = [Security.Cryptography.SHA256]::Create(); $h[$f] = [BitConverter]::ToString($m.ComputeHash($b)).Replace('-', ''); $cnt++ }
  foreach ($j in 1..100) { $f = "X:\d\s$j"; [IO.File]::WriteAllText($f, "small $j"); $h[$f] = Hash $f }
  Note "$n $($h.Count) files, free $($i.AvailableFreeSpace)"
  Get-ChildItem 'X:\System Volume Information' -Force -EA 0 | % { Note "$n System Volume Information: $($_.Name)" }
  if (Test-Path C:\t\defrag.txt) { foreach ($q in 0..($cnt - 1)) { if ($q % 3 -eq 1) { Remove-Item "X:\d\f$q"; $h.Remove("X:\d\f$q") } }
    # two files that grow in turns
    $r.NextBytes($b); $a1 = [IO.File]::Create('X:\d\g1'); $a2 = [IO.File]::Create('X:\d\g2'); foreach ($q in 0..399) { $a1.Write($b, $q * 20000, 20000); $a1.Flush($true); $a2.Write($b, $q * 20000, 20000); $a2.Flush($true) }; $a1.Dispose(); $a2.Dispose()
    foreach ($f in 'X:\d\g1', 'X:\d\g2') { $h[$f] = Hash $f }
    $o = & C:\t\Ext2Defrag.exe X: /D 2>&1; check "$n Ext2Defrag /D" $LASTEXITCODE 0; $o | Select -Last 12 | % { Note "   | $_" } }
  Relock; Unlock-BitLocker X: -Password $pw -EA Stop | Out-Null; Start-Sleep 2
  check "$n after locking" ([IO.DriveInfo]::new('X').DriveFormat) $c[3].ToUpper()
  $wrong = 0; foreach ($f in $h.Keys) { $g = try { Hash $f } catch { "$_" }; if ($g -ne $h[$f]) { $wrong++ } }
  if (Test-Path C:\t\control.txt) { Note "CONTROL $n damaged files: $wrong of $($h.Count)" } else { check "$n damaged files" $wrong 0 }
  # for the comparison in Linux
  ($h.Keys | sort | % { "$($h[$_].ToLower())  $($_.Substring(3).Replace('\', '/'))" }) -join "`n" | Set-Content C:\t\sums.txt; [IO.File]::WriteAllText('X:\sums', ([IO.File]::ReadAllText('C:\t\sums.txt').Trim() + "`n"))
  Relock
  if ($n -eq 'B1' -and !(Test-Path C:\t\control.txt)) { $e = [Uext]::Format('ext4', '\??\X:', 'x', $true); Note ('locked: uext4.dll returns 0x{0:X8}' -f $e); check 'locked volume refused' ($e -ne 0) True
    Unlock-BitLocker X: -Password $pw -EA Stop | Out-Null; Start-Sleep 2; $wrong = 0; foreach ($f in $h.Keys) { $g = try { Hash $f } catch { "$_" }; if ($g -ne $h[$f]) { $wrong++ } }; check 'locked volume unchanged, damaged files' $wrong 0; Relock }
  } catch { Note "ERROR $n $_ line $($_.InvocationInfo.ScriptLineNumber)"; $bad++ }
  try { Off } catch { Note "off: $_" }; Stuck }
Note "failed: $bad"; Note ' FIN'
