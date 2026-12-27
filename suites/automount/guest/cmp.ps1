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
# setup part of ci-test.ps1 is run first (dot-sourced up to the marker)
function DB($t){ "--- $t"; $k=Get-Item HKLM:\SYSTEM\MountedDevices; foreach($n in $k.GetValueNames()){ if($n -notmatch 'DosDevices\\[CD]:'){ "  $n = $((($k.GetValue($n))|select -First 12|%{'{0:x2}' -f $_}) -join '')" } }; "  letters: $([IO.Directory]::GetLogicalDrives() -join ' ')" }
function Vol($l){ (mountvol "${l}:\" /L).Trim() }
function Restart-Srv { sc.exe stop Ext2Srv|Out-Null; Start-Sleep 2; Start-Service Ext2Srv; Start-Sleep 4 }
sc.exe create Ext2Srv binPath= "$pwd\bin\new\Ext2Srv.exe" start= demand | Out-Null
# an NTFS disk as the reference
"create vdisk file=$pwd\disks\n.vhd maximum=40 type=fixed`r`nselect vdisk file=$pwd\disks\n.vhd`r`nattach vdisk`r`ncreate partition primary`r`nformat fs=ntfs quick label=NTFSREF"|Set-Content dp.txt -Encoding ascii; diskpart /s dp.txt|Out-Null
Start-Sleep 3
function L($lab){ foreach($d in [IO.DriveInfo]::GetDrives()){ if($d.IsReady -and $d.VolumeLabel -eq $lab){ return $d.Name.Substring(0,1) } }; '-' }
$res=@{AMBR=@();NTFSREF=@()}
Start-Service Ext2Srv; Attach a; Start-Sleep 4; DB "ext=$(L AMBR) ntfs=$(L NTFSREF)"
foreach($p in @('AMBR','R','a'),@('NTFSREF','S','n')){ $lab,$new,$img=$p; $old=L $lab; "##### $lab"
  if($old -eq '-'){ $v=(Get-CimInstance Win32_Volume|? Label -eq $lab).DeviceID; mountvol "${new}:" $v; $old=$new; $new='T' }
  $v=Vol $old; mountvol "${old}:" /D; mountvol "${new}:" $v; Start-Sleep 1; DB "$lab changed to $new : $(L $lab)"
  Restart-Srv; $x=L $lab; "after service restart: $x"; $res[$lab]+=if($x -eq "-"){"none"}elseif($x -eq $new){"kept"}else{"other"}
  Detach $img; Start-Sleep 4; DB "$lab detached"; Attach $img; Start-Sleep 5; $x=L $lab; "after reconnection: $x"; $res[$lab]+=if($x -eq "-"){"none"}elseif($x -eq $new){"kept"}else{"other"}
  Detach $img; Start-Sleep 4; Restart-Srv; Attach $img; Start-Sleep 5; $x=L $lab; "after disconnect + service restart: $x"; $res[$lab]+=if($x -eq "-"){"none"}elseif($x -eq $new){"kept"}else{"other"}
  $c=L $lab; mountvol "${c}:" /D; Start-Sleep 1; DB "$lab letter removed"
  Restart-Srv; $x=L $lab; "removed, after service restart: $x"; $res[$lab]+=if($x -eq "-"){"none"}elseif($x -eq $new){"kept"}else{"other"}
  Detach $img; Start-Sleep 4; Attach $img; Start-Sleep 5; $x=L $lab; DB "removed, after reconnection: $x"; $res[$lab]+=if($x -eq "-"){"none"}else{"other"}
  $v=(Get-CimInstance Win32_Volume|? Label -eq $lab).DeviceID; if(!$v){"no Win32_Volume"}; mountvol "Q:" $v; Start-Sleep 1; $new='Q'; Restart-Srv; Detach $img; Start-Sleep 4; Attach $img; Start-Sleep 5; $x=L $lab; DB "assigned again: $x"; $res[$lab]+=$x; mountvol Q: /D
}
"RESULT ext : $($res.AMBR -join ' ')"; "RESULT ntfs: $($res.NTFSREF -join ' ')"
Check 'same behaviour as NTFS' (($res.AMBR -join ' ') -eq ($res.NTFSREF -join ' '))
"##### mountvol /N"; mountvol /N; Attach d; Start-Sleep 5; Check 'automount disabled in Windows: no letter' ((L DBOOT) -eq '-'); mountvol /E
exit $fail
