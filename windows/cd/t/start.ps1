# At each logon: starts the test suite put in C:\t (first.ps1), once. After the restart the suite continues with the
# scheduled task "go"; Windows 11 didn't always start it, then it is started here.
if ((Test-Path C:\t\first.ps1) -and !(Test-Path C:\bench\started)) { 'x' > C:\bench\started; & C:\t\first.ps1 }
elseif (Test-Path C:\t\go.ps1) {
  Start-Sleep 90; $boot = (Get-CimInstance Win32_OperatingSystem).LastBootUpTime; $t = Get-ScheduledTask go -EA 0; $i = $t | Get-ScheduledTaskInfo -EA 0
  if (!$i -or $i.LastRunTime -lt $boot) {
    try { $p = New-Object IO.Ports.SerialPort COM1, 115200; $p.Open(); $p.WriteLine("BENCH the task go was not started, state '$($t.State)', last run $($i.LastRunTime), result $($i.LastTaskResult)"); $p.Close() } catch { }
    if ($t) { Start-ScheduledTask go } else { powershell -ExecutionPolicy Bypass -File C:\t\go.ps1 } } }
