# build.ps1 : compiles the version of version.txt once for all the tests, and the variants that a test needs.
# up\common: what doesn't change; up\std, up\memory...: the driver. Current directory: the sources. ci: this branch
$ErrorActionPreference = 'Stop'; $ProgressPreference = 'SilentlyContinue'; $top = "$pwd"; $sha = git rev-parse HEAD
git log -1 --oneline; mkdir up\common -Force | Out-Null
function build($dir, $p) { msbuild "$dir\$p" /p:Configuration=Release /p:Platform=x64 "/p:SolutionDir=$dir\" /p:SignMode=Off /v:m /nologo; if ($LASTEXITCODE) { throw "FAILED $p" } }
foreach ($p in 'Ext2Srv', 'Ext2Mgr', 'Ext2Defrag') { build $top "$p\$p.vcxproj"; Copy-Item (Get-ChildItem $p -Recurse -Filter "$p.exe" | select -First 1).FullName up\common }
Get-ChildItem 'C:\Program Files*\Microsoft Visual Studio\2022\*\VC\Redist\MSVC' -Recurse -Include mfc140.dll, vcruntime140.dll, vcruntime140_1.dll | ? { $_.FullName -match '\\x64\\Microsoft' } | Copy-Item -Destination up\common
git clone -q --depth 1 https://github.com/Alfly-Alyx/VolFormat vf; $v = (Get-ChildItem vf -Recurse -Filter defrag.vcxproj | select -First 1).FullName
msbuild $v "/p:SolutionDir=$top\vf\" /p:Configuration=Release /p:Platform=x64 /p:PlatformToolset=v143 /v:m /nologo; if ($LASTEXITCODE) { throw 'FAILED defrag.com' }
Copy-Item (Get-ChildItem vf -Recurse -Filter defrag.com | select -First 1).FullName up\common\volformat.com
$c = New-SelfSignedCertificate -Type CodeSigningCert -Subject 'CN=Ext4Fsd test' -CertStoreLocation Cert:\CurrentUser\My
[IO.File]::WriteAllBytes("$top\up\common\test.cer", $c.Export('Cert'))
foreach ($n in Get-Content ci\batch\plan.txt | ? { $_ -match '^[a-z0-9]+\|' } | % { $_.Split('|')[2] } | Sort-Object -Unique) {
  "##### $n"; git worktree add -q -f --detach "$top\w-$n" $sha; $s = "$top\w-$n"
  if ($n -in 'memory', 'shortage') { python ci\journal\faults.py $s $n } elseif ($n -like 'aim*') { python ci\journal\aims.py $s $n } elseif ($n -eq 'strace') { python ci\write-error\trace.py $s } elseif ($n -eq 'forget') { python ci\write-error\forget.py $s } elseif ($n -ne 'std') { throw "unknown driver $n" }
  if ($LASTEXITCODE) { throw "FAILED patch $n" }
  git -C $s diff --stat; if ($n -ne 'std' -and !(git -C $s diff --name-only)) { throw "nothing changed for $n" }
  build $s 'Ext4Fsd\Ext4Fsd.vcxproj'; mkdir "up\$n" | Out-Null
  foreach ($f in 'Ext2Fsd.sys', 'Ext2Fsd.pdb') { Copy-Item (Get-ChildItem $s -Recurse -Filter $f | select -First 1).FullName "up\$n" }
  Set-AuthenticodeSignature "up\$n\Ext2Fsd.sys" -Certificate $c -HashAlgorithm SHA256 | fl Status, StatusMessage
  if ((Get-AuthenticodeSignature "up\$n\Ext2Fsd.sys").SignerCertificate -eq $null) { throw 'not signed' }
}
dir up -Recurse | select FullName, Length | ft -AutoSize; if ((dir up\common).Count -lt 8) { throw 'a file is missing' }
