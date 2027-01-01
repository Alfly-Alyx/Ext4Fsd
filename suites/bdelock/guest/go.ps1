. C:\t\note.ps1
trap { Note "ERROR $_ line $($_.InvocationInfo.ScriptLineNumber)"; continue }
. C:\t\driver.ps1; Start-Ext2Fsd; $sys = 'C:\Windows\System32'; $pw = ConvertTo-SecureString 'Test-1234-abcd' -AsPlainText -Force
foreach ($v in 'ext3', 'ext4') { Copy-Item C:\t\uext.dll "$sys\u$v.dll" }
Add-Type -TypeDefinition @'
using System; using System.Runtime.InteropServices;
public static class Uext {
  [StructLayout(LayoutKind.Sequential)] public struct DString { public IntPtr Table, Reserved, Text; }
  [StructLayout(LayoutKind.Sequential)] public struct Options { public ushort A, B; public uint Flags; public IntPtr Label; }
  [DllImport("uext3.dll", EntryPoint = "FormatEx", SetLastError = true)] static extern bool F3(ref DString v, IntPtr m, ref Options o, uint t);
  [DllImport("uext4.dll", EntryPoint = "FormatEx", SetLastError = true)] static extern bool F4(ref DString v, IntPtr m, ref Options o, uint t);
  public static int Format(string fs, string label) { DString d = new DString(), l = new DString(); d.Text = Marshal.StringToHGlobalUni("\\??\\X:"); l.Text = Marshal.StringToHGlobalUni(label);
    IntPtr p = Marshal.AllocHGlobal(Marshal.SizeOf(typeof(DString))); Marshal.StructureToPtr(l, p, false); Options o = new Options(); o.Flags = 5; o.Label = p;
    return (fs == "ext3" ? F3(ref d, IntPtr.Zero, ref o, 0) : F4(ref d, IntPtr.Zero, ref o, 0)) ? 0 : Marshal.GetLastWin32Error(); } }
public static class Vol { [DllImport("kernel32", SetLastError = true, CharSet = CharSet.Unicode)] static extern IntPtr CreateFileW(string n, uint a, uint s, IntPtr p, uint c, uint f, IntPtr t);
  [DllImport("kernel32", SetLastError = true)] static extern bool DeviceIoControl(IntPtr h, uint c, IntPtr i, int il, IntPtr o, int ol, out int n, IntPtr v); [DllImport("kernel32")] static extern bool CloseHandle(IntPtr h);
  // the error of each request, sent with one handle of the volume
  public static string Try(params uint[] codes) { IntPtr h = CreateFileW("\\\\.\\X:", 0xC0000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero); if (h == (IntPtr)(-1)) return "open " + Marshal.GetLastWin32Error(); string s = ""; int n;
    foreach (uint c in codes) s += c.ToString("x") + "=" + (DeviceIoControl(h, c, IntPtr.Zero, 0, IntPtr.Zero, 0, out n, IntPtr.Zero) ? 0 : Marshal.GetLastWin32Error()) + " "; CloseHandle(h); return s; } }
'@
function Lock($w, $wait) { Note "$w : lock"; $t = Get-Date; $r = try { Lock-BitLocker X: -ForceDismount -EA Stop | Out-Null; 'done' } catch { "$_" }; $s = "$((Get-BitLockerVolume X:).LockStatus)"
  Note "$w : $r, $s, $([int]((Get-Date) - $t).TotalMilliseconds) ms"; $script:res += "$d $w : $r, $s"
  if ($r -ne 'done') { Start-Sleep 5; $r = try { Lock-BitLocker X: -ForceDismount -EA Stop | Out-Null; 'done' } catch { "$_" }; Note "$w : second time $r" } }
function Again($w) { foreach ($f in $open) { try { $f.Dispose() } catch { Note "close: $_" } }; $script:open = @(); try { Unlock-BitLocker X: -Password $pw -EA Stop | Out-Null } catch { Note "unlock: $_" }; Start-Sleep 2
  check "$d $w files" (@($sum.Keys | ? { (Get-FileHash "X:\$_" -EA 0).Hash -ne $sum[$_] }).Count) 0 }
function Put($n, $mb) { $b = New-Object byte[] ($mb * 1MB); $rnd.NextBytes($b); [IO.File]::WriteAllBytes("X:\$n", $b); $script:sum[$n] = [BitConverter]::ToString([Security.Cryptography.SHA256]::Create().ComputeHash($b)).Replace('-', '') }
$res = @(); $open = @(); $rnd = New-Object Random 7
foreach ($d in 'N1', 'L1', 'L2') { try { On $d; $sum = @{}; $fs = @{ N1 = 'ntfs'; L1 = 'ext4'; L2 = 'ext3' }[$d]
  Format-Volume -DriveLetter X -FileSystem NTFS -Force -Confirm:$false | Out-Null; Enable-BitLocker X: -EncryptionMethod XtsAes128 -PasswordProtector -Password $pw -WarningAction SilentlyContinue -EA Stop | Out-Null
  foreach ($t in 1..120) { Start-Sleep 1; if ((Get-BitLockerVolume X:).VolumeStatus -ne 'EncryptionInProgress') { break } }
  if ($fs -ne 'ntfs') { check "$d format" ([Uext]::Format($fs, $d)) 0; Start-Sleep 2 }; Note "$d $((Get-BitLockerVolume X:).VolumeStatus) $([IO.DriveInfo]::new('X').DriveFormat)"
  Put a 40; Write-VolumeCache X; Start-Sleep 5
  Lock 'nothing open'; Again 'nothing open'
  Start-Sleep 5; Lock 'just unlocked'; Again 'just unlocked'
  Put b 40; Lock 'not flushed'; Again 'not flushed'
  Write-VolumeCache X; Suspend-BitLocker X: -EA 0 | Out-Null; Resume-BitLocker X: -EA 0 | Out-Null; Lock 'suspended and resumed'; Again 'suspended and resumed'
  Note "$d $([Vol]::Try(0x90018, 0x9001C))"; Lock 'after a lock of another program'; Again 'after a lock of another program'
  $open = @([IO.File]::OpenRead('X:\a')); Lock 'file open to read'; Again 'file open to read'
  $f = [IO.File]::Open('X:\c', 'Create', 'ReadWrite', 'Read'); $f.Write((New-Object byte[] 1000000), 0, 1000000); $open = @($f); Lock 'file open to write'; Again 'file open to write'
  $open = @([IO.File]::OpenRead('X:\a')); Note "$d file open, one handle: $([Vol]::Try(0x90018, 0x90020, 0x90018, 0x9001C)) then another: $([Vol]::Try(0x90018, 0x9001C))"; Again 'dismounted by us'
  } catch { Note "FAIL $d : $_ line $($_.InvocationInfo.ScriptLineNumber)" }
  Off; Stuck }
$res | % { Note "RESULT $_" }; Note "failed: $bad"; Note ' FIN'
