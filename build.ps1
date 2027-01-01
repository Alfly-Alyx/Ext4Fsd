# build.ps1 : builds every version listed in versions.txt (name, branch, what) and puts the signed files in pkg\NAME
$ErrorActionPreference = 'Stop'
mkdir pkg | Out-Null; $top = "$pwd"
$c = New-SelfSignedCertificate -Type CodeSigningCert -Subject 'CN=Ext4Fsd test' -CertStoreLocation Cert:\CurrentUser\My
[IO.File]::WriteAllBytes("$top\pkg\test.cer", $c.Export('Cert'))
$r = (Get-ChildItem 'C:\Program Files\Microsoft Visual Studio\2022\*\VC\Redist\MSVC\14.*' -Directory | ? { Test-Path "$_\x64\Microsoft.VC143.MFC" } | select -Last 1).FullName; "redist $r"
mkdir pkg\redist | Out-Null; Copy-Item "$r\x64\Microsoft.VC143.MFC\*.dll", "$r\x64\Microsoft.VC143.CRT\*.dll" pkg\redist
function Build($p, $plat) { msbuild "$p.vcxproj" /p:Configuration=Release "/p:Platform=$plat" "/p:SolutionDir=$pwd\" /p:SignMode=Off /v:q /nologo | Out-Host; if ($LASTEXITCODE) { throw "$p $plat" } }
# nofo.sys : test driver for the blue screen of issue 97
$kit = 'C:\Program Files (x86)\Windows Kits\10'; $v = (Get-ChildItem "$kit\Include\*\km\ntifs.h" | select -Last 1).Directory.Parent.Name
$bin = (Get-ChildItem 'C:\Program Files\Microsoft Visual Studio\2022\*\VC\Tools\MSVC\*\bin\Hostx64\x64\cl.exe' | select -Last 1).DirectoryName
& "$bin\cl.exe" /nologo /c /kernel /GS- /W3 /O2 /D_AMD64_ /DAMD64 /D_WIN64 /D_WIN32_WINNT=0x0A00 "/I$kit\Include\$v\km" "/I$kit\Include\$v\shared" "/I$kit\Include\$v\km\crt" nofo\nofo.c; if ($LASTEXITCODE) { throw 'nofo' }
& "$bin\link.exe" /nologo /DRIVER /SUBSYSTEM:NATIVE /ENTRY:DriverEntry /NODEFAULTLIB /OUT:pkg\nofo.sys nofo.obj "$kit\Lib\$v\km\x64\ntoskrnl.lib"; if ($LASTEXITCODE) { throw 'nofo' }
$null = Set-AuthenticodeSignature pkg\nofo.sys -Certificate $c -HashAlgorithm SHA256
# vlog.sys : test driver that writes down the device controls of a volume, only for the suite bdegrow
if ($env:ONLY -match 'vlog') {
  & "$bin\cl.exe" /nologo /c /kernel /GS- /W3 /O2 /D_AMD64_ /DAMD64 /D_WIN64 /D_WIN32_WINNT=0x0A00 "/I$kit\Include\$v\km" "/I$kit\Include\$v\shared" "/I$kit\Include\$v\km\crt" vlog\vlog.c; if ($LASTEXITCODE) { throw 'vlog' }
  & "$bin\link.exe" /nologo /DRIVER:WDM /SUBSYSTEM:NATIVE /ENTRY:DriverEntry /NODEFAULTLIB /OUT:pkg\vlog.sys vlog.obj "$kit\Lib\$v\km\x64\ntoskrnl.lib"; if ($LASTEXITCODE) { throw 'vlog' }
  $null = Set-AuthenticodeSignature pkg\vlog.sys -Certificate $c -HashAlgorithm SHA256 }
# the window that formats, from its own project, for the suite format
if ($env:ONLY -match 'volformat') { git clone -q https://github.com/Alfly-Alyx/VolFormat volformat; git -C volformat checkout -q f89e1fd530b113922e28ae5f3202446830f36e2a; if ($LASTEXITCODE) { throw 'volformat' }
  Push-Location volformat; msbuild src\VolFormat.vcxproj /p:Configuration=Release /p:Platform=x64 "/p:SolutionDir=$pwd\" /p:PlatformToolset=v143 /v:q /nologo; if ($LASTEXITCODE) { throw 'volformat' }; Copy-Item build\Release\x64\VolFormat.exe "$top\pkg"; Pop-Location }
# v071 : the published version of Bo, for comparison
mkdir pkg\v071 | Out-Null; Invoke-WebRequest -MaximumRetryCount 6 -RetryIntervalSec 10 https://github.com/bobranten/Ext4Fsd/releases/download/v0.71/Ext2Fsd-0.71-setup.exe -OutFile pkg\v071\Ext2Fsd-setup.exe
7z x -aou -ox071 pkg\v071\Ext2Fsd-setup.exe | Out-Null; 'v0.71 published by Bo' > pkg\v071\commit.txt
foreach ($n in 'Ext2Fsd.sys', 'Ext2Srv.exe', 'Ext2Mgr.exe') { foreach ($f in Get-ChildItem x071 -Recurse -Filter "$([IO.Path]::GetFileNameWithoutExtension($n))*$([IO.Path]::GetExtension($n))") { $b = [IO.File]::ReadAllBytes($f.FullName); if ([BitConverter]::ToUInt16($b, [BitConverter]::ToInt32($b, 60) + 4) -eq 0x8664) { Copy-Item $f.FullName pkg\v071\$n } }; if (!(Test-Path pkg\v071\$n)) { throw "0.71 $n" } }
foreach ($l in Get-Content versions.txt | ? { $_ -and $_ -notlike '#*' -and (!$env:ONLY -or ($_ -split '\s+')[0] -in ($env:ONLY -split ' ')) }) {
  $n, $ref, $what = $l -split '\s+', 3; $out = "$top\pkg\$n"; mkdir $out | Out-Null; $what = $what -split ' '
  git worktree add -q --detach "w\$n" $(if ($ref -match '^[0-9a-f]{7,40}$') { $ref } else { "origin/$ref" }); if ($LASTEXITCODE) { throw $ref }
  Push-Location "w\$n"
  "=== $n : $ref $(git log -1 --format='%h %s')"; git log -1 --format="$ref %h" > "$out\commit.txt"
  # slow: 300 ms between the end of Ext2MountVolume and the completion of the request
  if ('slow' -in $what) { $f = "$pwd\Ext4Fsd\fsctl.c"; $t = [IO.File]::ReadAllText($f); $i = $t.IndexOf('Ext2MountVolume (IN PEXT2_IRP_CONTEXT'); $i = $t.IndexOf("Ext2MountVolume (IN PEXT2_IRP_CONTEXT IrpContext)`r`n{", $i); if ($i -lt 0) { throw 'slow' }
    $k = $t.IndexOf('if (!IrpContext->ExceptionInProgress) {', $i); $t = $t.Insert($k, 'if (NT_SUCCESS(Status)) { LARGE_INTEGER Tick; Tick.QuadPart = -3000000; KeDelayExecutionThread(KernelMode, FALSE, &Tick); } '); [IO.File]::WriteAllText($f, $t); git diff | Out-Host }
  # probe: stop 0xE2 when the volume is closed while a block is still pinned (it would be 0x34 later): block, references, age in ms, number of such blocks
  if ('probe' -in $what) { $f = "$pwd\Ext4Fsd\memory.c"; $t = [IO.File]::ReadAllText($f); $i = $t.IndexOf('Ext2TearDownStream(IN PEXT2_VCB Vcb)'); $k = $t.IndexOf('ExReleaseResourceLite(&Vcb->sbi.s_gd_lock);', $i); if ($i -lt 0 -or $k -lt $i) { throw 'probe' }
    $t = $t.Insert($k, '{ struct rb_node *pn; struct buffer_head *pb = NULL; ULONG_PTR pc = 0; LARGE_INTEGER pt; KeQuerySystemTime(&pt); ExAcquireResourceExclusiveLite(&Vcb->bd.bd_bh_lock, TRUE); for (pn = rb_first(&Vcb->bd.bd_bh_root); pn; pn = rb_next(pn)) { if (!pb) pb = container_of(pn, struct buffer_head, b_rb_node); pc++; } if (pb) KeBugCheckEx(0xE2, (ULONG_PTR)pb->b_blocknr, (ULONG_PTR)(LONG_PTR)atomic_read(&pb->b_count), (ULONG_PTR)((pt.QuadPart - pb->b_ts_creat.QuadPart) / 10000), pc); ExReleaseResourceLite(&Vcb->bd.bd_bh_lock); } '); [IO.File]::WriteAllText($f, $t); git diff | Out-Host }
  # log: log.c writes what each volume was asked for to the debug port of QEMU
  if ('log' -in $what) { $f = "$pwd\Ext4Fsd\include\ext2fs.h"; $t = [IO.File]::ReadAllText($f); $a = "#define Ext2CompleteRequest(Irp, bPrint, PriorityBoost) \`r`n        IoCompleteRequest(Irp, PriorityBoost)"; if (!$t.Contains($a)) { throw 'log' }
    [IO.File]::WriteAllText($f, $t.Replace($a, "VOID Ext2CompleteLogged (IN PIRP Irp, IN CCHAR Boost);`r`n#define Ext2CompleteRequest(Irp, bPrint, PriorityBoost) Ext2CompleteLogged(Irp, (CCHAR)(PriorityBoost))")); [IO.File]::AppendAllText("$pwd\Ext4Fsd\except.c", [IO.File]::ReadAllText("$top\log.c")) }
  # once: once.c stops Windows when the driver completes a request a second time
  if ('once' -in $what) { $f = "$pwd\Ext4Fsd\include\ext2fs.h"; $t = [IO.File]::ReadAllText($f); $a = "#define Ext2CompleteRequest(Irp, bPrint, PriorityBoost) \`r`n        IoCompleteRequest(Irp, PriorityBoost)"; if (!$t.Contains($a)) { throw 'once' }
    [IO.File]::WriteAllText($f, $t.Replace($a, "VOID Ext2CompleteOnce (IN PIRP Irp, IN CCHAR Boost);`r`n#define Ext2CompleteRequest(Irp, bPrint, PriorityBoost) Ext2CompleteOnce(Irp, (CCHAR)(PriorityBoost))")); [IO.File]::AppendAllText("$pwd\Ext4Fsd\except.c", [IO.File]::ReadAllText("$top\once.c")) }
  if ('sys' -in $what -or 'setup' -in $what) { Build Ext4Fsd\Ext4Fsd x64
    $s = (Get-ChildItem . -Recurse -Filter Ext2Fsd.sys | select -First 1).FullName; Copy-Item $s $out; Get-ChildItem . -Recurse -Filter Ext2Fsd.pdb | select -First 1 | Copy-Item -Destination $out
    $null = Set-AuthenticodeSignature "$out\Ext2Fsd.sys" -Certificate $c -HashAlgorithm SHA256; if (!(Get-AuthenticodeSignature "$out\Ext2Fsd.sys").SignerCertificate) { throw 'signature' } }
  if ('srv' -in $what) { Build Ext2Srv\Ext2Srv x64; Copy-Item (Get-ChildItem Ext2Srv -Recurse -Filter Ext2Srv.exe | select -First 1).FullName $out }
  if ('uext' -in $what) { Build Ext2Fmt\uext x64; Copy-Item (Get-ChildItem Ext2Fmt -Recurse -Filter uext.dll | select -First 1).FullName $out }
  if ('key' -in $what) { Build Ext2Key\extkey x64; Copy-Item Ext2Key\Release\x64\extkey.dll $out }
  if ('defrag' -in $what -or 'dfg' -in $what) { Build Ext2Defrag\Ext2Defrag x64; Copy-Item Ext2Defrag\Release\x64\Ext2Defrag.exe $out }
  if ('mgr' -in $what) { Build Ext2Mgr\Ext2Mgr x64; Copy-Item Ext2Mgr\Release\x64\Ext2Mgr.exe $out }
  if ('setup' -in $what) {   # all the programs, suites/place.ps1 puts them in place
    foreach ($x in 'Ext2Srv\Ext2Srv', 'Ext2Fmt\uext', 'Ext2Mgr\Ext2Mgr') { if (Test-Path "$x.vcxproj") { Build $x x64 } }
    if (Test-Path Ext2Fmt) { Copy-Item Ext2Fmt\Release\x64\uext.dll $out }; if (Test-Path Ext2Fsck) { Copy-Item "$top\e2fsck\x64\e2fsck.exe" $out }
    Copy-Item Ext4Fsd\Ext2Fsd.inf, Ext2Srv\Release\x64\Ext2Srv.exe, Ext2Mgr\Release\x64\Ext2Mgr.exe $out; Copy-Item $top\pkg\redist\vcruntime140.dll, $top\pkg\redist\vcruntime140_1.dll, $top\pkg\redist\mfc140.dll $out }
  if ($what[0] -like 'uses=*') { $what[0].Substring(5) | Set-Content "$out\uses" -NoNewline }
  Pop-Location }
Get-ChildItem pkg -Recurse -File | % { "$($_.FullName.Substring($top.Length)) $($_.Length)" }
