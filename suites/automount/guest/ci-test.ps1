param([int]$AutoMount)
$ErrorActionPreference='Stop'
$fail=0
function Check($name,$ok){ if($ok){"PASS $name"}else{"FAIL $name";$script:fail++} }
Import-Certificate -FilePath C:\t\test.cer -CertStoreLocation Cert:\LocalMachine\Root | Out-Null; Copy-Item C:\t\Ext2Fsd.sys C:\Windows\System32\drivers
sc.exe create Ext2Fsd type= filesys start= demand binPath= C:\Windows\System32\drivers\Ext2Fsd.sys
$k='HKLM:\SYSTEM\CurrentControlSet\Services\Ext2Fsd'
New-Item "$k\Parameters","$k\Volumes" -Force | Out-Null
foreach($p in @{AutoMount=$AutoMount;CheckingBitmap=0;Ext3ForceWriting=1;WritingSupport=1}.GetEnumerator()){ New-ItemProperty "$k\Parameters" $p.Key -Value $p.Value -PropertyType DWord -Force|Out-Null }
New-ItemProperty "$k\Parameters" CodePage -Value utf8 | Out-Null
function Key($f){ $h=(Get-Content $f).Trim().Replace('-','').ToUpper(); '{'+((0..15|%{$h.Substring($_*2,2)}) -join '-')+'}' }
New-ItemProperty "$k\Volumes" (Key disks\e.uuid) -Value 'Ext3ForceWriting;CodePage=utf8;' | Out-Null
New-ItemProperty "$k\Volumes" (Key disks\f.uuid) -Value 'Ext3ForceWriting;MountPoint=X:;CodePage=utf8;' | Out-Null
sc.exe start Ext2Fsd; if($LASTEXITCODE){exit 1}
function Dp($s){ $s|Set-Content dp.txt -Encoding ascii; $o=diskpart /s dp.txt; if($LASTEXITCODE){$o} }
function Attach($x){ Dp "select vdisk file=$pwd\disks\$x.vhd`r`nattach vdisk" }
function Detach($x){ Dp "select vdisk file=$pwd\disks\$x.vhd`r`ndetach vdisk" }
function Letters{ $r=@{}; foreach($d in [IO.DriveInfo]::GetDrives()){ if($d.IsReady -and $d.DriveFormat -like 'EXT*'){ $r[$d.VolumeLabel]+=$d.Name.Substring(0,1) } }; $r }
function WaitFor($label,$sec=20){ $t=Get-Date; while(((Get-Date)-$t).TotalSeconds -lt $sec){ $l=(Letters)[$label]; if($l){ "  $label -> $l after $([int]((Get-Date)-$t).TotalSeconds)s" | Out-Host; return $l }; Start-Sleep -Milliseconds 500 }; $null }
function Show($t){ "--- $t"; (Letters).GetEnumerator()|%{"  $($_.Key)=$($_.Value)"} }
"### volumes before"; mountvol | Select-String 'Volume|:\\|NO MOUNT|\*\*\*'
$before=(Get-CimInstance Win32_Volume | ? {$_.FileSystem -notlike 'EXT*'} | sort DeviceID | %{"$($_.DeviceID) $($_.DriveLetter)"})
$old="$pwd\bin\old\Ext2Srv.exe"; $new="$pwd\bin\new\Ext2Srv.exe"
"### baseline: service from master"
sc.exe create Ext2Srv binPath= $old start= demand | Out-Null
Start-Service Ext2Srv; Attach b; Attach a; Start-Sleep 12; Show 'master'
"BASELINE a=$((Letters)['AMBR']) b=$((Letters)['BGPT2']),$((Letters)['BGPT3'])"
mountvol | Select-String 'Volume|:\\|NO MOUNT|\*\*\*'
Detach a; Detach b
# the old service blocks in its pipe thread, end it if it doesn't stop
sc.exe stop Ext2Srv | Out-Null; Start-Sleep 5; Get-Process Ext2Srv -EA 0 | Stop-Process -Force; Start-Sleep 1
"### new service"
sc.exe config Ext2Srv binPath= $new | Out-Null
Attach d; Attach e; Start-Sleep 2
Start-Service Ext2Srv
if($AutoMount){
  $d=WaitFor DBOOT; Check 'disk present before the service starts' ($d.Length -eq 1)
  Attach a; $a=WaitFor AMBR; Check 'MBR 0x83 on arrival' ($a.Length -eq 1)
  if($a){ Check 'read a file' ((Get-Content "${a}:\hello.txt") -eq 'bonjour ext')
    Set-Content "${a}:\w.txt" 'ecrit'; Check 'write a file' ((Get-Content "${a}:\w.txt") -eq 'ecrit') }
  Attach b; $b=WaitFor BGPT2; $b3=WaitFor BGPT3; Check 'GPT linux, 2 partitions' ($b.Length -eq 1 -and $b3.Length -eq 1 -and $b -ne $b3)
  Attach c; $c=WaitFor CBASIC; Start-Sleep 5; Check 'GPT basic data, a single letter' ((Letters)['CBASIC'].Length -eq 1)
  Detach a; Start-Sleep 3; Check 'letter gone after removal' (-not (Letters)['AMBR'] -and -not (Test-Path "${a}:\"))
  Attach a; $a2=WaitFor AMBR; Check "same letter after reconnection ($a/$a2)" ($a2 -and $a -eq $a2)
  Start-Sleep 3; $n1=(mountvol "${a}:\" /L).Trim(); Check "volume name after reconnection $n1" ($n1 -like '*Volume{*' -and [IO.File]::Exists($n1+'hello.txt'))
  Detach a; Attach a; Start-Sleep 6; Check 'quick reconnection' ((Letters)['AMBR'] -eq $a -and (Get-Content "${a}:\w.txt") -eq 'ecrit')
  sc.exe stop Ext2Srv|Out-Null; Start-Sleep 3; $s1=(Letters)|ConvertTo-Json; Start-Service Ext2Srv; Start-Sleep 5; $s2=(Letters)|ConvertTo-Json; "$s1"; Check 'service restart keeps the letters' (((Letters)['AMBR'] -eq $a) -and $s1.Length -eq $s2.Length)
  Detach a; Start-Sleep 4; Check 'letter gone after removal, service restarted in between' (-not (Test-Path "${a}:\") -and "${a}:\" -notin [IO.Directory]::GetLogicalDrives())
  Attach a; $a3=WaitFor AMBR; Start-Sleep 2; $n2=(mountvol "${a3}:\" /L).Trim(); Check "and back ($a3) $n2" ($a3 -eq $a -and $n2 -eq $n1)
  Detach b; Start-Sleep 4; Check 'both partitions gone' (-not (Letters)['BGPT2'] -and "${b}:\" -notin [IO.Directory]::GetLogicalDrives() -and "${b3}:\" -notin [IO.Directory]::GetLogicalDrives())
} else { Attach a; Start-Sleep 12; Check 'AutoMount=0: no letter' (-not (Letters)['AMBR'] -and -not (Letters)['DBOOT']) }
Attach f; $f=WaitFor FLETTER; Check "letter saved in Ext2Mgr is used ($f)" ($f -eq 'X')
Start-Sleep 5
Check 'volume opted out has no letter' (-not (Letters)['EOPTOUT'])
Show 'final'; mountvol | Select-String 'Volume|:\\|NO MOUNT|\*\*\*'
$dup=(Letters).GetEnumerator()|?{$_.Value.Length -gt 1}; Check 'no volume has two letters' (-not $dup)
$after=(Get-CimInstance Win32_Volume | ? {$_.FileSystem -notlike 'EXT*' -and $_.DeviceID -in ($before|%{$_.Split(' ')[0]})} | sort DeviceID | %{"$($_.DeviceID) $($_.DriveLetter)"})
Check 'other volumes unchanged' (-not (Compare-Object $before $after))
$t=Get-Date; sc.exe stop Ext2Srv | Out-Null; while((Get-Service Ext2Srv).Status -ne 'Stopped' -and ((Get-Date)-$t).TotalSeconds -lt 15){Start-Sleep -Milliseconds 200}
"stop: $((Get-Service Ext2Srv).Status) $(((Get-Date)-$t).TotalSeconds)s"
"FAILURES: $fail"; exit $fail
