if (!(Test-Path HKLM:\SYSTEM\CurrentControlSet\Services\Ext2Fsd)) {
  Import-Certificate -FilePath C:\t\test.cer -CertStoreLocation Cert:\LocalMachine\Root | Out-Null
  Copy-Item C:\t\Ext2Fsd.sys C:\Windows\System32\drivers
  sc.exe create Ext2Fsd type= filesys start= demand binPath= C:\Windows\System32\drivers\Ext2Fsd.sys | Out-Null
  $k = 'HKLM:\SYSTEM\CurrentControlSet\Services\Ext2Fsd'; New-Item "$k\Parameters", "$k\Volumes" -Force | Out-Null
  foreach ($p in @{ AutoMount = 1; CheckingBitmap = 0; Ext3ForceWriting = 1; WritingSupport = 1 }.GetEnumerator()) { New-ItemProperty "$k\Parameters" $p.Key -Value $p.Value -PropertyType DWord -Force | Out-Null }
  New-ItemProperty "$k\Parameters" CodePage -Value utf8 | Out-Null
}
$s = "$(sc.exe start Ext2Fsd | Select-String STATE, FAILED)"
Add-Type -Path C:\t\agent.cs -ReferencedAssemblies System.dll, System.Core.dll
[Agent]::Run("$([Environment]::OSVersion.VersionString) driver: $s dump: $(Test-Path C:\Windows\MEMORY.DMP)")
