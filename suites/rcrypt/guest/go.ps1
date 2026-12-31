. C:\t\note.ps1
trap { Note "ERROR $_ line $($_.InvocationInfo.ScriptLineNumber)"; continue }
. C:\t\driver.ps1; . C:\t\vol.ps1; Start-Ext2Fsd; $sys = 'C:\Windows\System32'; $pw = ConvertTo-SecureString 'Test-1234-abcd' -AsPlainText -Force
foreach ($v in 'ext2', 'ext3', 'ext4') { Copy-Item C:\t\uext.dll "$sys\u$v.dll" }; "`r`nY`r`n" | Set-Content C:\t\yes.txt
function Fmt($a) { $o = & $sys\cmd.exe /c "$sys\format.com X: $a < C:\t\yes.txt 2>&1"; $script:rc = $LASTEXITCODE; if ($rc) { $o | ? { $_.Trim() } | Select -Last 3 | % { Note "   | $(($_ -split "`r")[-1])" } } }
function Fill { $r = New-Object Random 7; $b = New-Object byte[] 5000000; mkdir X:\d | Out-Null; foreach ($i in 1..24) { $r.NextBytes($b); [IO.File]::WriteAllBytes("X:\d\b$i", $b) }; foreach ($i in 1..12) { Remove-Item "X:\d\b$i" }; foreach ($i in 1..50) { [IO.File]::WriteAllText("X:\d\s$i", "small $i") }
  $o = Get-ChildItem X:\d | % { "$((Get-FileHash -Algorithm MD5 $_.FullName).Hash.ToLower())  ./d/$($_.Name)" }; [IO.File]::WriteAllText('X:\all.md5', ($o -join "`n") + "`n"); Write-VolumeCache X -EA 0 }
function Crypt { Enable-BitLocker X: -EncryptionMethod XtsAes128 -PasswordProtector -Password $pw -UsedSpaceOnly -WarningAction SilentlyContinue -EA Stop | Out-Null; foreach ($t in 1..120) { Start-Sleep 1; $v = Get-BitLockerVolume X:; if ($v.VolumeStatus -ne 'EncryptionInProgress') { break } }; Note "BitLocker: $($v.VolumeStatus)" }
function Relock($n) { Write-VolumeCache X -EA 0; Lock-BitLocker X: -ForceDismount -EA Stop | Out-Null; Start-Sleep 2; try { Unlock-BitLocker X: -Password $pw -EA Stop | Out-Null } catch { Note "$n unlock: $_" }; Start-Sleep 2; Note "$n after a new unlock: $(Sz)"; check "$n files after a new unlock" (Files) 'all good' }
function Psize { [math]::Round((Get-Partition -DiskNumber $k.Number -PartitionNumber 1).Size/$MB) }
function Dp($what, $c) { "select disk $($k.Number)", 'select partition 1', $c | Set-Content C:\t\dp.txt; Note "DISKPART $what : $((diskpart /s C:\t\dp.txt | ? { $_.Trim() } | select -Skip 5) -join ' | ')"; Start-Sleep 2 }
Note '######## NTFS in BitLocker, with the programs of Windows'
On BN; Fmt '/fs:ntfs /q /y'; Crypt; Fill; Note (Sz); Dp extend 'extend size=200'; Note "partition $(Psize) MB, $(Sz)"; Relock 'BN bigger'; Dp shrink 'shrink desired=150 minimum=150'; Note "partition $(Psize) MB, $(Sz)"; Relock 'BN smaller'; Off
Note '######## ext4 in BitLocker, with our way'
# format.com removes BitLocker first: the library is called directly, like VolFormat does
Add-Type -TypeDefinition @'
using System; using System.Runtime.InteropServices;
public static class Uext { [StructLayout(LayoutKind.Sequential)] public struct DString { public IntPtr Table, Reserved, Text; }
  [StructLayout(LayoutKind.Sequential)] public struct Options { public ushort A, B; public uint Flags; public IntPtr Label; }
  [DllImport("uext4.dll", EntryPoint = "FormatEx", SetLastError = true)] static extern bool F4(ref DString v, IntPtr m, ref Options o, uint t);
  public static int Format(string volume, string label) { DString d = new DString(), l = new DString(); d.Text = Marshal.StringToHGlobalUni(volume); l.Text = Marshal.StringToHGlobalUni(label);
    IntPtr p = Marshal.AllocHGlobal(Marshal.SizeOf(typeof(DString))); Marshal.StructureToPtr(l, p, false); Options o = new Options(); o.Flags = 5; o.Label = p; return F4(ref d, IntPtr.Zero, ref o, 0) ? 0 : Marshal.GetLastWin32Error(); } }
'@
On BE; Fmt '/fs:ntfs /q /y'; Crypt; check 'BE format' ([Uext]::Format('\??\X:', 'BE')) 0; check 'BE still encrypted' (Get-BitLockerVolume X:).VolumeStatus FullyEncrypted; Fill; Note (Sz); check 'BE files' (Files) 'all good'
$r = [Vol]::Grow($dev, 1, 200*$MB); Note "BE grow the partition through the volume: $r, partition $(Psize) MB, $(Sz)"
if ((Psize) -eq 300) { $r = [Vol]::Grow("\\.\Harddisk$($k.Number)Partition1", 1, 200*$MB); Note "BE grow through the partition device: $r, partition $(Psize) MB" }
Relock 'BE partition bigger'; Tool 'BE e2fsck' e2fsck.exe '-f -y X:' 0, 1; Tool 'BE resize2fs, bigger' resize2fs.exe 'X:' 0; Note (Sz); Relock 'BE bigger'
try { [IO.File]::WriteAllBytes('X:\new.bin', (New-Object byte[] (250*$MB))); Write-VolumeCache X; check 'BE 250 MB file' (Get-Item X:\new.bin).Length (250*$MB); Remove-Item X:\new.bin } catch { Note "BE 250 MB file: $_" }
Tool 'BE e2fsck' e2fsck.exe '-f -y X:' 0, 1; Tool 'BE resize2fs, smaller' resize2fs.exe 'X: 200M' 0; Note (Sz); Relock 'BE filesystem smaller'
$r = [Vol]::Grow($dev, 1, -250*$MB); Note "BE make the partition smaller: $r, partition $(Psize) MB, $(Sz)"; Relock 'BE partition smaller'; try { [IO.File]::WriteAllText('X:\w.txt', 'w') } catch { Note "BE write: $_" }; Off
Note '######## LUKS, locked: only the partition'
foreach ($d in 'L1', 'L2') { On $d; $r = [Vol]::Grow($dev, 1, 200*$MB); Note "$d grow the partition: $r, partition $(Psize) MB"; Off }
On LW; Dp 'shrink, LUKS' 'shrink desired=100 minimum=100'; Note "LW partition $(Psize) MB"; Off
Note '######## VeraCrypt'
$vc = 'C:\Program Files\VeraCrypt\VeraCrypt.exe'; $vp = 'ext-test-0123456789-abcdef'
$p = Start-Process msiexec '/i C:\t\VeraCrypt.msi /qn /norestart ACCEPTLICENSE=YES' -PassThru; [void]$p.WaitForExit(300000); Note "VeraCrypt installed: $(Test-Path $vc)"; Get-Process VeraCrypt -EA 0 | Stop-Process -Force
function Vm($f) { $p = Start-Process $vc "/q /s /v `"$f`" /l V /p $vp /pim 1 /hash sha512" -PassThru; if (!$p.WaitForExit(120000)) { Note 'TIMEOUT mount'; Note 'SHOT mount'; $p.Kill() }; Start-Sleep 2; Note "V: $(Sz V)" }
function Vd { $p = Start-Process $vc '/q /s /d V' -PassThru; if (!$p.WaitForExit(120000)) { Note 'TIMEOUT dismount'; $p.Kill() }; Start-Sleep 1 }
On VP; mountvol X: /D; $f = "\Device\Harddisk$($k.Number)\Partition1"; $n = $k.Number; Vm $f; check 'VP files' (Files V) 'all good'
Note "VP grow through the VeraCrypt volume: $([Vol]::Grow('\\.\V:', 1, 100*$MB))"
Tool 'VP e2fsck' e2fsck.exe '-f -y V:' 0, 1; Tool 'VP resize2fs, smaller' resize2fs.exe 'V: 180M' 0; Note (Sz V); check 'VP files, smaller' (Files V) 'all good'; Vd; Vm $f; check 'VP files, smaller, mounted again' (Files V) 'all good'
Tool 'VP e2fsck' e2fsck.exe '-f -y V:' 0, 1; Tool 'VP resize2fs, bigger' resize2fs.exe 'V:' 0; Note (Sz V); check 'VP files, bigger' (Files V) 'all good'; Vd; Vm $f; check 'VP files, bigger, mounted again' (Files V) 'all good'; Vd; Set-Disk $n -IsOffline $true
# the container file is made bigger by VeraCryptExpander, which has only windows
Add-Type -TypeDefinition @'
using System; using System.Text; using System.Collections.Generic; using System.Runtime.InteropServices;
public static class Win { delegate bool EP(IntPtr h, IntPtr l); [DllImport("user32")] static extern bool EnumWindows(EP f, IntPtr l); [DllImport("user32")] static extern bool EnumChildWindows(IntPtr p, EP f, IntPtr l); [DllImport("user32")] static extern int GetWindowThreadProcessId(IntPtr h, out int p); [DllImport("user32")] static extern bool IsWindowVisible(IntPtr h); [DllImport("user32")] static extern bool IsWindowEnabled(IntPtr h);
 [DllImport("user32", CharSet=CharSet.Unicode)] static extern IntPtr SendMessageW(IntPtr h, uint m, IntPtr w, string l); [DllImport("user32", CharSet=CharSet.Unicode)] static extern IntPtr SendMessageW(IntPtr h, uint m, IntPtr w, StringBuilder l); [DllImport("user32")] static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l); [DllImport("user32")] public static extern IntPtr GetDlgItem(IntPtr h, int id);
 static string T(IntPtr h) { var b = new StringBuilder(500); SendMessageW(h, 13, (IntPtr)499, b); return b.ToString().Replace("\r", " ").Replace("\n", " "); }
 // the dialog of a process that can be used now
 public static IntPtr Top(int pid) { IntPtr r = IntPtr.Zero; EnumWindows((h, l) => { int p; GetWindowThreadProcessId(h, out p); if (p == pid && IsWindowVisible(h) && IsWindowEnabled(h) && T(h) != "") { r = h; return false; } return true; }, IntPtr.Zero); return r; }
 public static string Text(IntPtr h) { string s = T(h); EnumChildWindows(h, (k, l) => { string x = T(k); if (x != "" && IsWindowVisible(k)) s += " / " + x; return true; }, IntPtr.Zero); return s; }
 public static void Set(IntPtr h, int id, string s) { SendMessageW(GetDlgItem(h, id), 12, IntPtr.Zero, s); }
 public static void Press(IntPtr h, int id) { PostMessageW(h, 0x111, (IntPtr)id, GetDlgItem(h, id)); } }
'@
On HOST; Note "HOST $(dir X:\*.hc | % { "$($_.Name) $($_.Length/$MB) MB" })"
$p = Start-Process 'C:\Program Files\VeraCrypt\VeraCryptExpander.exe' -PassThru; Start-Sleep 8; $last = ''; $done = $run = $false
foreach ($i in 1..60) { $h = [Win]::Top($p.Id); if ($h -eq [IntPtr]::Zero) { Start-Sleep 2; continue }; $x = [Win]::Text($h); if ($x -ne $last) { Note "EXPANDER $($x.Substring(0, [math]::Min(500, $x.Length)))"; Note "SHOT expander$i"; Start-Sleep 3; $last = $x }
  $has = { param($id) [Win]::GetDlgItem($h, $id) -ne [IntPtr]::Zero }
  if (& $has 1042) { if ($done) { break }; [Win]::Set($h, 1033, 'X:\C.hc'); [Win]::Press($h, 1) }                  # the first window: name of the volume
  elseif (& $has 1034) { [Win]::Set($h, 1034, $vp); [Win]::Press($h, 5132); Start-Sleep 1; [Win]::Set($h, 5130, '1'); [Win]::Press($h, 1) }  # password and PIM
  elseif (& $has 1038) { [Win]::Set($h, 1038, '350'); [Win]::Press($h, 5114) }                                       # new size, the unit is already MB
  elseif (& $has 1014) { if ($x -match '/ E&?xit') { $done = $true; [Win]::Press($h, 5114) } elseif (!$run) { $run = $true; [Win]::Press($h, 5114) } }  # progress: a second Continue would close it
  elseif (& $has 5087) { [Win]::Press($h, 5087) }                                                                   # is there a hidden volume: the second choice, no
  elseif (& $has 6) { [Win]::Press($h, 6) } elseif (& $has 1) { [Win]::Press($h, 1) } else { [Win]::Press($h, 2) }     # questions and messages
  Start-Sleep 4 }
if (!$p.HasExited) { $p.Kill() }; check "HOST expander finished" $done True; Note "container file now $((Get-Item X:\C.hc).Length/$MB) MB"
Vm 'X:\C.hc'; check 'C files after the expander' (Files V) 'all good'; Tool 'C e2fsck' e2fsck.exe '-f -y V:' 0, 1; Tool 'C resize2fs, bigger' resize2fs.exe 'V:' 0; Note "C $(Sz V)"; check 'C files, bigger' (Files V) 'all good'; Vd; Vm 'X:\C.hc'; check 'C files, bigger, mounted again' (Files V) 'all good'; Vd; Off
Note "failed: $bad"; Note ' FIN'
