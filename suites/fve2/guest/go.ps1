. C:\t\note.ps1
trap { Note "ERROR $_ line $($_.InvocationInfo.ScriptLineNumber)"; continue }
. C:\t\driver.ps1; Start-Ext2Fsd; $sys = 'C:\Windows\System32'
Add-Type -TypeDefinition ((Get-Content -Raw C:\t\raw.cs) + ((Get-Content -Raw C:\t\ext.cs) -replace '(?m)^using.*$', '')).Replace('using System; using System.ComponentModel;', 'using System; using System.Collections.Generic; using System.ComponentModel;')
foreach ($v in 'ext2', 'ext3', 'ext4') { Copy-Item C:\t\uext.dll "$sys\u$v.dll" }
"`r`nY`r`n" | Set-Content C:\t\yes.txt
$pw = ConvertTo-SecureString 'Test-1234-abcd' -AsPlainText -Force; $svi = 'X:\System Volume Information'; $fve = "$svi\FVE2.{test}"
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
function Fmt($a) { $o = & $sys\cmd.exe /c "$sys\format.com X: $a < C:\t\yes.txt 2>&1"; $script:rc = $LASTEXITCODE; $o | ? { $_.Trim() } | Select -Last 3 | % { Note "   | $(($_ -split "`r")[-1])" } }
function Try1($block) { try { & $block | Out-Null; 'done' } catch { $e = $_.Exception; while ($e.InnerException) { $e = $e.InnerException }; '0x{0:X8}' -f $e.HResult } }
# can a file be made after the volume was mounted again ?
function Writable { Start-Sleep 2; $f = "X:\p$(Get-Random)"; $r = Try1 { [IO.File]::WriteAllText($f, 'x') }; if ($r -eq 'done') { 'yes' } else { Note "   refused: $r"; 'no' } }
function Edit($what) { Write-VolumeCache X -EA 0; $x = [Ext]::new('\\.\X:'); if ($x.Locked) { Note "lock error $($x.Locked)" }; try { & $what $x } finally { $x.Dispose() } }
foreach ($c in @('P1', 'ext4', ''), @('P2', 'ext2', ''), @('P3', 'ext3', '')) { $n = $c[0]; try { On $n
  Fmt '/fs:NTFS /q /y'
  Enable-BitLocker X: -EncryptionMethod XtsAes128 -PasswordProtector -Password $pw -UsedSpaceOnly -WarningAction SilentlyContinue -EA Stop | Out-Null
  foreach ($t in 1..120) { Start-Sleep 1; $v = Get-BitLockerVolume X:; if ($v.VolumeStatus -ne 'EncryptionInProgress') { break } }; Note "$n $($v.VolumeStatus)"
  check "$n format" ([Uext]::Format($c[1], '\??\X:', 'LBL', $true)) 0; check "$n still encrypted" (Get-BitLockerVolume X:).VolumeStatus FullyEncrypted; check "$n seen by Windows" ([IO.DriveInfo]::new('X').DriveFormat) $c[1].ToUpper()
  check "$n writable after format" (Writable) yes
  mkdir $svi -Force | Out-Null; [IO.File]::WriteAllBytes("$svi\FVE3", (New-Object byte[] 12345)); [IO.File]::Move("$svi\FVE3", $fve); [IO.File]::WriteAllText("$svi\other", 'x')
  Edit { param($x) $script:i = $x.Find(12345); Note "$n inode $i"; $script:zones = $x.Bad().Count; Note "$n $($x.Give($i))"; $script:good = $x.Get($i) }
  check "$n writable, areas in the file" (Writable) yes
  $len = (Get-Item -LiteralPath $fve -Force).Length; Note "$n length $len, $zones blocks"
  check "$n read" (Try1 { $s = [IO.File]::OpenRead($fve); $s.ReadByte(); $s.Dispose() }) done
  [IO.File]::WriteAllText('X:\b', 'b'); $no = '0x80070005'
  check "$n delete" (Try1 { [IO.File]::Delete($fve) }) $no
  check "$n write" (Try1 { [IO.File]::OpenWrite($fve).Dispose() }) $no
  check "$n append" (Try1 { [IO.File]::Open($fve, 'Append').Dispose() }) $no
  check "$n overwrite" (Try1 { [IO.File]::Create($fve).Dispose() }) $no
  check "$n truncate" (Try1 { [IO.File]::Open($fve, 'Truncate').Dispose() }) $no
  check "$n delete on close" (Try1 { (New-Object IO.FileStream $fve, 'Open', 'Read', 'Read,Delete', 4096, 'DeleteOnClose').Dispose() }) $no
  check "$n there after delete on close" (Test-Path -LiteralPath $fve) True
  check "$n delete on close, native" ([Ext]::Open($fve, [uint32]2147483648, 0x04000000)) 5
  check "$n delete access" ([Ext]::Open($fve, [uint32]65536, 0)) 5; check "$n maximum access" ([Ext]::Open($fve, [uint32]33554432, 0)) 5
  check "$n there" (Test-Path -LiteralPath $fve) True
  check "$n attributes" (Try1 { [IO.File]::SetAttributes($fve, 'ReadOnly') }) $no
  check "$n rename" (Try1 { [IO.File]::Move($fve, 'X:\a') }) $no
  check "$n replace" ([Ext]::Replace('X:\b', $fve)) 5; check "$n length after replace" (Get-Item -LiteralPath $fve -Force).Length $len
  check "$n hard link" ([Ext]::Link('X:\c', $fve)) 5
  check "$n rename the folder" (Try1 { [IO.Directory]::Move($svi, 'X:\d') }) $no
  cmd /c "rd /s /q `"$svi`"" 2>&1 | Out-Null; check "$n folder still there after rd /s" (Test-Path -LiteralPath $fve) True; check "$n length after all" (Get-Item -LiteralPath $fve -Force).Length $len
  [IO.File]::WriteAllText("$svi\other2", 'x'); check "$n other file of the folder deleted" (Try1 { [IO.File]::Delete("$svi\other2") }) done
  # fill the volume, lock it and read again
  $r = New-Object Random 3; $b = New-Object byte[] 8000000; $h = @{}; mkdir X:\f | Out-Null
  for ($j = 0; [IO.DriveInfo]::new('X').AvailableFreeSpace -gt 9000000 -and $j -lt 200; $j++) { $r.NextBytes($b); [IO.File]::WriteAllBytes("X:\f\$j", $b); $h["X:\f\$j"] = [BitConverter]::ToString([Security.Cryptography.SHA256]::Create().ComputeHash($b)).Replace('-', '') }
  Write-VolumeCache X -EA 0; Lock-BitLocker X: -ForceDismount -EA Stop | Out-Null; Unlock-BitLocker X: -Password $pw -EA Stop | Out-Null; Start-Sleep 2
  $wrong = 0; foreach ($f in $h.Keys) { if ((Get-FileHash $f -EA 0).Hash -ne $h[$f]) { $wrong++ } }; check "$n damaged files of $($h.Count)" $wrong 0; Remove-Item X:\f -Recurse
  check "$n writable after unlocking" (Writable) yes
  $bs = $len / $zones
  Edit { param($x) $x.Set($i, [Ext]::Size($good, -$bs)) }; check "$n writable, one block missing" (Writable) no
  Edit { param($x) $x.Set($i, $good) }; check "$n writable, all blocks again" (Writable) yes
  Edit { param($x) $x.Set($i, [Ext]::Links($good, 2)) }; check "$n writable, file with two names" (Writable) no
  Edit { param($x) $x.Set($i, $good) }; check "$n writable at the end" (Writable) yes
  } catch { Note "ERROR $n $_ line $($_.InvocationInfo.ScriptLineNumber)"; $bad++ }
  try { Off } catch { Note "off: $_" } }
# ordinary exFAT volumes, just used before they are formatted: exFAT must not write anything on top of the new file system when it leaves
foreach ($c in @('E1', 'ext4'), @('E2', 'ext4'), @('E3', 'ext2')) { $n = $c[0]; try { On $n
  Fmt '/fs:exFAT /q /y'; check "$n exFAT" ([IO.DriveInfo]::new('X').DriveFormat) exFAT
  mkdir X:\old | Out-Null; $b = New-Object byte[] 3000000; (New-Object Random 5).NextBytes($b); foreach ($j in 1..9) { [IO.File]::WriteAllBytes("X:\old\$j", $b) }
  Fmt "/fs:$($c[1]) /q /y /v:LBL"; check "$n format" $rc 0; check "$n seen by Windows" ([IO.DriveInfo]::new('X').DriveFormat) $c[1].ToUpper()
  [IO.File]::WriteAllBytes('X:\new', $b); $h = (Get-FileHash X:\new).Hash
  Off; Start-Sleep 3; On $n
  check "$n after a new start of the disk" ([IO.DriveInfo]::new('X').DriveFormat) $c[1].ToUpper(); check "$n file" (Get-FileHash X:\new -EA 0).Hash $h; check "$n old files" (Test-Path X:\old) False
  $d = [Raw]::new("\\.\PhysicalDrive$($k.Number)", $false); $s = $d.Read((Get-Partition -DiskNumber $k.Number -PartitionNumber 1).Offset, 4096); $d.Dispose(); check "$n exFAT in the first sector" ([Text.Encoding]::ASCII.GetString($s, 3, 5) -eq 'EXFAT') False
  } catch { Note "ERROR $n $_ line $($_.InvocationInfo.ScriptLineNumber)"; $bad++ }
  try { Off } catch { Note "off: $_" } }
Note "failed: $bad"; Note ' FIN'
