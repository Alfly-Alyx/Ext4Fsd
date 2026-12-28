# build.ps1 : builds every version listed in versions.txt (name, branch, what) and puts the signed files in pkg\NAME
$ErrorActionPreference = 'Stop'
mkdir pkg | Out-Null; $top = "$pwd"
$c = New-SelfSignedCertificate -Type CodeSigningCert -Subject 'CN=Ext4Fsd test' -CertStoreLocation Cert:\CurrentUser\My
[IO.File]::WriteAllBytes("$top\pkg\test.cer", $c.Export('Cert'))
$r = (Get-ChildItem 'C:\Program Files\Microsoft Visual Studio\2022\*\VC\Redist\MSVC\14.*' -Directory | ? { Test-Path "$_\x64\Microsoft.VC143.MFC" } | select -Last 1).FullName; "redist $r"
mkdir pkg\redist | Out-Null; Copy-Item "$r\x64\Microsoft.VC143.MFC\*.dll", "$r\x64\Microsoft.VC143.CRT\*.dll" pkg\redist
$mk = 'C:\Program Files (x86)\NSIS\makensis.exe'; if (!(Test-Path $mk)) { choco install nsis -y | Select-Object -Last 3 }
function Build($p, $plat) { msbuild "$p.vcxproj" /p:Configuration=Release "/p:Platform=$plat" "/p:SolutionDir=$pwd\" /p:SignMode=Off /v:q /nologo | Out-Host; if ($LASTEXITCODE) { throw "$p $plat" } }
# nofo.sys : test driver for the blue screen of issue 97
$kit = 'C:\Program Files (x86)\Windows Kits\10'; $v = (Get-ChildItem "$kit\Include\*\km\ntifs.h" | select -Last 1).Directory.Parent.Name
$bin = (Get-ChildItem 'C:\Program Files\Microsoft Visual Studio\2022\*\VC\Tools\MSVC\*\bin\Hostx64\x64\cl.exe' | select -Last 1).DirectoryName
& "$bin\cl.exe" /nologo /c /kernel /GS- /W3 /O2 /D_AMD64_ /DAMD64 /D_WIN64 /D_WIN32_WINNT=0x0A00 "/I$kit\Include\$v\km" "/I$kit\Include\$v\shared" "/I$kit\Include\$v\km\crt" nofo\nofo.c; if ($LASTEXITCODE) { throw 'nofo' }
& "$bin\link.exe" /nologo /DRIVER /SUBSYSTEM:NATIVE /ENTRY:DriverEntry /NODEFAULTLIB /OUT:pkg\nofo.sys nofo.obj "$kit\Lib\$v\km\x64\ntoskrnl.lib"; if ($LASTEXITCODE) { throw 'nofo' }
$null = Set-AuthenticodeSignature pkg\nofo.sys -Certificate $c -HashAlgorithm SHA256
# VolRepair.exe : asks for the repair when the driver has written event 55
git clone -q -b repair-window https://github.com/Alfly-Alyx/VolFormat vf; git -C vf checkout -q 1ac65d1; if ($LASTEXITCODE) { throw "1ac65d1" }; git -C vf log -1 --format='VolFormat %h'; msbuild vf\repair\repair.vcxproj /p:Configuration=Release /p:Platform=x64 "/p:SolutionDir=$top\vf\" /v:q /nologo; if ($LASTEXITCODE) { throw 'VolRepair' }
Copy-Item vf\build\Release\x64\VolRepair.exe, vf\repair\task.xml pkg
# v071 : the published version of Bo, for comparison
mkdir pkg\v071 | Out-Null; Invoke-WebRequest -MaximumRetryCount 6 -RetryIntervalSec 10 https://github.com/bobranten/Ext4Fsd/releases/download/v0.71/Ext2Fsd-0.71-setup.exe -OutFile pkg\v071\Ext2Fsd-setup.exe
7z x -aou -ox071 pkg\v071\Ext2Fsd-setup.exe | Out-Null; 'v0.71 published by Bo' > pkg\v071\commit.txt
foreach ($n in 'Ext2Fsd.sys', 'Ext2Srv.exe', 'Ext2Mgr.exe') { foreach ($f in Get-ChildItem x071 -Recurse -Filter "$([IO.Path]::GetFileNameWithoutExtension($n))*$([IO.Path]::GetExtension($n))") { $b = [IO.File]::ReadAllBytes($f.FullName); if ([BitConverter]::ToUInt16($b, [BitConverter]::ToInt32($b, 60) + 4) -eq 0x8664) { Copy-Item $f.FullName pkg\v071\$n } }; if (!(Test-Path pkg\v071\$n)) { throw "0.71 $n" } }
foreach ($l in Get-Content versions.txt | ? { $_ -and $_ -notlike '#*' }) {
  $n, $ref, $what = $l -split '\s+', 3; $out = "$top\pkg\$n"; mkdir $out | Out-Null; $what = $what -split ' '
  git worktree add -q --detach "w\$n" "origin/$ref"; if ($LASTEXITCODE) { throw $ref }
  Push-Location "w\$n"; "=== $n : $ref $(git log -1 --format='%h %s')"; git log -1 --format="$ref %h" > "$out\commit.txt"
  if ('sys' -in $what -or 'setup' -in $what) { Build Ext4Fsd\Ext4Fsd x64
    $s = (Get-ChildItem . -Recurse -Filter Ext2Fsd.sys | select -First 1).FullName; Copy-Item $s $out; Get-ChildItem . -Recurse -Filter Ext2Fsd.pdb | select -First 1 | Copy-Item -Destination $out
    $null = Set-AuthenticodeSignature "$out\Ext2Fsd.sys" -Certificate $c -HashAlgorithm SHA256; if (!(Get-AuthenticodeSignature "$out\Ext2Fsd.sys").SignerCertificate) { throw 'signature' } }
  if ('srv' -in $what) { Build Ext2Srv\Ext2Srv x64; Copy-Item (Get-ChildItem Ext2Srv -Recurse -Filter Ext2Srv.exe | select -First 1).FullName $out }
  if ('uext' -in $what) { Build Ext2Fmt\uext x64; Copy-Item (Get-ChildItem Ext2Fmt -Recurse -Filter uext.dll | select -First 1).FullName $out }
  if ('mgr' -in $what) { Build Ext2Mgr\Ext2Mgr x64; Copy-Item Ext2Mgr\Release\x64\Ext2Mgr.exe $out }
  if ('setup' -in $what) {
    foreach ($a in 'x64', 'Win32') { foreach ($x in 'Ext2Srv\Ext2Srv', 'Ext2Fmt\uext', 'Ext2Mgr\Ext2Mgr') { if (Test-Path "$x.vcxproj") { Build $x $a } } }
    if (Test-Path Ext2Fsck) { mkdir Ext2Fsck\Release -Force | Out-Null; Copy-Item "$top\e2fsck\*" Ext2Fsck\Release -Recurse -Force; Copy-Item Ext2Fsck\Release\x64\e2fsck.exe $out }
    mkdir drivers\Release\x64, drivers\Release\x86 -Force | Out-Null; Copy-Item "$out\Ext2Fsd.sys" drivers\Release\x64 -Force; 'the WDK has no x86' > drivers\Release\x86\Ext2Fsd.sys
    $e = [Text.Encoding]::Latin1; [IO.File]::WriteAllBytes("$pwd\Setup\ext2fsd.nsi", $e.GetBytes($e.GetString([IO.File]::ReadAllBytes("$pwd\Setup\ext2fsd.nsi")).Replace('C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Redist\MSVC\14.42.34433', $r)))
    & $mk /INPUTCHARSET CP1252 /V2 Setup\ext2fsd.nsi; if ($LASTEXITCODE) { throw 'makensis' }
    if (Test-Path Ext2Fmt) { Copy-Item Ext2Fmt\Release\x64\uext.dll $out }
    Copy-Item Setup\Ext2Fsd-setup.exe, Ext2Srv\Release\x64\Ext2Srv.exe, Ext2Mgr\Release\x64\Ext2Mgr.exe $out }
  if ($what[0] -like 'uses=*') { $what[0].Substring(5) | Set-Content "$out\uses" -NoNewline }
  Pop-Location }
Get-ChildItem pkg -Recurse -File | % { "$($_.FullName.Substring($top.Length)) $($_.Length)" }
