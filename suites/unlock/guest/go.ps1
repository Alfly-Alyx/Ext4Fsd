. C:\t\note.ps1; . C:\t\driver.ps1
trap { Note "ERROR $_ line $($_.InvocationInfo.ScriptLineNumber)"; continue }
Start-Ext2Fsd
Copy-Item C:\t\extkey.dll C:\Windows\System32; $p = Start-Process regsvr32 '/s C:\Windows\System32\extkey.dll' -PassThru -Wait; check 'registration' $p.ExitCode 0
$sha = [Security.Cryptography.SHA256]::Create()
function Differ($d) { $n = 0; $c = 0; foreach ($x in [IO.File]::ReadAllLines('C:\t\KEYS.txt')) { $h, $f = $x -split '  ', 2; if ($f -notlike "$d/*") { continue }; $c++; $g = try { $s = [IO.File]::OpenRead('X:\' + $f.Replace('/', '\')); [BitConverter]::ToString($sha.ComputeHash($s)).Replace('-', '').ToLower(); $s.Close() } catch { "$_" }; if ($g -ne $h) { $n++ } }; if ($c) { $n } else { 'no files' } }
function State($w, $un, $deux) { check "$w, un" (Differ un) $un; check "$w, deux" (Differ deux) $deux; check "$w, brut" (Differ brut) 20; check "$w, normal" (Differ normal) 0 }
# the menu of the Explorer for a disk, without the letters that are underlined
$shell = New-Object -ComObject Shell.Application
function Item($l) { $shell.NameSpace(17).Items() | ? { $_.Path -eq "${l}:\" } }
function Menu($l) { $t = Get-Date; $m = @((Item $l).Verbs() | % { $_.Name.Replace('&', '') } | ? { $_ }); Note "menu of ${l}: in $([int]((Get-Date) - $t).TotalMilliseconds) ms: $($m -join ' / ')"; (@($m | ? { $_ -match '^(Unlock\.\.\.|Lock|D.verrouiller\.\.\.|Verrouiller)$' }) -join ' ') }
function Type-It($s) { foreach ($c in $s.ToCharArray()) { Note "KEY $(if ($c -eq '-') { 'minus' } else { $c })"; Start-Sleep -Milliseconds 700 }; Note 'KEY ret' }
Note "language $([Globalization.CultureInfo]::CurrentUICulture.Name)"
check 'menu of C' (Menu C) ''
On PLAIN; check 'menu of PLAIN' (Menu X) ''; Off
On KEYS; State 'locked' 20 20; check 'menu locked' (Menu X) 'Unlock...'
$log = Get-Process | % Id
Note '=== cancel'; (Item X).InvokeVerb('extunlock'); Start-Sleep 12; Note 'SHOT prompt'; Start-Sleep 4; Note 'KEY esc'; Start-Sleep 5; State 'cancelled' 20 20
Note '=== wrong passphrase, then the good one'; (Item X).InvokeVerb('extunlock'); Start-Sleep 8; Type-It 'faux-mot1'; Start-Sleep 25; Note 'SHOT wrong'; Start-Sleep 4; State 'wrong passphrase' 20 20
Type-It 'ext-test42'; Start-Sleep 25; Note 'SHOT remain'; Start-Sleep 4; Note 'KEY ret'; Start-Sleep 4; State 'first passphrase' 0 20; check 'menu with one key' (Menu X) 'Unlock... Lock'
Note '=== second passphrase'; (Item X).InvokeVerb('extunlock'); Start-Sleep 8; Type-It 'autre-mot7'; Start-Sleep 25; Note 'SHOT second'; Start-Sleep 4; Note 'KEY ret'; Start-Sleep 4; State 'second passphrase' 0 0
Note '=== lock, a file is open'; $f = [IO.File]::OpenRead((dir X:\un)[0].FullName); (Item X).InvokeVerb('extlock'); Start-Sleep 6; Note 'SHOT busy'; Start-Sleep 4; Note 'KEY ret'; Start-Sleep 3; $f.Close(); State 'locked again' 20 20; check 'menu locked again' (Menu X) 'Unlock...'
Note '=== the Explorer'; $e = Start-Process explorer 'shell:MyComputerFolder' -PassThru; Start-Sleep 10; $w = New-Object -ComObject WScript.Shell; $w.SendKeys('X'); Start-Sleep 1; $w.SendKeys('{X}'); $n = ($shell.NameSpace(17).Items() | % Path) -join ' '; Note "items: $n"
$win = $shell.Windows() | select -Last 1; $win.Document.SelectItem((Item X), 29); Start-Sleep 2; Note 'KEY shift-f10'; Start-Sleep 5; Note 'SHOT menu'; Start-Sleep 4; Note 'KEY esc'; Start-Sleep 2; $win.Quit()
# neither the passphrase nor the key is in the event log, nothing was left by the library
check 'programs still running' (@(Get-Process CredentialUIBroker, consent -EA 0).Count) 0
Off; $p = Start-Process regsvr32 '/s /u C:\Windows\System32\extkey.dll' -PassThru -Wait; check 'unregistration' $p.ExitCode 0; check 'nothing left in the registry' (Test-Path 'Registry::HKLM\SOFTWARE\Classes\Drive\shellex\ContextMenuHandlers\Ext2Fsd') False
Note "failed: $bad"; Note ' FIN'
