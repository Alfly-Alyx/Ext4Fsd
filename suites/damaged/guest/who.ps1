# notes for two minutes which programs do the repair
for ($i = 0; $i -lt 400; $i++) {
  Get-CimInstance Win32_Process -Filter "Name='e2fsck.exe' or Name='chkdsk.exe'" | % { Add-Content C:\t\proc.txt $_.CommandLine }
  foreach ($p in Get-Process dllhost -EA 0) { $p.Modules | ? ModuleName -match '^u(ext|fat|raw)' | % { Add-Content C:\t\proc.txt "dllhost with $($_.ModuleName)" } }
  Start-Sleep -Milliseconds 200 }
