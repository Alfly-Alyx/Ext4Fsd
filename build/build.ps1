# compiles every project of the branches in refs.txt, for x64, and the driver for Win32 as well
param([int]$Part, [int]$Parts)
$bad = @(); $i = 0; $top = "$pwd"
foreach ($ref in Get-Content build\refs.txt | ? { $_ -and $_ -notlike '#*' }) {
  if (($i++ % $Parts) -ne $Part) { continue }
  git worktree add -q --detach "$top\w$i" "origin/$ref"; if ($LASTEXITCODE) { $bad += "$ref : no branch"; continue }
  Push-Location "$top\w$i"; "=== $ref $(git log -1 --format='%h %s')"
  foreach ($x in 'Ext4Fsd\Ext4Fsd x64 Release', 'Ext4Fsd\Ext4Fsd x64 Debug', 'Ext4Fsd\Ext4Fsd Win32 Release', 'Ext2Srv\Ext2Srv x64 Release', 'Ext2Mgr\Ext2Mgr x64 Release', 'Ext2Fmt\uext x64 Release', 'Ext2Key\extkey x64 Release', 'Ext2Defrag\Ext2Defrag x64 Release') {
    $p, $plat, $c = $x -split ' '; if (!(Test-Path "$p.vcxproj")) { continue }
    $o = msbuild "$p.vcxproj" "/p:Configuration=$c" "/p:Platform=$plat" "/p:SolutionDir=$pwd\" /p:SignMode=Off /v:m /nologo 2>&1
    if ($LASTEXITCODE) { $bad += "$ref : $x"; "FAILED $x"; $o | ? { "$_" -match 'error|warning' } | select -Unique -First 40 } else { "ok $x, warnings: $(($o | ? { "$_" -match ' warning ' } | select -Unique).Count)"; $o | ? { "$_" -match ' warning ' } | select -Unique -First 5 } }
  Pop-Location; Remove-Item -Recurse -Force "$top\w$i" -EA 0 }
"===== $($bad.Count) failed"; $bad; exit [int]($bad.Count -gt 0)
