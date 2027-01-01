. C:\t\note.ps1
trap { Note "ERROR $_ line $($_.InvocationInfo.ScriptLineNumber)"; continue }
function Shot($n) { Note "SHOT $n"; Start-Sleep 9 }
Start-Sleep 60
$a = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
Note "account $env:USERNAME, administrator $a, file system $([IO.DriveInfo]::new('X').DriveFormat)"
$m = (New-Object -ComObject Shell.Application).NameSpace(17).ParseName('X:\').Verbs() | ? { $_.Name -like 'Check and repair*' }; Note "right-click entry: $($m.Name)"
if (!$m) { Note 'FAIL no right-click entry'; Note ' FIN'; exit }
# Windows 11 opens the start menu for a new account
Note 'KEY esc'; Start-Sleep 5
# another process does it: DoIt only returns once the question of Windows has its answer
Start-Process powershell -WindowStyle Hidden "-c ((New-Object -ComObject Shell.Application).NameSpace(17).ParseName('X:\').Verbs() | ? { `$_.Name -like 'Check and repair*' }).DoIt(); Start-Sleep 60"; Start-Sleep 12; Shot uac; Note $(if ([Environment]::OSVersion.Version.Build -ge 22000) { 'CLICK 16250 24640' } else { 'CLICK 14700 20300' }); Start-Sleep 5   # the field of the password hasn't the focus
# the password of the administrators
foreach ($k in 'shift-t', 'e', 'm', 'p', 'minus', 'shift-v', 'm', 'minus', 'shift-o', 'n', 'l', 'y', 'minus', '1') { Note "KEY $k" }
Start-Sleep 8; Shot uac2; Note 'KEY ret'; Start-Sleep 12
Note "question in front: $((New-Object -ComObject WScript.Shell).AppActivate('Check volume'))"; Shot question
Note 'KEY y'; Start-Sleep 12; Shot console; Note 'KEY ret'; Start-Sleep 45
Note "file system after the repair $([IO.DriveInfo]::new('X').DriveFormat)"; Note ' FIN'
