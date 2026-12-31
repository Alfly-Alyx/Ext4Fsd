. C:\t\common.ps1
$phase = [int](Get-Content C:\t\phase.txt); Note "phase $phase"; $pass = 'premier-mot1'
foreach ($r in 'CLSID\{6E1B2C94-0F57-4D0B-9C3E-7A5D21C8B64F}\InprocServer32', 'Drive\shellex\ContextMenuHandlers\Ext2Fsd', 'CLSID\{20D04FE0-3AEA-1069-A2D8-08002B30309D}\shellex\ContextMenuHandlers\Ext2Fsd') { Note "key $r : $(Test-Path "Registry::HKLM\SOFTWARE\Classes\$r")" }
$q = 'Registry::HKLM\SOFTWARE\Classes\CLSID\{20D04FE0-3AEA-1069-A2D8-08002B30309D}'; $a = Get-Acl $q; Note "This PC: owner $($a.Owner), administrators $(($a.Access | ? IdentityReference -like '*Administrators' | % RegistryRights) -join ' / ')"
function Conv { $o = & C:\t\convert.exe @args 2>&1; $script:code = $LASTEXITCODE; Note "convert $($args[0]) $($args[1]): $code, $(($o | select -Last 2) -join ' / ')" }
# the window of the passphrase has to be in front
Add-Type -TypeDefinition @'
using System; using System.Text; using System.Collections.Generic; using System.Runtime.InteropServices;
public static class Win { delegate bool EP(IntPtr h, IntPtr l); [DllImport("user32")] static extern bool EnumWindows(EP f, IntPtr l); [DllImport("user32")] static extern bool IsWindowVisible(IntPtr h); [DllImport("user32")] static extern IntPtr GetForegroundWindow();
 [DllImport("user32", CharSet=CharSet.Unicode)] static extern int GetClassNameW(IntPtr h, StringBuilder b, int n); [DllImport("user32", CharSet=CharSet.Unicode)] static extern int GetWindowTextW(IntPtr h, StringBuilder b, int n);
 [DllImport("user32")] static extern bool SetForegroundWindow(IntPtr h); [DllImport("user32")] static extern void keybd_event(byte k, byte s, uint f, IntPtr x);
 static string N(IntPtr h) { var t = new StringBuilder(200); GetWindowTextW(h, t, 200); var c = new StringBuilder(80); GetClassNameW(h, c, 80); return t + " [" + c + "]"; }
 public static string Front() { return N(GetForegroundWindow()); }
 // a window can only be put in front by the process that had the last input
 public static string Raise(string title) { string r = "not found"; EnumWindows((h, l) => { if (IsWindowVisible(h) && N(h).StartsWith(title)) { keybd_event(0, 0, 0, IntPtr.Zero); r = N(h) + " " + SetForegroundWindow(h); return false; } return true; }, IntPtr.Zero); return r; } }
'@
function Unlock($i, $s, $wait) { $shell.MinimizeAll(); Start-Sleep 2; $i.InvokeVerb('extluksunlock'); Start-Sleep 10; $f = [Win]::Front(); if ($f -notlike 'Windows Security*') { Note "in front: $f, raise: $([Win]::Raise('Windows Security'))"; Start-Sleep 1 }; Note "in front: $([Win]::Front())"; Note 'SHOT prompt'; Start-Sleep 4; Type-It $s; Start-Sleep $wait }
function State($w, $e) { Conv state X:; check "$w state" $code $e }
if ($phase -eq 1) {
  On CB; check 'CB files that differ' (Differ X) 0; Conv encrypt X: $pass; check 'CB not smaller: refused' $code 10; Start-Sleep 2; check 'CB mounted again' (Fs X) EXT4; check 'CB files after it' (Differ X) 0; Set-Disk $k.Number -IsReadOnly $true; Off
  On CO; $f = [IO.File]::OpenRead('X:\big\big.bin'); Conv encrypt X: $pass; check 'CO open file: refused' $code 101; check 'CO files after it' (Differ X) 0; $f.Close(); Set-Disk $k.Number -IsReadOnly $true; Off
  On C1; check 'C1 files that differ' (Differ X) 0; State 'C1 before' 0; Conv encrypt X: $pass; check 'C1 encrypted' $code 0; State 'C1 after' 2; check 'C1 nothing mounted' ((Fs X) -like 'EXT*') False; Conv encrypt X: $pass; check 'C1 already encrypted: refused' $code 4; Off }
On C2
if ($phase -eq 1) { check 'C2 files that differ' (Differ X) 0 } else { State 'C2 begun' 1; check 'C2 nothing mounted' ((Fs X) -like 'EXT*') False; Conv encrypt X: 'faux'; check 'C2 wrong passphrase' $code 2 }
if ($phase -lt 3) { # stopped by the power cut
  $n = Get-Random -Minimum 5 -Maximum 40; Note "cut after $n parts"; $p = Start-Process C:\t\convert.exe "encrypt X: $pass" -RedirectStandardOutput C:\t\out.txt -PassThru -NoNewWindow
  for ($i = 0; $i -lt 6000; $i++) { $c = try { $s = [IO.File]::Open('C:\t\out.txt', 'Open', 'Read', 'ReadWrite'); $x = (New-Object IO.StreamReader $s).ReadToEnd(); $s.Close(); ($x -split "`n").Count - 1 } catch { 0 }; if ($c -ge $n -or $p.HasExited) { break }; Start-Sleep -Milliseconds 5 }
  Note "parts done $c, still running $(!$p.HasExited)"; Note 'the power is: CUT'; Start-Sleep 60; Note 'FAIL no power cut' }
Conv encrypt X: $pass; check 'C2 finished' $code 0; State 'C2 after' 2; Off
foreach ($d in 'C1', 'C2') { On $d; Note "menu: $(Menu (Item X))"; Unlock (Item X) $pass 25; Note "SHOT $d"; Start-Sleep 4; check "$d unlocked by the driver" (Fs X) EXT4; check "$d files that differ" (Differ X) 0; Off }
Note "failed: $bad"; Note ' FIN'
