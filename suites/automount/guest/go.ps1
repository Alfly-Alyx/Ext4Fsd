. C:\t\note.ps1
Set-Location C:\t; $w = (Get-Content which.txt).Split(' '); Note "== $w"
powershell -ExecutionPolicy Bypass -File "C:\t\$($w[0]).ps1" -AutoMount $w[1] 2>&1 | % { "$_" -split "`n" } | ? { "$_".Trim() } | % { Note "$_" }
Note "exit code $LASTEXITCODE"; Note ' FIN'
