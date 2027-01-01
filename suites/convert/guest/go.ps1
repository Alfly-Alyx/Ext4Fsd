. C:\t\common.ps1
$phase = [int](Get-Content C:\t\phase.txt); Note "phase $phase"; $pass = 'premier-mot1'
foreach ($r in 'CLSID\{6E1B2C94-0F57-4D0B-9C3E-7A5D21C8B64F}\InprocServer32', 'Drive\shellex\ContextMenuHandlers\Ext2Fsd', 'CLSID\{20D04FE0-3AEA-1069-A2D8-08002B30309D}\shellex\ContextMenuHandlers\Ext2Fsd') { Note "key $r : $(Test-Path "Registry::HKLM\SOFTWARE\Classes\$r")" }
$q = 'Registry::HKLM\SOFTWARE\Classes\CLSID\{20D04FE0-3AEA-1069-A2D8-08002B30309D}'; $a = Get-Acl $q; Note "This PC: owner $($a.Owner), administrators $(($a.Access | ? IdentityReference -like '*Administrators' | % RegistryRights) -join ' / ')"
function Conv { $o = & C:\t\convert.exe @args 2>&1; $script:code = $LASTEXITCODE; $script:out = "$o"; Note "convert $($args[0]) $($args[1]): $code, $(($o | select -Last 2) -join ' / ')" }
# the window of the passphrase has to be in front
function Unlock($i, $s, $wait) { $shell.MinimizeAll(); Start-Sleep 2; Ask $i; Start-Sleep 10; Front; Note 'SHOT prompt'; Start-Sleep 4; Type-It $s; Start-Sleep $wait }
function State($w, $e) { Conv state X:; check "$w state" $code $e }
if ($phase -eq 1) {
  On CB; check 'CB files that differ' (Differ X) 0; Conv encrypt X: $pass; check 'CB not smaller: refused' $code 10; Start-Sleep 2; check 'CB mounted again' (Fs X) EXT4; check 'CB files after it' (Differ X) 0; Set-Disk $k.Number -IsReadOnly $true; Off
  On CO; $f = [IO.File]::OpenRead('X:\big\big.bin'); Conv encrypt X: $pass; check 'CO open file: refused' $code 101; check 'CO files after it' (Differ X) 0; $f.Close(); Set-Disk $k.Number -IsReadOnly $true; Off
  On C1; check 'C1 files that differ' (Differ X) 0; State 'C1 before' 0; Conv encrypt X: $pass; check 'C1 encrypted' $code 0; State 'C1 after' 2; check 'C1 nothing mounted' ((Fs X) -like 'EXT*') False; Conv encrypt X: $pass; check 'C1 already encrypted: refused' $code 4; Off }
if ($phase -lt 4) { # 4: only the menu and BitLocker
On C2
if ($phase -eq 1) { check 'C2 files that differ' (Differ X) 0 } else { State 'C2 begun' 1; check 'C2 nothing mounted' ((Fs X) -like 'EXT*') False; Conv encrypt X: 'faux'; check 'C2 wrong passphrase' $code 2 }
if ($phase -lt 3) { # stopped by the power cut
  $n = Get-Random -Minimum 5 -Maximum 40; Note "cut after $n parts"; $p = Start-Process C:\t\convert.exe "encrypt X: $pass" -RedirectStandardOutput C:\t\out.txt -PassThru -NoNewWindow
  for ($i = 0; $i -lt 6000; $i++) { $c = try { $s = [IO.File]::Open('C:\t\out.txt', 'Open', 'Read', 'ReadWrite'); $x = (New-Object IO.StreamReader $s).ReadToEnd(); $s.Close(); ($x -split "`n").Count - 1 } catch { 0 }; if ($c -ge $n -or $p.HasExited) { break }; Start-Sleep -Milliseconds 5 }
  Note "parts done $c, still running $(!$p.HasExited)"; Note 'the power is: CUT'; Start-Sleep 60; Note 'FAIL no power cut' }
Conv encrypt X: $pass; check 'C2 finished' $code 0; State 'C2 after' 2; Off
foreach ($d in 'C1', 'C2') { On $d; Note "menu: $(Menu (Item X))"; Unlock (Item X) $pass 25; Note "SHOT $d"; Start-Sleep 4; check "$d unlocked by the driver" (Fs X) EXT4; check "$d files that differ" (Differ X) 0; Off } }
# the menu: CM is made smaller first, CN was stopped after some parts and is continued by "Unlock"
Copy-Item C:\t\e2fsck.exe, C:\t\resize2fs.exe C:\Windows\System32
function Raise($t) { if ([Win]::Front() -notlike "$t*") { Note "raise ${t}: $([Win]::Raise($t))"; Start-Sleep 1 }; Note "in front: $([Win]::Front())" }
function Finish($d) { Start-Sleep 60; foreach ($t in 1..30) { Conv state X:; if ($code -eq 2) { break }; Start-Sleep 10 }; Start-Sleep 5; Note "SHOT $d-end"; Start-Sleep 3; Raise 'Encrypt with'; Note 'KEY ret'; Start-Sleep 5
  check "$d state at the end" $code 2; check "$d window closed" @(Get-Process rundll32 -EA 0).Count 0; Get-Process rundll32 -EA 0 | Stop-Process -Force }
On CM; check 'CM files that differ' (Differ X) 0; $m = @((Item X).Verbs() | % { $_.Name.Replace('&', '') } | ? { $_ -like 'Encrypt*' }); check 'CM menu' ($m -replace 'ExtFS', 'Ext2Fsd') 'Encrypt with Ext2Fsd...'
$shell.MinimizeAll(); Start-Sleep 2; (Item X).InvokeVerb('extluksencrypt'); Start-Sleep 8; Note 'SHOT warning'; Start-Sleep 3; Raise 'Encrypt with'; Note 'KEY n'; Start-Sleep 4; check 'CM refused by the user' "$(@(Get-Process rundll32 -EA 0).Count) $(Fs X)" '0 EXT4'
(Item X).InvokeVerb('extluksencrypt'); Start-Sleep 8; Raise 'Encrypt with'; Note 'KEY y'; Start-Sleep 8; Front; Note 'SHOT first'; Start-Sleep 3; Type-It $pass; Start-Sleep 6; Front; Note 'SHOT second'; Start-Sleep 3; Type-It 'autre'; Start-Sleep 5; Note 'SHOT different'; Start-Sleep 3; Raise 'Encrypt with'; Note 'KEY ret'
Start-Sleep 6; Front; Type-It $pass; Start-Sleep 6; Front; Type-It $pass; Start-Sleep 3; Note 'SHOT progress'; Finish CM
Unlock (Item X) $pass 25; check 'CM unlocked by the driver' (Fs X) EXT4; check 'CM files at the end' (Differ X) 0; Off
On CN; Conv encrypt X: $pass 5; check 'CN stopped' $code 5; State 'CN begun' 1; Start-Sleep 2; Ask (Item X); Start-Sleep 12; Front; Note 'SHOT continue'; Start-Sleep 3; Type-It 'faux'; Start-Sleep 12; Front; Note 'SHOT wrong'; Start-Sleep 3; Type-It $pass; Finish CN
Unlock (Item X) $pass 25; check 'CN unlocked by the driver' (Fs X) EXT4; check 'CN files at the end' (Differ X) 0; Off
# ext4 in a volume of BitLocker, FA: usual, FT: BitLocker To Go. Nothing may be written, unlocked or not
Copy-Item C:\t\uext.dll C:\Windows\System32\uext4.dll; $pw = ConvertTo-SecureString 'Test-1234-abcd' -AsPlainText -Force
Add-Type -TypeDefinition @'
using System; using System.Runtime.InteropServices;
public static class Uext { // the format of Windows would remove BitLocker first
  [StructLayout(LayoutKind.Sequential)] public struct DString { public IntPtr Table, Reserved, Text; }
  [StructLayout(LayoutKind.Sequential)] public struct Options { public ushort A, B; public uint Flags; public IntPtr Label; }
  [DllImport("uext4.dll", EntryPoint = "FormatEx", SetLastError = true)] static extern bool F4(ref DString v, IntPtr m, ref Options o, uint t);
  public static int Format(string volume, string label) { DString d = new DString(), l = new DString(); d.Text = Marshal.StringToHGlobalUni(volume); l.Text = Marshal.StringToHGlobalUni(label);
    IntPtr p = Marshal.AllocHGlobal(Marshal.SizeOf(typeof(DString))); Marshal.StructureToPtr(l, p, false); Options o = new Options(); o.Flags = 5u; o.Label = p; return F4(ref d, IntPtr.Zero, ref o, 0) ? 0 : Marshal.GetLastWin32Error(); } }
'@
function Refused($w) { foreach ($a in 'state', 'encrypt') { Conv $a X: $pass; check "$w $a refused" "$code $($out.Trim())" '101 open error 50' } }
# in the middle of the encryption, if it isn't too fast to be stopped
function Paused($w) { manage-bde -pause X: | Out-Null; $v = Get-BitLockerVolume X:; Note "$w $($v.VolumeStatus) $($v.EncryptionPercentage) %"; if ($v.VolumeStatus -like '*Paused') { Refused $w }; manage-bde -resume X: | Out-Null }
foreach ($d in 'FT', 'FA') { try { On $d; Format-Volume -DriveLetter X -FileSystem $(if ($d -eq 'FA') { 'NTFS' } else { 'exFAT' }) -Force -Confirm:$false | Out-Null
  if ($d -eq 'FA') { Enable-BitLocker X: -EncryptionMethod XtsAes128 -PasswordProtector -Password $pw -WarningAction SilentlyContinue -EA Stop | Out-Null; Paused "$d encrypting" }
  else { $w = Get-CimInstance -Namespace root\cimv2\Security\MicrosoftVolumeEncryption Win32_EncryptableVolume | ? DriveLetter -eq 'X:'
    foreach ($m in @('PrepareVolume', @{ DiscoveryVolumeType = 'FAT32'; ForceEncryptionType = [uint32]0 }), @('ProtectKeyWithPassphrase', @{ FriendlyName = 'x'; PassPhrase = 'Test-1234-abcd' }), @('Encrypt', @{ EncryptionMethod = [uint32]6; EncryptionFlags = [uint32]1 })) { Note ('{0} 0x{1:X8}' -f $m[0], (Invoke-CimMethod -InputObject $w -MethodName $m[0] -Arguments $m[1]).ReturnValue) } }
  foreach ($t in 1..120) { Start-Sleep 1; if ((Get-BitLockerVolume X:).VolumeStatus -ne 'EncryptionInProgress') { break } }
  check "$d format" ([Uext]::Format('\??\X:', $d)) 0; Start-Sleep 2; check "$d BitLocker" (Get-BitLockerVolume X:).VolumeStatus FullyEncrypted; check "$d ext4" (Fs X) EXT4
  $b = New-Object byte[] 50000000; (New-Object Random 5).NextBytes($b); [IO.File]::WriteAllBytes('X:\f.bin', $b); Write-VolumeCache X -EA 0; $h = (Get-FileHash X:\f.bin).Hash
  Refused "$d unlocked"; Start-Sleep 2; check "$d mounted again" (Fs X) EXT4; check "$d file" ((Get-FileHash X:\f.bin).Hash -eq $h) True
  Suspend-BitLocker X: -EA SilentlyContinue | Out-Null; Refused "$d suspended"; Note "$d resume"; Resume-BitLocker X: -EA SilentlyContinue | Out-Null; Note "$d resumed, lock"
  Lock-BitLocker X: -ForceDismount -EA Stop | Out-Null; Note "$d locked now"; Refused "$d locked"; Note "$d unlock"; Unlock-BitLocker X: -Password $pw -EA Stop | Out-Null; Start-Sleep 2
  check "$d still encrypted" (Get-BitLockerVolume X:).VolumeStatus FullyEncrypted; check "$d file after unlocking" ((Get-FileHash X:\f.bin).Hash -eq $h) True
  if ($d -eq 'FA') { Disable-BitLocker X: | Out-Null; Paused "$d decrypting"; foreach ($t in 1..300) { if ((Get-BitLockerVolume X:).VolumeStatus -eq 'FullyDecrypted') { break }; Start-Sleep 1 }
    # without BitLocker the size is looked at, it is the next reason to refuse
    Conv encrypt X: $pass; check "$d without BitLocker: only its size is refused" $code 10; Start-Sleep 2; check "$d file at the end" ((Get-FileHash X:\f.bin).Hash -eq $h) True }
  Off } catch { Note "FAIL $d : $_ line $($_.InvocationInfo.ScriptLineNumber)" }; Stuck }
Note "failed: $bad"; Note ' FIN'
