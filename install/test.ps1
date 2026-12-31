# types the commands of INSTALL.md in a Command Prompt. The driver and Ext2Mgr are
# the signed files of the 0.71 release, the service and the tools are compiled here.
param($doc)
$ErrorActionPreference = 'Stop'; $dir = "$env:ProgramFiles\Ext2Fsd"; $s32 = "$env:windir\System32"; $here = "$pwd"
# a chcp typed in the block makes cmd forget the lines that follow it
chcp 437 | Out-Null
$fail = 0; function Check($t, $ok) { if ($ok) { Write-Host "ok: $t" } else { Write-Host "FAIL: $t"; $script:fail++ } }
$text = [IO.File]::ReadAllText("$here\$doc", [Text.Encoding]::UTF8) -replace "`r", ''
$b = @([regex]::Matches($text, '(?s)```bat\n(.*?)```') | ForEach-Object { $_.Groups[1].Value }); $typed = @()
function Run-Block($name, $pattern) {
  $m = @($b | Where-Object { $_ -match $pattern }); if ($m.Count -ne 1) { Check "one block for $name, found $($m.Count)" $false; return }
  Write-Host "=== $name"; if ($script:typed -notcontains $m[0]) { $script:typed += $m[0] }
  [IO.File]::WriteAllText("$here\in.txt", ($m[0] -replace "`n", "`r`n") + "exit`r`n", [Text.Encoding]::GetEncoding(437))
  $p = Start-Process cmd.exe -ArgumentList '/d' -WorkingDirectory $dir -RedirectStandardInput "$here\in.txt" -RedirectStandardOutput "$here\out.txt" -RedirectStandardError "$here\err.txt" -PassThru -NoNewWindow
  $null = $p.Handle; if (!$p.WaitForExit(180000)) { $p.Kill(); Check "$name ended" $false }
  Get-Content "$here\out.txt" | Where-Object { $_ -match '\S' } | Out-Host; Get-Content "$here\err.txt" | ForEach-Object { "stderr: $_" } | Out-Host
  # regsvr32 ends with a message box that nobody closes here
  Start-Sleep 4; Get-Process regsvr32 -EA 0 | Stop-Process -Force }
function Running($s) { [bool](sc.exe query $s | Select-String RUNNING) }
function Value($k, $v) { (Get-ItemProperty $k -EA 0).$v }

mkdir $dir | Out-Null
Invoke-WebRequest -MaximumRetryCount 6 -RetryIntervalSec 10 https://github.com/bobranten/Ext4Fsd/releases/download/v0.71/Ext2Fsd-0.71-setup.exe -OutFile s071.exe
7z x -aou -ox071 s071.exe | Out-Null
foreach ($n in 'Ext2Fsd.sys', 'Ext2Mgr.exe') { foreach ($f in Get-ChildItem x071 -Recurse -Filter "$([IO.Path]::GetFileNameWithoutExtension($n))*$([IO.Path]::GetExtension($n))") {
  $x = [IO.File]::ReadAllBytes($f.FullName); if ([BitConverter]::ToUInt16($x, [BitConverter]::ToInt32($x, 60) + 4) -eq 0x8664) { Copy-Item $f.FullName "$dir\$n" } }; if (!(Test-Path "$dir\$n")) { throw $n } }
$defrag = $text -match '`Ext2Defrag\.exe`'; $key = $text -match '`extkey\.dll`'
foreach ($t in @('Ext2Srv', 'Ext2Srv', 'Ext2Srv.exe'), @('Ext2Defrag', 'Ext2Defrag', 'Ext2Defrag.exe'), @('Ext2Key', 'extkey', 'extkey.dll')) { if (!(Test-Path "$($t[0])\$($t[1]).vcxproj")) { continue }
  msbuild "$($t[0])\$($t[1]).vcxproj" /p:Configuration=Release /p:Platform=x64 "/p:SolutionDir=$here\" /v:m /nologo | Out-Host; if ($LASTEXITCODE) { throw $t[0] }
  Copy-Item (Get-ChildItem $t[0] -Recurse -Filter $t[2] | Select-Object -First 1).FullName $dir }
Copy-Item Ext4Fsd\Ext2Fsd.inf $dir; Copy-Item Ext2Fsck\licenses.txt "$dir\e2fsck-licenses.txt"; 'stand-in for uext' > "$dir\uext.dll"; foreach ($m in [regex]::Matches($text, '(?m)^\| `([^`]+)` \| `Ext2Fsck/build\.sh`')) { "stand-in for $($m.Groups[1].Value)" > "$dir\$($m.Groups[1].Value)" }
$copied = @([regex]::Matches($text, '(?m)System32\\(uext\d\.dll)$') | ForEach-Object { $_.Groups[1].Value }) + @([regex]::Matches($text, '(?m)^copy /y (\S+\.exe) ') | ForEach-Object { $_.Groups[1].Value }); "to copy: $copied"
$ErrorActionPreference = 'Continue'
foreach ($l in [regex]::Matches($text, '(?m)^\| `([^`]+)` \|')) { Check "listed file $($l.Groups[1].Value)" (Test-Path "$dir\$($l.Groups[1].Value)") }
$had = Test-Path $s32\uraw.dll; "uraw.dll before: $had"
$menu = 'HKLM:\SOFTWARE\Classes\Drive\shell\Ext2Fsd.Check'; $vf = 'HKLM:\SOFTWARE\VolFormat'; $chk = Join-Path $vf 'Checkers'; $keys = 'Drive', 'Folder' | ForEach-Object { "HKLM:\SOFTWARE\Classes\$_\shellex\ContextMenuHandlers\Ext2Fsd" }
function Checker($v) { $k = [Microsoft.Win32.Registry]::LocalMachine.OpenSubKey('SOFTWARE\VolFormat\Checkers\ext2/ext3/ext4'); if ($k) { $k.GetValue($v) } }
function Task-Exists { schtasks /query /tn Ext2Fsd\Optimize 2>$null | Out-Null; $LASTEXITCODE -eq 0 }

Run-Block 'driver' '\bDefaultInstall\b'; Check 'driver running' (Running Ext2Fsd); Check 'sys copied' (Test-Path $s32\drivers\Ext2Fsd.sys)
Run-Block 'service' '/installasservice'; Check 'service running' (Running Ext2Srv)
Run-Block 'format and check' 'copy /y uext\.dll'; Check 'files' ($copied.Count -ge 4 -and !($copied + 'uraw.dll' | Where-Object { !(Test-Path "$s32\$_") }))
if ($defrag) { Run-Block 'optimization' 'Ext2Defrag\.exe" /install'; Check 'task' (Task-Exists); "OptimizeProgram: $(Checker OptimizeProgram)"; Check 'optimize values' ((Checker OptimizeProgram) -match 'Ext2Defrag\.exe') }
Run-Block 'menu' '(?m)^reg add .*Ext2Fsd\.Check'; "menu: $(Value $menu '(default)') | $(Value "$menu\command" '(default)')"
Check 'menu' ((Value "$menu\command" '(default)') -eq "`"$dir\Ext2Mgr.exe`" /check %1" -and (Value $menu '(default)') -match '\(ext2, ext3, ext4\)\.\.\.$')
if ($doc -match 'fr') { Check 'accents' ((Value $menu '(default)') -ceq "V$([char]0xe9)rifier et r$([char]0xe9)parer (ext2, ext3, ext4)...") }
if ($key) { Run-Block 'unlock entries' '(?m)^regsvr32 "'; Check 'unlock entries' (!($keys | Where-Object { !(Test-Path $_) })) }
Run-Block 'VolFormat' '(?m)^reg add .*VolFormat'; reg query HKLM\Software\VolFormat /s | Out-Host
foreach ($e in 2, 3, 4) { $k = "$vf\FileSystems\ext$e"; Check "ext$e" ((Value $k Library) -eq "$s32\uext$e.dll" -and (Value $k BlockSizes) -eq '1024 2048 4096' -and (Value $k LabelMax) -eq 16) }
Check 'checker' ((Checker Library) -eq "$s32\uext4.dll" -and (Checker Signatures))
"entry of the .inf in the list of apps:"; Get-ItemProperty HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\Ext2Fsd -EA 0 | Format-List DisplayName, UninstallString | Out-Host; "inf\Ext2Fsd.inf: $(Test-Path $env:windir\inf\Ext2Fsd.inf)"

Run-Block 'update' '(?s)^net stop Ext2Srv\nfc '; Check 'service stopped' (!(Running Ext2Srv)); Check 'old uraw.dll deleted' ($had -or !(Test-Path $s32\uraw.dll))
try { $f = [IO.File]::OpenWrite("$dir\Ext2Srv.exe"); $f.Close(); Check 'service file is free' $true } catch { Check 'service file is free' $false }
if ($key) { Run-Block 'update of extkey' '(?m)^ren '; Check 'extkey renamed' ((Test-Path "$dir\extkey.old") -and !(Test-Path "$dir\extkey.dll")); Copy-Item "$dir\extkey.old" "$dir\extkey.dll" }
'stand-in for a newer uext' > "$dir\uext.dll"
Run-Block 'driver' '\bDefaultInstall\b'; Run-Block 'service' '/installasservice'; Run-Block 'format and check' 'copy /y uext\.dll'
if ($defrag) { Run-Block 'optimization' 'Ext2Defrag\.exe" /install' }; if ($key) { Run-Block 'unlock entries' '(?m)^regsvr32 "' }
Check 'new uraw.dll' ($had -or (Get-FileHash $s32\uraw.dll).Hash -eq (Get-FileHash $dir\uext.dll).Hash); Check 'running again' ((Running Ext2Fsd) -and (Running Ext2Srv))

Run-Block 'removal' '/removeservice'
Check 'service removed' (!(Test-Path HKLM:\SYSTEM\CurrentControlSet\Services\Ext2Srv)); $s = Get-ItemProperty HKLM:\SYSTEM\CurrentControlSet\Services\Ext2Fsd -EA 0; Check "driver marked: DeleteFlag=$($s.DeleteFlag)" (!$s -or $s.DeleteFlag -eq 1)
$left = @($copied + 'uraw.dll' | Where-Object { Test-Path "$s32\$_" }); if ($had) { $left = @($left -ne 'uraw.dll') }; Check "files removed, left: $left" (!$left)
Check 'keys removed' (!(Test-Path $menu) -and !(Test-Path "$vf\FileSystems\ext4") -and !(Checker Signatures) -and !(Test-Path HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\Ext2Fsd))
if ($key) { Check 'unlock entries removed' (!($keys | Where-Object { Test-Path $_ })) }; if ($defrag) { Check 'task removed' (!(Task-Exists)) }
Check "all $($b.Count) blocks typed: $($typed.Count)" ($typed.Count -eq $b.Count)
"=== failures: $fail"; exit $fail
