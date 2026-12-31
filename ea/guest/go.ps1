. C:\t\note.ps1
trap { Note "ERROR $_ line $($_.InvocationInfo.ScriptLineNumber)"; continue }
Import-Certificate -FilePath C:\t\test.cer -CertStoreLocation Cert:\LocalMachine\Root | Out-Null; Copy-Item C:\t\Ext2Fsd.sys C:\Windows\System32\drivers
sc.exe create Ext2Fsd type= filesys start= demand binPath= C:\Windows\System32\drivers\Ext2Fsd.sys | Out-Null
$k = 'HKLM:\SYSTEM\CurrentControlSet\Services\Ext2Fsd'; New-Item "$k\Parameters", "$k\Volumes" -Force | Out-Null
foreach ($p in @{ AutoMount = 1; CheckingBitmap = 0; Ext3ForceWriting = 1; WritingSupport = 1 }.GetEnumerator()) { New-ItemProperty "$k\Parameters" $p.Key -Value $p.Value -PropertyType DWord -Force | Out-Null }
New-ItemProperty "$k\Parameters" CodePage -Value utf8 | Out-Null
Note "driver: $(sc.exe start Ext2Fsd | Select-String STATE, FAILED)"
Add-Type -Path C:\t\ea.cs
$letter = [ordered]@{ EA4 = 'P'; EA3 = 'Q'; NTF = 'R' }; $num = @{}
foreach ($s in $letter.Keys) { $d = Get-Disk | ? { "$($_.SerialNumber)".Trim() -eq $s }; $num[$s] = $d.Number; Set-Disk $d.Number -IsOffline $false; Set-Disk $d.Number -IsReadOnly $false; Start-Sleep 2
  "select disk $($d.Number)", 'select partition 1', 'remove all noerr', "assign letter=$($letter[$s])" | Set-Content C:\t\dp.txt; Note ((diskpart /s C:\t\dp.txt | Select -Last 2) -join ' '); Start-Sleep 2
  Note "$s : $([IO.DriveInfo]::new($letter[$s]).DriveFormat)" }
$script:res = @{}
# writes down what the step returned and the attributes of the file after it
function Step($what, $status, $file) { $l = [E]::List($file); Note "  $what : $status | $l"
  $n = ($l.ToUpper() -split ' ' | sort) -join ' '; $script:res["$vol $what"] = "$status | $n"; if ($script:steps -notcontains $what) { $script:steps += $what } }
$script:steps = @()
foreach ($vol in $letter.Keys) { $d = "$($letter[$vol]):\ea"; New-Item $d -ItemType Directory -Force | Out-Null; Note "=== $vol"
  $f = "$d\one"
  Step 'first' ([E]::Set($f, 'A', '1')) $f; Step 'second' ([E]::Set($f, 'BB', '2')) $f; Step 'third' ([E]::Set($f, 'C', '3')) $f
  Step 'longer value' ([E]::Set($f, 'BB', 'x' * 200)) $f; Step 'shorter value' ([E]::Set($f, 'BB', 'y')) $f
  Step 'two at once' ([E]::Set($f, 'A', 'new', 'D', '4')) $f; Step 'same name twice' ([E]::Set($f, 'D', '5', 'D', '6')) $f
  Step 'remove one' ([E]::Set($f, 'BB', '')) $f; Step 'remove one that is not there' ([E]::Set($f, 'ZZ', '')) $f
  Step 'invalid second name' ([E]::Set($f, 'A', 'bad', 'q*r', '1')) $f
  Step 'remove all' ([E]::Set($f, 'A', '', 'C', '', 'D', '')) $f; Step 'again after remove all' ([E]::Set($f, 'E', '7')) $f
  $f = "$d\many"; $a = 1..20 | % { "N$_"; [string][char](96 + $_) * 20 }; Step 'twenty' ([E]::Set($f, [string[]]$a)) $f
  Step 'change the tenth' ([E]::Set($f, 'N10', 'Z' * 50)) $f; Step 'shorten the tenth' ([E]::Set($f, 'N10', 'z')) $f
  $a = 2..20 | % { "N$_"; '' }; Step 'keep the first' ([E]::Set($f, [string[]]$a)) $f
  $f = "$d\size"; Step 'long value' ([E]::Set($f, 'L', 'l' * 800, 'S', 's')) $f; Step 'other changed' ([E]::Set($f, 'S', 't')) $f; Step 'long value removed' ([E]::Set($f, 'L', '')) $f
  Step 'too long for ext' ([E]::Set($f, 'H', 'h' * 5000)) $f
  $f = "$d\case"; Step 'small letters' ([E]::Set($f, 'mixed', '1')) $f; Step 'capital letters' ([E]::Set($f, 'MIXED', '2')) $f
  $f = "$d\over"; Step 'create with' ([E]::Create($f, 'A', '1', 'B', '2')) $f; Step 'overwrite with' ([E]::Create($f, 'C', '3')) $f; if ($vol -eq 'NTF') { [E]::Create("$d\two", 'A', '1', 'B', '2') | Out-Null }; Step 'overwrite without' ([E]::Create($f)) $f }
foreach ($w in $steps) { foreach ($v in 'EA4', 'EA3') { $a = $res["$v $w"]; $b = $res["NTF $w"]; if ($a -eq $b) { Note "SAME $v $w" } else { Note "DIFFERENT $v $w : $a   NTFS: $b" } } }
# files with attributes of Linux
foreach ($v in 'EA4', 'EA3') { $d = "$($letter[$v]):\linux"; foreach ($n in 'plain', 'long', 'share1', 'acl') { Note "$v $n before: $([E]::List("$d\$n"))"; Note "  set $([E]::Set("$d\$n", 'win', 'w1'))  again $([E]::Set("$d\$n", 'win', 'w2'))"; Note "  after: $([E]::List("$d\$n"))" }
  Note "$v over: $([E]::Create("$d\over", 'win', 'w3')) $([E]::List("$d\over"))" }
# copies with their attributes, from NTFS and back
foreach ($v in 'EA4', 'EA3') { $x = "$($letter[$v]):"; Copy-Item R:\ea\two "$x\ea\copied"; Note "copied to ${v}: $([E]::List("$x\ea\copied"))"; Copy-Item "$x\linux\plain" "R:\ea\from$v"; Note "copied from ${v}: $([E]::List("R:\ea\from$v"))" }
foreach ($s in $letter.Keys) { Write-VolumeCache $letter[$s] -EA 0; $p = Start-Process powershell "-c Set-Disk $($num[$s]) -IsOffline `$true" -PassThru; if (!$p.WaitForExit(60000)) { Note "TIMEOUT offline $s" } }
Note 'FIN'
