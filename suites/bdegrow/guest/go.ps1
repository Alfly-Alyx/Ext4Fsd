. C:\t\note.ps1
trap { Note "ERROR $_ line $($_.InvocationInfo.ScriptLineNumber)"; continue }
. C:\t\driver.ps1; . C:\t\vol.ps1; Start-Ext2Fsd; $sys = 'C:\Windows\System32'; $pw = ConvertTo-SecureString 'Test-1234-abcd' -AsPlainText -Force
Copy-Item C:\t\uext.dll "$sys\uext4.dll"; Copy-Item C:\t\vlog.sys "$sys\drivers"; sc.exe create vlog type= kernel start= demand binPath= "$sys\drivers\vlog.sys" | Out-Null; "`r`nY`r`n" | Set-Content C:\t\yes.txt
Add-Type -TypeDefinition @'
using System; using System.IO; using System.Text; using System.Collections.Generic; using System.ComponentModel; using System.Runtime.InteropServices; using Microsoft.Win32.SafeHandles;
public static class Uext { [StructLayout(LayoutKind.Sequential)] public struct DString { public IntPtr Table, Reserved, Text; }
  [StructLayout(LayoutKind.Sequential)] public struct Options { public ushort A, B; public uint Flags; public IntPtr Label; }
  [DllImport("uext4.dll", EntryPoint = "FormatEx", SetLastError = true)] static extern bool F4(ref DString v, IntPtr m, ref Options o, uint t);
  public static int Format(string volume, string label) { DString d = new DString(), l = new DString(); d.Text = Marshal.StringToHGlobalUni(volume); l.Text = Marshal.StringToHGlobalUni(label);
    IntPtr p = Marshal.AllocHGlobal(Marshal.SizeOf(typeof(DString))); Marshal.StructureToPtr(l, p, false); Options o = new Options(); o.Flags = 5; o.Label = p; return F4(ref d, IntPtr.Zero, ref o, 0) ? 0 : Marshal.GetLastWin32Error(); } }
public static class Flt { [DllImport("cfgmgr32", CharSet = CharSet.Unicode)] static extern int CM_Locate_DevNodeW(out int d, string id, int f);
  [DllImport("cfgmgr32", CharSet = CharSet.Unicode)] static extern int CM_Set_DevNode_Registry_PropertyW(int d, int p, byte[] b, int l, int f);
  public static string Set(string id, string name) { int d, r = CM_Locate_DevNodeW(out d, id, 0); if (r != 0) return "locate " + r; byte[] b = Encoding.Unicode.GetBytes(name + "\0\0"); return "set " + CM_Set_DevNode_Registry_PropertyW(d, 0x12, b, b.Length, 0); } }
public static class Rw { [DllImport("kernel32", SetLastError = true, CharSet = CharSet.Unicode)] static extern SafeFileHandle CreateFileW(string n, uint a, uint s, IntPtr p, uint c, uint f, IntPtr t);
  [DllImport("kernel32", SetLastError = true)] static extern bool DeviceIoControl(SafeFileHandle h, uint c, IntPtr i, int il, IntPtr o, int ol, out int n, IntPtr v);
  [DllImport("kernel32", SetLastError = true)] static extern bool SetFilePointerEx(SafeFileHandle h, long d, IntPtr n, uint m);
  [DllImport("kernel32", SetLastError = true)] static extern bool ReadFile(SafeFileHandle h, IntPtr b, int l, out int n, IntPtr o);
  [DllImport("kernel32", SetLastError = true)] static extern bool WriteFile(SafeFileHandle h, IntPtr b, int l, out int n, IntPtr o);
  [DllImport("kernel32")] static extern IntPtr VirtualAlloc(IntPtr a, IntPtr s, uint t, uint p); const int M = 1 << 20; static IntPtr buf = VirtualAlloc(IntPtr.Zero, (IntPtr)M, 0x3000, 4);
  public static byte[] Pattern() { byte[] b = new byte[M], m = Encoding.ASCII.GetBytes("THIS PAGE IS NOT ENCRYPTED......"); for (int i = 0; i < M; i++) b[i] = m[i & 31]; return b; }
  static string E(string w) { return w + ": " + new Win32Exception().Message; }
  // write the pattern in the volume, without the file system
  public static string Write(string n, long off, int mb) { using (var h = CreateFileW(n, 0xC0000000, 3, IntPtr.Zero, 3, 0x20000000, IntPtr.Zero)) { if (h.IsInvalid) return E("open"); int r, i; bool ok = false;
    for (i = 0; i < 25 && !ok; i++) { ok = DeviceIoControl(h, 0x90018, IntPtr.Zero, 0, IntPtr.Zero, 0, out r, IntPtr.Zero); if (!ok) System.Threading.Thread.Sleep(200); } if (!ok) return E("lock");
    DeviceIoControl(h, 0x90083, IntPtr.Zero, 0, IntPtr.Zero, 0, out r, IntPtr.Zero); Marshal.Copy(Pattern(), 0, buf, M);
    for (i = 0; i < mb; i++) { SetFilePointerEx(h, off + (long)i * M, IntPtr.Zero, 0); if (!WriteFile(h, buf, M, out r, IntPtr.Zero)) return E("write at " + (off + (long)i * M)); } return "ok"; } }
  // change the size of the partition while the volume is locked and dismounted
  public static string Grow(string n, long bytes) { using (var h = CreateFileW(n, 0xC0000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero)) { if (h.IsInvalid) return E("open"); int r, i; bool ok = false;
    for (i = 0; i < 25 && !ok; i++) { ok = DeviceIoControl(h, 0x90018, IntPtr.Zero, 0, IntPtr.Zero, 0, out r, IntPtr.Zero); if (!ok) System.Threading.Thread.Sleep(200); } if (!ok) return E("lock");
    if (!DeviceIoControl(h, 0x90020, IntPtr.Zero, 0, IntPtr.Zero, 0, out r, IntPtr.Zero)) return E("dismount");
    IntPtr b = Marshal.AllocHGlobal(16); Marshal.WriteInt64(b, 0, 1); Marshal.WriteInt64(b, 8, bytes); return DeviceIoControl(h, 0x7C0D0, b, 16, IntPtr.Zero, 0, out r, IntPtr.Zero) ? "ok, locked" : E("grow"); } }
  // pages of 4 KB with the pattern
  public static string Count(string n, long off, int mb) { using (var h = CreateFileW(n, 0x80000000, 3, IntPtr.Zero, 3, 0x20000000, IntPtr.Zero)) { if (h.IsInvalid) return E("open"); int r, c = 0, z = 0; byte[] b = new byte[M];
    for (int i = 0; i < mb; i++) { SetFilePointerEx(h, off + (long)i * M, IntPtr.Zero, 0); if (!ReadFile(h, buf, M, out r, IntPtr.Zero)) return E("read"); Marshal.Copy(buf, b, 0, r); for (int k = 0; k < r; k += 4096) { if (Encoding.ASCII.GetString(b, k, 9) == "THIS PAGE") c++; if (BitConverter.ToInt64(b, k) == 0 && BitConverter.ToInt64(b, k + 2048) == 0) z++; } } return c + " pages in clear, " + z + " with zeros, of " + mb * 256; } }
  public static byte[] Read(string n, long off, int len) { using (var h = CreateFileW(n, 0x80000000, 3, IntPtr.Zero, 3, 0x20000000, IntPtr.Zero)) { int r; SetFilePointerEx(h, off, IntPtr.Zero, 0); if (!ReadFile(h, buf, len, out r, IntPtr.Zero)) return null; byte[] b = new byte[r]; Marshal.Copy(buf, b, 0, r); return b; } } }
'@
function Phys { "\\.\PhysicalDrive$($k.Number)" }
function Part { Get-Partition -DiskNumber $k.Number -PartitionNumber 1 }
# what was asked since the last call: the same requests are written once, with their number
function Req($n) { try { $f = [IO.File]::Open('\\.\vlog', 'Open', 'Read', 'ReadWrite'); $b = New-Object byte[] 768000; $l = $f.Read($b, 0, $b.Length); $f.Dispose() } catch { Note "$n no log: $_"; return }
  $s = [ordered]@{}; for ($i = 0; $i + 96 -le $l; $i += 96) { $il = [math]::Min(32, [BitConverter]::ToInt32($b, $i + 8)); $ol = [math]::Min(32, [BitConverter]::ToInt32($b, $i + 12))
    $x = '{0,-15} {1:X8} in {2} [{3}] : {4:X8} out {5} [{6}]' -f [Text.Encoding]::ASCII.GetString($b, $i + 80, 16).Trim([char]0), [BitConverter]::ToUInt32($b, $i), [BitConverter]::ToInt32($b, $i + 8), $(if ($il) { [BitConverter]::ToString($b, $i + 16, $il).Replace('-', '') }), [BitConverter]::ToUInt32($b, $i + 4), [BitConverter]::ToInt32($b, $i + 12), $(if ($ol) { [BitConverter]::ToString($b, $i + 48, $ol).Replace('-', '') }); $s[$x] = 1 + $s[$x] }
  Note "$n requests: $($l / 96)"; $s.Keys | select -First 70 | % { Note "  REQ $n $($s[$_])x $_" } }
function State($n) { $v = Get-BitLockerVolume X: -EA 0; $p = Part; $d = Rw-Read $p.Offset; $a = 176, 184, 192 | % { [math]::Round([BitConverter]::ToInt64($d, $_)/$MB, 2) }
  Note "STATE $n : $($v.VolumeStatus) $($v.EncryptionPercentage) %, protection $($v.ProtectionStatus), $($v.LockStatus); partition $([math]::Round($p.Size/$MB)) MB, $(Sz); keys at $($a -join ' / ') MB; smallest size $(Small)" }
function Rw-Read($o) { [Rw]::Read((Phys), $o, 4096) }
function Small { $o = $null; $r = [Vol]::Ctl($dev, 0x564058, (New-Object byte[] 0), 8, [ref]$o); if ($r -eq 'ok') { "$([math]::Round([BitConverter]::ToInt64($o, 0)/$MB, 2)) MB" } else { $r } }
function Send($n, $c, $x) { $o = $null; Note "$n : $([Vol]::Ctl($dev, $c, $x, 0, [ref]$o))"; Start-Sleep 3 }
function Clear-Pages($n) { Write-VolumeCache X -EA 0; Start-Sleep 1; Note "DISK $n : $([Rw]::Count((Phys), (Part).Offset, [math]::Floor((Part).Size/$MB)))" }
# the added space must have what was written, read through the volume after it was locked
function Read-Back($n, $o, $mb) { $c = [Rw]::Count($dev, $o, $mb); check "$n added space read back" ($c -like "$($mb*256) pages*") True; Note "$n through the volume: $c" }
function Relock($n) { Write-VolumeCache X -EA 0; try { Lock-BitLocker X: -ForceDismount -EA Stop | Out-Null } catch { Note "$n lock: $_" }; Start-Sleep 2; Note "$n locked: $((Get-BitLockerVolume X:).LockStatus)"; try { Unlock-BitLocker X: -Password $pw -EA Stop | Out-Null } catch { Note "$n unlock: $_" }; Start-Sleep 2; State "$n, unlocked again"; check "$n files" (Files) 'all good' }
function Fill($n, $mb) { $b = [Rw]::Pattern(); $f = [IO.File]::Create("X:\$n"); try { foreach ($i in 1..$mb) { $f.Write($b, 0, $b.Length) } } catch { Note "$n : $_" }; $f.Dispose() }
function Dp($n, $c) { "select disk $($k.Number)", 'select partition 1', $c | Set-Content C:\t\dp.txt; Note "DISKPART $n : $((diskpart /s C:\t\dp.txt | ? { $_.Trim() } | select -Skip 5) -join ' | ')"; Start-Sleep 3 }
function Bde($a) { Note "manage-bde $a : $((manage-bde.exe $a.Split(' ') 2>&1 | ? { "$_".Trim() } | select -Skip 2) -join ' | ')" }
function Vols { (Get-PnpDevice -Class Volume -PresentOnly -EA 0).InstanceId }
function Start-Volume($n, $ext, $only) { $old = Vols; On $n; $id = Vols | ? { $_ -notin $old } | select -First 1; & $sys\cmd.exe /c "$sys\format.com X: /fs:ntfs /q /y < C:\t\yes.txt 2>&1" | Out-Null
  Note "$n filter on $id : $([Flt]::Set($id, 'vlog'))"; Set-Disk $k.Number -IsOffline $true; Start-Sleep 2; $old = Vols; On $n; $now = Vols | ? { $_ -notin $old } | select -First 1
  if ($now -ne $id) { Note "$n the volume is now $now : $([Flt]::Set($now, 'vlog'))"; Note "$(pnputil /restart-device $now)"; Start-Sleep 3 }; Req "$n attached"
  Enable-BitLocker X: -EncryptionMethod XtsAes128 -PasswordProtector -Password $pw -UsedSpaceOnly:$only -WarningAction SilentlyContinue -EA Stop | Out-Null
  foreach ($t in 1..180) { Start-Sleep 1; if ((Get-BitLockerVolume X:).VolumeStatus -ne 'EncryptionInProgress') { break } }
  if ($ext) { check "$n format" ([Uext]::Format('\??\X:', $n)) 0 }
  mkdir X:\d | Out-Null; $r = New-Object Random 7; $b = New-Object byte[] 1000000; foreach ($i in 1..30) { $r.NextBytes($b); [IO.File]::WriteAllBytes("X:\d\f$i", $b) }
  [IO.File]::WriteAllText('X:\all.md5', ((Get-ChildItem X:\d | % { "$((Get-FileHash -Algorithm MD5 $_.FullName).Hash.ToLower())  ./d/$($_.Name)" }) -join "`n") + "`n"); Write-VolumeCache X -EA 0; State "$n start"; Req "$n start" }
$l8 = { param($x) [BitConverter]::GetBytes([long]$x) }
Note '######## 1. NTFS, changed by diskpart'
Start-Volume N1 $false $true; Dp 'N1 extend' 'extend size=200'; Req 'N1 extend'; State 'N1 bigger'; Start-Sleep 20; State 'N1 bigger, 20 s later'; Fill full 400; Clear-Pages 'N1 full'; $h = (Get-FileHash -Algorithm MD5 X:\full).Hash; Relock 'N1 bigger, full'; check 'N1 big file' (Get-FileHash -Algorithm MD5 X:\full).Hash $h; Remove-Item X:\full; Relock 'N1 bigger'; Req 'N1 lock'
Dp 'N1 shrink' 'shrink desired=150 minimum=100'; Req 'N1 shrink'; State 'N1 smaller'; Relock 'N1 smaller'; Off
Note '######## 2. NTFS, the partition first and then the file system'
Start-Volume N2 $false $true; Note "N2 partition: $([Vol]::Grow($dev, 1, 200*$MB))"; Start-Sleep 3; Req 'N2 partition'; State 'N2 partition bigger'; Start-Sleep 20; State 'N2 partition bigger, 20 s later'
Note "N2 file system: $([Vol]::Extend($dev, [math]::Floor([Vol]::Len($dev)/512)))"; Start-Sleep 3; Req 'N2 file system'; State 'N2 file system bigger'; Fill full 400; Clear-Pages 'N2 full'; Remove-Item X:\full; Relock 'N2 bigger'; Off
# $early: write in the added space at once, before BitLocker has said anything about it
function Ext($n, $only, $mode, $locked, $early) {
  # what the driver of the study answers, see Ext2StudyMode
  New-ItemProperty HKLM:\SYSTEM\CurrentControlSet\Services\Ext2Fsd\Parameters ResizeStudy -Value $mode -PropertyType DWord -Force | Out-Null; Note "$n answers $mode"
  $chg = { param($x) if ($locked) { [Rw]::Grow($dev, $x) } else { [Vol]::Grow($dev, 1, $x) } }
  Start-Volume $n $true $only; Note "$n partition: $(& $chg (200*$MB))"; Start-Sleep 3; Req "$n partition"; State "$n partition bigger"; Start-Sleep 20; State "$n partition bigger, 20 s later"; Bde '-status X:'
  if ($early) { Note "$n pattern in the new space: $([Rw]::Write($dev, 310*$MB, 80))"; Clear-Pages "$n new space, first write" }
  Send "$n IOCTL_VOLUME_UPDATE_PROPERTIES" 0x560054 (New-Object byte[] 0); Req "$n update"; State "$n after update"; Bde '-resume X:'; Start-Sleep 20; State "$n after resume"; Req "$n resume"; Resume-BitLocker X: -EA 0 | Out-Null; Bde '-protectors -enable X:'
  foreach ($t in 1..60) { Start-Sleep 2; if ((Get-BitLockerVolume X:).VolumeStatus -notin 'EncryptionInProgress') { break } }; State "$n after encryption"; Clear-Pages "$n before a new write"
  if ($early) { Read-Back "$n, before the second write" (310*$MB) 80; Relock "$n early"; Read-Back "$n early" (310*$MB) 80 }
  Note "$n pattern in the new space: $([Rw]::Write($dev, 300*$MB, 199))"; Clear-Pages "$n new space, second write"; Relock "$n bigger"; Read-Back "$n bigger" (300*$MB) 199; Clear-Pages "$n after unlocking"
  Send "$n IOCTL_VOLUME_PREPARE_FOR_SHRINK 350 MB" 0x56C05C (& $l8 (350*$MB)); Req "$n prepare"; State "$n prepared"; Start-Sleep 10; State "$n prepared, 10 s later"
  Note "$n partition smaller: $(& $chg (-150*$MB))"; Start-Sleep 3; Req "$n smaller"; State "$n smaller"; Relock "$n smaller"; Bde '-status X:'; Off }
# 128: the new space is in the bitmap, 512: the clusters of the volume, 1024: FSCTL_MARK_HANDLE
Note '######## 3. ext4, only the used space encrypted, all answers, written at once'; Ext E1 $true 1664 $true $true
Note '######## 4. the same, not written before BitLocker has finished'; Ext E2 $true 1664 $true $false
Note '######## 5. ext4, everything encrypted, all answers, not written before'; Ext E3 $false 1664 $true $false
Note '######## 6. ext4 with the present answers, the partition is changed while the volume is mounted'; Ext E4 $true 0 $false $false
Note "failed: $bad"; Note ' FIN'
