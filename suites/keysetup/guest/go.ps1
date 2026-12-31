. C:\t\note.ps1; . C:\t\driver.ps1; . C:\t\dialogs.ps1
trap { Note "ERROR $_ line $($_.InvocationInfo.ScriptLineNumber)"; continue }
# the entries Unlock and Lock with the install program: new, installed again while the Explorer has the file open, removed
Import-Certificate -FilePath C:\t\test.cer -CertStoreLocation Cert:\LocalMachine\Root | Out-Null; $d = 'C:\Program Files\Ext2Fsd'
function Setup { $p = Start-Process C:\t\Ext2Fsd-setup.exe '/S' -PassThru; $null = $p.Handle; foreach ($i in 1..100) { if ($p.WaitForExit(3000)) { break }; $null = Answer }; if ($p.HasExited) { $p.ExitCode } else { 'timeout' }; Start-Sleep 5; Get-Process Ext2Mgr -EA 0 | Stop-Process }
function Keys { @(Get-ChildItem Registry::HKLM\SOFTWARE\Classes\CLSID -EA 0 | ? { "$((Get-ItemProperty "Registry::$($_.Name)\InprocServer32" -EA 0).'(default)')" -like '*extkey.dll' }).Count }
function Verbs { $s = New-Object -ComObject Shell.Application; @($s.NameSpace(17).Items() | ? { $_.Path -eq 'C:\' } | % { $_.Verbs() } | ? Name).Count }
check 'before' (Keys) 0; check 'install' (Setup) 0; check 'file' (Test-Path $d\extkey.dll) True; check 'classes registered' (Keys) 2; Note "driver $((Get-Service Ext2Fsd).Status)"
Note "verbs of C: $(Verbs)"; $null = Start-Process explorer 'shell:MyComputerFolder' -PassThru; Start-Sleep 8; Note "file open in: $((Get-Process | ? { try { $_.Modules.ModuleName -contains 'extkey.dll' } catch { $false } } | % ProcessName) -join ' ')"
check 'install again, with the file open' (Setup) 0; check 'file' (Test-Path $d\extkey.dll) True; check 'classes registered' (Keys) 2; Note "files: $((Get-ChildItem $d -File | % Name) -join ' ')"
Start-Process "$d\Uninstall.exe"; Start-Sleep 6; Note 'SHOT question'; Start-Sleep 4; Note 'KEY ret'; foreach ($i in 1..30) { Start-Sleep 3; $null = Answer; if (!(Test-Path "$d\Uninstall.exe")) { break } }; Start-Sleep 6; $null = Answer
check 'classes removed' (Keys) 0; Note "left until Windows starts again: $((Get-ChildItem $d -Recurse -EA 0 | % Name) -join ' ')"; Note "at the next start: $(((Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Control\Session Manager' -EA 0).PendingFileRenameOperations | ? { $_ }) -join ' ')"
Note "failed: $bad"; Note ' FIN'
