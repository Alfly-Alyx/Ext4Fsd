# Shows what the real chkdsk.exe does with volumes that Windows does not know.
# Only for a disposable machine: administrator rights, writes to System32.
$sys = "$env:windir\System32"; $d = "$pwd\disks"
function dp { $args | Set-Content dp.txt; diskpart /s dp.txt | Out-Null }
function attach($x) { dp "select vdisk file=$d\$x.vhd" "attach vdisk"; Start-Sleep 2; dp "select vdisk file=$d\$x.vhd" "select partition 1" "assign letter=X"; Start-Sleep 1; if (-not (Test-Path '\\.\X:')) { cmd /c "mountvol X: /L" | Out-Host } }
function detach($x) { dp "select vdisk file=$d\$x.vhd" "detach vdisk"; Start-Sleep 1 }
function run($title) {
  "### $title :: chkdsk $args"
  $o = 'n' | & "$sys\chkdsk.exe" @args 2>&1; $e = $LASTEXITCODE
  $o | ? { "$_".Trim() -and "$_" -notmatch 'percent|Progress|Stage' } | select -First 14 | % { "    $_" }
  "    => exit $e"
}
foreach ($f in 'ntfs','fat32','exfat') {
  dp "create vdisk file=$d\$f.vhd maximum=100 type=fixed" "select vdisk file=$d\$f.vhd" "attach vdisk" "create partition primary" "format fs=$f quick" "assign letter=X"; Start-Sleep 1; detach $f }
"file version: $((Get-Item $sys\chkdsk.exe).VersionInfo.FileVersion)"
"uraw.dll in a clean Windows: $(Test-Path $sys\uraw.dll)"

"===== A. no uraw.dll"
foreach ($x in 'empty','good','xfs') { attach $x; run "A $x" X:; run "A $x" X: /f; detach $x }
"===== B. only the DLL with the name of the filesystem (uxfs.dll)"
Copy-Item probe.dll $sys\uxfs.dll; attach xfs; run 'B xfs' X:; detach xfs; Remove-Item $sys\uxfs.dll
"===== C. uraw.dll only in the current directory, then in a directory of PATH"
mkdir cwd | Out-Null; Copy-Item probe.dll cwd\uraw.dll; attach empty
Push-Location cwd; run 'C cwd' X:; Pop-Location
$p = $env:PATH; $env:PATH += ";$pwd\cwd"; run 'C PATH' X:; $env:PATH = $p
"===== D. uraw.dll in System32: arguments"
Copy-Item probe.dll $sys\uraw.dll
foreach ($a in @(),@('/f'),@('/r'),@('/x'),@('/v'),@('/f','/v'),@('/b'),@('/i'),@('/c'),@('/scan'),@('/spotfix'),@('/l'),@('/f','/offlinescanandfix'),@('/f','/sdcleanup'),@('/f','/freeorphanedchains'),@('/f','/markclean')) { run 'D' X: @a }
$v = "$(cmd /c 'mountvol X: /L')".Trim()
run 'D volume name' $v.TrimEnd('\')
mkdir mnt | Out-Null; mountvol "$pwd\mnt" $v; run 'D mount point' "$pwd\mnt"; mountvol "$pwd\mnt" /d
"===== E. volume in use"
Add-Type 'using System; using System.Runtime.InteropServices; public class K { [DllImport("kernel32", CharSet=CharSet.Unicode, SetLastError=true)] public static extern Microsoft.Win32.SafeHandles.SafeFileHandle CreateFileW(string n, uint a, uint s, IntPtr p, uint c, uint f, IntPtr t); }'
$h = [K]::CreateFileW('\\.\X:', 2147483648, 3, [IntPtr]::Zero, 3, 0, [IntPtr]::Zero); "handle valid: $(-not $h.IsInvalid)"
run 'E in use' X:; run 'E in use' X: /f; $h.Close()
"===== F. what chkdsk does with the result"
foreach ($r in 0,1) { foreach ($s in 0,1,2,3) { $env:PROBE_RESULT = $r; $env:PROBE_STATUS = $s; run "F returns=$r status=$s" X: } }
Remove-Item env:PROBE_RESULT, env:PROBE_STATUS
"===== G. 32-bit chkdsk"
$o = & "$env:windir\SysWOW64\chkdsk.exe" X: 2>&1; $o | ? { "$_".Trim() } | % { "    $_" }; "    => exit $LASTEXITCODE"
detach empty
"===== H. filesystems of Windows, uraw.dll installed"
foreach ($f in 'ntfs','fat32','exfat') { attach $f; run "H $f" X:; run "H $f" X: /f; detach $f }
"===== I. one uraw.dll that calls the ChkdskEx of a driver"
Copy-Item e2fsck.exe $sys; Copy-Item uext.dll "$env:ProgramFiles\uext.dll"
$env:PROBE_CHAIN = "$env:ProgramFiles\uext.dll"
foreach ($x in 'good','bad','xfs') { attach $x; run "I $x" X:; run "I $x" X: /f; run "I $x again" X:; detach $x }
"===== J. the same with a driver that mounts the volume (Ext2Fsd 0.71)"
Invoke-WebRequest https://www.accum.se/~bosse/ext2fsd/0.71/Ext2Fsd-0.71-setup.exe -OutFile setup.exe
7z x setup.exe -osetup -y -aou | Out-Null
$x64 = Get-ChildItem setup -Recurse -Filter 'Ext2Fsd*.sys' | ? { $b=[IO.File]::ReadAllBytes($_.FullName); $o=[BitConverter]::ToInt32($b,0x3c); [BitConverter]::ToUInt16($b,$o+4) -eq 0x8664 } | select -First 1
Copy-Item $x64.FullName $sys\drivers\Ext2Fsd.sys
sc.exe create Ext2Fsd type= filesys start= demand binPath= $sys\drivers\Ext2Fsd.sys | Out-Null
sc.exe start Ext2Fsd | Select-String STATE
attach good; "filesystem reported by the driver: $([IO.DriveInfo]::new('X').DriveFormat)"; run 'J mounted' X:; run 'J mounted' X: /f; detach good
"===== K. rights on a new key"
New-Item HKLM:\SOFTWARE\VolFormat\Checkers\Test -Force | Out-Null
(Get-Acl HKLM:\SOFTWARE\VolFormat\Checkers\Test).Access | % { "    $($_.IdentityReference) $($_.RegistryRights) $($_.AccessControlType)" }
"FINISHED"; exit 0
