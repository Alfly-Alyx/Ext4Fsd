# opens the volumes again and again, like the services of Windows do when a disk appears
while ($true) {
  foreach ($l in 'P', 'Q', 'R') {
    try { [IO.Directory]::GetFiles("${l}:\") | Out-Null } catch {}
    try { [IO.File]::ReadAllBytes("${l}:\link2") | Out-Null } catch {}
    try { (New-Object IO.DriveInfo $l).TotalFreeSpace | Out-Null } catch {}
  }
  Start-Sleep -Milliseconds (Get-Random -Maximum 60)
}
