if (!(Test-Path HKLM:\SYSTEM\CurrentControlSet\Services\Ext2Fsd)) {
  Import-Certificate C:\t\test.cer Cert:\LocalMachine\Root | Out-Null
  Copy-Item C:\t\Ext2Fsd.sys C:\Windows\System32\drivers
  sc.exe create Ext2Fsd type= filesys start= demand binPath= C:\Windows\System32\drivers\Ext2Fsd.sys | Out-Null
  $k = 'HKLM:\SYSTEM\CurrentControlSet\Services\Ext2Fsd'; New-Item "$k\Parameters", "$k\Volumes" -Force | Out-Null
  foreach ($p in @{ AutoMount = 1; CheckingBitmap = 0; Ext3ForceWriting = 1; WritingSupport = 1 }.GetEnumerator()) { New-ItemProperty "$k\Parameters" $p.Key -Value $p.Value -PropertyType DWord -Force | Out-Null }
  $e = 'HKLM:\SYSTEM\CurrentControlSet\Services\EventLog\System\Ext2Fsd'; New-Item $e -Force | Out-Null; New-ItemProperty $e EventMessageFile -Value '%SystemRoot%\System32\IoLogMsg.dll' -PropertyType ExpandString | Out-Null; New-ItemProperty $e TypesSupported -Value 7 -PropertyType DWord | Out-Null
  New-ItemProperty "$k\Volumes" '{11-11-11-11-22-22-33-33-44-44-55-55-55-55-55-55}' -Value 'WritingSupport;Ext3ForceWriting;CodePage=utf8;uid=1000;gid=1000' -PropertyType String -Force | Out-Null
  New-ItemProperty "$k\Parameters" CodePage -Value utf8 | Out-Null
}
$s = "$(sc.exe start Ext2Fsd | Select-String STATE, FAILED)"
Add-Type -Path C:\t\agent.cs, C:\t\leak.cs -ReferencedAssemblies System.dll, System.Core.dll
[Agent]::Run("$([Environment]::OSVersion.VersionString) driver: $s dump: $(Test-Path C:\Windows\MEMORY.DMP)")
