. C:\t\note.ps1
trap { Note "ERROR $_ line $($_.InvocationInfo.ScriptLineNumber)"; continue }
$step = [int](Get-Content C:\t\step); Set-Content C:\t\step ($step + 1)
Start-Sleep 25
function Num($s) { (Get-Disk | ? { $_.SerialNumber -and $_.SerialNumber.Trim() -eq $s }).Number }
Add-Type -TypeDefinition @'
using System; using System.IO.Pipes; using System.Text; using System.Runtime.InteropServices;
public static class M { [DllImport("kernel32", CharSet=CharSet.Unicode)] static extern int QueryDosDeviceW(string n, StringBuilder b, int l);
 [DllImport("kernel32", CharSet=CharSet.Unicode)] static extern bool DeleteVolumeMountPointW(string n);
 public static string Dev(string l) { var b = new StringBuilder(300); return QueryDosDeviceW(l + ":", b, 300) > 0 ? b.ToString() : ""; }
 // the same request as Ext2Mgr
 static string Pipe(uint cmd, uint flags, string l, string dev) { var n = Encoding.ASCII.GetBytes(dev + "\0"); var b = new byte[28 + n.Length];
  Array.Copy(BitConverter.GetBytes(0xBAD0BAD8u), 0, b, 0, 4); Array.Copy(BitConverter.GetBytes(cmd), 0, b, 8, 4); Array.Copy(BitConverter.GetBytes(b.Length), 0, b, 12, 4);
  Array.Copy(BitConverter.GetBytes(flags), 0, b, 20, 4); b[24] = (byte)l[0]; Array.Copy(n, 0, b, 28, n.Length);
  using (var p = new NamedPipeClientStream(".", "EXT2MGR_PSRV", PipeDirection.InOut)) { p.Connect(5000); p.Write(b, 0, b.Length); var a = new byte[4096]; int r = 0; while (r < 26) { int k = p.Read(a, r, a.Length - r); if (k == 0) break; r += k; } return "result " + a[25]; } }
 [DllImport("kernel32", CharSet=CharSet.Unicode, SetLastError=true)] static extern bool GetVolumeInformationW(string r, IntPtr a, int b, IntPtr c, IntPtr d, IntPtr e, StringBuilder fs, int f);
 public static string Probe(string s, string v) { if (v == null) return null; string r = null; var t = new System.Threading.Thread(() => { var b = new StringBuilder(50); r = GetVolumeInformationW(v, IntPtr.Zero, 0, IntPtr.Zero, IntPtr.Zero, IntPtr.Zero, b, 50) ? b.ToString() : "error " + Marshal.GetLastWin32Error(); }); t.IsBackground = true; t.Start(); t.Join(5000); return s + " " + v + ": " + (r ?? "NO ANSWER"); }
 public static string Add(string l, string dev) { return Pipe(0xBAD00002, 1, l, dev); }
 public static string Remove(string l) { string r = Pipe(0xBAD00003, 7, l, Dev(l)); return r + ", DeleteVolumeMountPoint " + DeleteVolumeMountPointW(l + ":\\"); } }
'@
function Letters($s) { (Get-Partition -DiskNumber (Num $s) | % AccessPaths | ? { $_ -match '^[A-Z]:.$' }) -join ' ' }
function Mgr($t, $s) { Note "Ext2Mgr $s : $t" }
function State($t, $list) { Note "--- $t"
  foreach ($s in $list) { $n = Num $s; $k = Get-Disk $n; $p = Get-Partition -DiskNumber $n -ErrorAction SilentlyContinue | ? Type -ne Reserved | select -First 1
    $a = ($p.AccessPaths | ? { $_ } | % { $_ -replace '\\\\\?\\Volume\{.*', 'name' }) -join ' '
    $w = '-'; $r = ($p.AccessPaths | ? { $_ -and $_ -notlike '\\?\*' } | select -First 1); $fs = ''
    if ($r) { try { [IO.File]::WriteAllText("$($r)w.txt", $t); $w = 'write ok' } catch { $w = "write: $($_.Exception.InnerException.Message -replace '[''"].*[''"]', '..')" }
      try { $w += ', root read ' + @([IO.Directory]::GetFileSystemEntries($r)).Count } catch { $w += ", read: $($_.Exception.InnerException.Message)" } }
    Note ("{0,-6} [{1}] {2} | offline={3} ro={4} hidden={5} nolet={6} {7}" -f $s, $a, $w, $k.IsOffline, $k.IsReadOnly, $p.IsHidden, $p.NoDefaultDriveLetter, $p.OperationalStatus) } }
function Hang($t) { Note "FAIL hang in $t"
  foreach ($n in 'diskpart', 'vds', 'vdsldr', 'Ext2Srv', 'powershell', 'mountvol') { foreach ($p in Get-Process $n -ErrorAction SilentlyContinue) { Note "  $n $($p.Id): $(($p.Threads | % { "$($_.ThreadState)/$($_.WaitReason)" } | group | % { "$($_.Count) $($_.Name)" }) -join ', ')" } }
  foreach ($s in $all) { $l = (Get-Item "C:\t\vol_$s" -ErrorAction SilentlyContinue); $r = [M]::Probe($s, $script:names[$s]); if ($r) { Note "  $r" } } }
function DiskP { Remove-Item C:\t\o.txt -ErrorAction SilentlyContinue; $p = Start-Process diskpart '/s C:\t\dp.txt' -PassThru -RedirectStandardOutput C:\t\o.txt -WindowStyle Hidden
  if (!$p.WaitForExit(60000)) { Note "  so far: $((Get-Content C:\t\o.txt) -join ' / ')"; Hang 'diskpart'; if (!$p.WaitForExit(60000)) { Note '  still hanging after 2 minutes'; $p.Kill() } else { Note '  ended after more than 1 minute' } }
  Get-Content C:\t\o.txt }
function Dp($s, $cmd) { @("select disk $(Num $s)", 'select partition 1') + $cmd | Set-Content C:\t\dp.txt; $o = DiskP | ? { $_ -match 'succe|rror|fail|cannot|not ' }; Note "diskpart $s $($cmd -join '; '): $($o -join ' / ')"
  if ($s[0] -eq 'E' -and ($o -join ' ') -notmatch 'success') { # the storage API, used by PowerShell
    try { $a = @{ DiskNumber = (Num $s); PartitionNumber = 1; ErrorAction = 'Stop' }; $l = (Letters $s) -replace '\\'
      if ($cmd[0] -match 'letter=(.)') { Set-Partition @a -NewDriveLetter $Matches[1] } elseif ($cmd[0] -match 'mount=(.*)') { Add-PartitionAccessPath @a -AccessPath $Matches[1] }
      elseif ($cmd[0] -eq 'assign') { Add-PartitionAccessPath @a -AssignDriveLetter } else { Remove-PartitionAccessPath @a -AccessPath $l }
      Note "PowerShell $s $cmd ok" } catch { Note "PowerShell $s $cmd : $_" } } }
$base = 'EBASE', 'NBASE', 'FBASE'; $mbr = 'EMBR', 'NMBR', 'FMBR'; $all = 'EBASE','NBASE','FBASE','EMBR','NMBR','FMBR','ENOLET','NNOLET','FNOLET','EHIDE','NHIDE','FHIDE','ERO','NRO','FRO','ETMP','ESAV','EOPT'
Note "##### boot $step, services: $((Get-Service Ext2Srv).Status) driver $((sc.exe query Ext2Fsd | Select-String STATE) -replace '\s+',' ')"
$mode = Get-Content C:\t\mode -ErrorAction SilentlyContinue
$names = @{}; foreach ($s in $all) { $names[$s] = Get-Partition -DiskNumber (Num $s) -ErrorAction SilentlyContinue | % AccessPaths | ? { $_ -like '\\?\Vol*' } | select -First 1 }
if ($mode -eq 'loop') { # removes the letter of NTFS and FAT32 disks just after writing to all the ext4 disks
  $ext = $all | ? { $_[0] -eq 'E' -and $_ -ne 'ERO' }
  if ($step -eq 1) { State 'start' $all; Dp NBASE @('assign letter=S'); Dp FBASE @('assign letter=T'); Restart-Computer -Force; exit }
  $r = $ext | % { $l = (Letters $_) -split ' ' | select -First 1; if ($l) { $l } }; Note "ext letters: $r"; State 'after restart' $ext
  $hung = 0; $n = 0
  foreach ($i in 1..12) { foreach ($d in 'NBASE', 'FBASE') { $n++; $k = "$step-$i-$d"
    foreach ($l in $r) { try { [IO.Directory]::CreateDirectory("$l\d$k") | Out-Null; foreach ($f in 1..60) { [IO.File]::WriteAllText("$l\d$k\$f.txt", 'x' * 3000) } } catch { Note "write $l : $($_.Exception.InnerException.Message)" } }
    $s = (0, 1, 3, 6)[$i % 4]; Start-Sleep $s; $w = [Diagnostics.Stopwatch]::StartNew(); "select disk $(Num $d)", 'select partition 1', 'remove' | Set-Content C:\t\dp.txt
    $p = Start-Process diskpart '/s C:\t\dp.txt' -PassThru -WindowStyle Hidden; if (!$p.WaitForExit(90000)) { Note "FAIL round $k : diskpart hangs"; $hung++; break }
    $t = [int]$w.Elapsed.TotalSeconds; $left = Letters $d; if ($left) { Note "FAIL round $k : letter still $left" } elseif ($t -gt 20) { Note "round $k : slow, $t s" }
    "select disk $(Num $d)", 'select partition 1', "assign letter=$(@{ NBASE = 'S'; FBASE = 'T' }[$d])" | Set-Content C:\t\dp.txt; $p = Start-Process diskpart '/s C:\t\dp.txt' -PassThru -WindowStyle Hidden; if (!$p.WaitForExit(90000)) { Note "FAIL round $k : diskpart hangs when assigning"; $hung++; break } }
    if ($hung) { break } }
  Note "boot $step : $n letters removed, $hung hangs"; foreach ($l in $r) { $c = @([IO.Directory]::GetFiles("$l\", '*.txt', 'AllDirectories')).Count; Note "$l files $c" }
  if ($hung -or $step -eq 4) { Note ' FIN'; exit }
  Restart-Computer -Force; exit }
switch ($step) {
 1 { State 'first start with the service' $all
     foreach ($s in 'EBASE', 'NBASE') { "select disk $(Num $s)", 'select partition 1', 'detail partition', 'assign' | Set-Content C:\t\dp.txt; diskpart /s C:\t\dp.txt | ? { $_.Trim() } | select -Skip 3 | % { Note "  | $_" } }
     $l = (Letters 'ETMP')[0]; $script:d = [M]::Dev("$l"); Mgr "remove $l, $d : $([M]::Remove("$l"))" ETMP; Mgr "add X : $([M]::Add('X', $d))" ETMP
     $n = Num 'EOPT'; $v = 65..90 | % { [M]::Dev([string][char]$_) }
     $o = (Get-CimInstance Win32_DiskDrive | ? Index -eq $n).Index; $d = 1..60 | % { "\Device\HarddiskVolume$_" } | ? { $x = & C:\t\volnum.ps1 $_; $x -eq $n } | select -First 1
     Mgr "add Q for $d : $([M]::Add('Q', $d))" EOPT; Start-Sleep 5; Note "Q = $([M]::Dev('Q')), X = $([M]::Dev('X'))"
     Set-Partition -DiskNumber (Num 'ESAV') -PartitionNumber 1 -NewDriveLetter Z
     $i = 0; foreach ($s in $base) { Dp $s @("assign letter=$('RST'[$i])"); $i++ }
     $i = 0; foreach ($s in $mbr) { try { Set-Partition -DiskNumber (Num $s) -PartitionNumber 1 -NewDriveLetter ('UVW'[$i]) -ErrorAction Stop; Note "Set-Partition $s ok" } catch { Note "Set-Partition $s : $_" }; $i++ }
     foreach ($s in 'ENOLET','NNOLET','FNOLET') { Dp $s @('assign') }
     State 'letters changed' $all }
 2 { State 'after restart' $all
     if ($mode -eq 'nosrv') { Stop-Service Ext2Srv; Note 'service stopped' }
     if ($mode -eq 'ntfsfirst') { Remove-PartitionAccessPath -DiskNumber (Num 'NBASE') -PartitionNumber 1 -AccessPath 'S:'; Note 'PowerShell NBASE remove ok'; Dp FBASE @('remove') }
     foreach ($s in 'NBASE', 'FBASE', 'EBASE') { Dp $s @('remove') }
     foreach ($s in $mbr) { $l = (Get-Partition -DiskNumber (Num $s)).DriveLetter; try { Remove-PartitionAccessPath -DiskNumber (Num $s) -PartitionNumber 1 -AccessPath "${l}:" -ErrorAction Stop; Note "Remove-PartitionAccessPath $s ok" } catch { Note "Remove $s : $_" } }
     Mgr "Q = '$([M]::Dev('Q'))' ; remove X : $([M]::Remove('X'))" ETMP; Remove-PartitionAccessPath -DiskNumber (Num 'ESAV') -PartitionNumber 1 -AccessPath 'Z:'
     if ($mode -in 'hang', 'dataloss') { Note ' FIN'; exit }
     State 'letters removed' ($base + $mbr + 'ETMP' + 'ESAV') }
 3 { State 'after restart' ($base + $mbr + 'ETMP' + 'ESAV')
     foreach ($s in $base) { mkdir "C:\mnt\$s" -Force | Out-Null; Dp $s @("assign mount=C:\mnt\$s") }
     State 'mounted in a folder' $base }
 4 { State 'after restart' $base
     $i = 0; foreach ($s in $base) { Dp $s @("assign letter=$('RST'[$i])"); $i++ }
     foreach ($s in $mbr) { Dp $s @('assign') }
     foreach ($s in $mbr) { Set-Disk (Num $s) -IsOffline $true }; Start-Sleep 5; State 'offline' $mbr
     foreach ($s in $base) { Set-Disk (Num $s) -IsReadOnly $true }; Start-Sleep 5; State 'disk read-only' $base }
 5 { State 'after restart, offline and read-only' ($mbr + $base)
     foreach ($s in $mbr) { Set-Disk (Num $s) -IsOffline $false }; Start-Sleep 6; State 'online again' $mbr
     foreach ($s in $base) { Set-Disk (Num $s) -IsReadOnly $false }; Start-Sleep 6; State 'writable again' $base }
 6 { State 'after restart' $all; Note ' FIN' }
}
if ($step -lt 6) { Restart-Computer -Force }
