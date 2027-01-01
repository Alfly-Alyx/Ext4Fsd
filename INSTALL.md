# Installing the driver by hand

[Français](INSTALL.fr.md)

There is no installation program. These steps put the files in place and register them. They are for 64-bit Windows 10 and 11 on Intel or AMD processors (x64).

## What you need

A driver that you build yourself is not signed by Microsoft. Windows only loads it in test signing mode: turn off Secure Boot in the firmware, run `bcdedit /set testsigning on` as administrator and restart. This lowers the protection of the computer, so a virtual machine is the best place for it.

Put these files in a new directory `C:\Program Files\Ext2Fsd`. The projects of `Ext4Fsd.sln` write them to their directory `Release\x64`, the driver to `drivers\Release\x64`.

| File | Built by | Purpose |
|---|---|---|
| `Ext2Fsd.sys` | `Ext4Fsd` | the driver |
| `Ext2Fsd.inf` | in `Ext4Fsd`, not built | registers the driver |
| `Ext2Srv.exe` | `Ext2Srv` | service that assigns the drive letters |
| `Ext2Mgr.exe` | `Ext2Mgr` | shows the disks and changes the settings |
| `Ext2Defrag.exe` | `Ext2Defrag` | defragments hard disks and trims SSDs |
| `uext.dll` | `Ext2Fmt` | lets `format` and `chkdsk` of Windows use ext2, ext3 and ext4 |
| `e2fsck.exe` | `Ext2Fsck/build.sh` | checks and repairs the volumes |
| `resize2fs.exe` | `Ext2Fsck/build.sh` | makes the volumes bigger or smaller, for `Ext2Mgr.exe` and, with `Ext2Srv.exe`, for Disk Management and diskpart |
| `e2fsck-licenses.txt` | `Ext2Fsck/licenses.txt`, renamed | licenses of `e2fsck.exe` and `resize2fs.exe` and where to get their source code, keep it with the programs |
| `extkey.dll` | `Ext2Key` | adds Unlock and Lock to the right-click menu |

`Ext2Srv.exe` and `Ext2Mgr.exe` also need the [Visual C++ Redistributable for x64](https://aka.ms/vs/17/release/vc_redist.x64.exe) of Microsoft. Install it first.

Run all commands below in a Command Prompt that was started as administrator, not in PowerShell.

## Installation

### 1. The driver

```bat
cd /d "%ProgramFiles%\Ext2Fsd"
start /wait rundll32 setupapi.dll,InstallHinfSection DefaultInstall 132 %ProgramFiles%\Ext2Fsd\Ext2Fsd.inf
net start Ext2Fsd
```

### 2. The drive letters

The service gives a letter to the ext2, ext3 and ext4 volumes when Windows starts and when a disk is connected.

```bat
"%ProgramFiles%\Ext2Fsd\Ext2Srv.exe" /installasservice
net start Ext2Srv
```

### 3. Format and check

For `format X: /fs:ext4 /q`, `chkdsk X:` and `chkdsk X: /f`:

```bat
copy /y uext.dll %SystemRoot%\System32\uext2.dll
copy /y uext.dll %SystemRoot%\System32\uext3.dll
copy /y uext.dll %SystemRoot%\System32\uext4.dll
copy /y e2fsck.exe %SystemRoot%\System32
copy /y resize2fs.exe %SystemRoot%\System32
if not exist %SystemRoot%\System32\uraw.dll copy uext.dll %SystemRoot%\System32\uraw.dll
```

`chkdsk` loads `uraw.dll` for the volumes that Windows does not know. If there is already one, it belongs to another program, such as VolFormat, and stays.

### 4. Automatic optimization

```bat
"%ProgramFiles%\Ext2Fsd\Ext2Defrag.exe" /install
```

This does two things:

- It creates the task `Ext2Fsd\Optimize` in the Task Scheduler. During the automatic maintenance of Windows, usually once a week, it defragments the ext3 and ext4 volumes of hard disks and trims those of SSDs. It uses the same frequency as the task that Windows has for NTFS, and does nothing if that one is disabled. Volumes without a journal, such as ext2, are skipped.
- It writes the values `Optimize...` and `Signatures` in `HKLM\Software\VolFormat\Checkers\ext2/ext3/ext4`, so that a `defrag` command of VolFormat can start this program. They do nothing without VolFormat.

To optimize a volume yourself, run `Ext2Defrag.exe X:`. To leave a volume out of the task, run `Ext2Defrag.exe X: /exclude`. Without any option, the program shows all the others.

### 5. The entries in the right-click menu (optional)

```bat
reg add "HKLM\Software\Classes\Drive\shell\Ext2Fsd.Check" /ve /d "Check and repair (ext2, ext3, ext4)..." /f
reg add "HKLM\Software\Classes\Drive\shell\Ext2Fsd.Check" /v Icon /d "%ProgramFiles%\Ext2Fsd\Ext2Mgr.exe" /f
reg add "HKLM\Software\Classes\Drive\shell\Ext2Fsd.Check\command" /ve /d "\"%ProgramFiles%\Ext2Fsd\Ext2Mgr.exe\" /check %1" /f
reg add "HKLM\Software\Classes\Drive\shell\Ext2Fsd.Resize" /ve /d "Change size (ext2, ext3, ext4)..." /f
reg add "HKLM\Software\Classes\Drive\shell\Ext2Fsd.Resize" /v Icon /d "%ProgramFiles%\Ext2Fsd\Ext2Mgr.exe" /f
reg add "HKLM\Software\Classes\Drive\shell\Ext2Fsd.Resize\command" /ve /d "\"%ProgramFiles%\Ext2Fsd\Ext2Mgr.exe\" /resize %1" /f
```

### 6. The Unlock and Lock entries (optional)

They open and close the encrypted folders of an ext4 volume, and the volumes encrypted with LUKS, with their passphrase. This registers `extkey.dll`, which has to stay in this directory:

```bat
regsvr32 "%ProgramFiles%\Ext2Fsd\extkey.dll"
```

The entries are in the right-click menu of the drives that have encrypted folders. For a LUKS volume, "Unlock with ExtFS" is in the menu of This PC, and in the menu of the drive if the volume has a letter. On Windows 11, choose "Show more options" first. The passphrase is not saved anywhere.

### 7. VolFormat (optional)

[VolFormat](https://github.com/Alfly-Alyx/VolFormat/releases) is a separate program that formats drives from the right-click menu. Install it, then add ext2, ext3 and ext4 to its list, and to the filesystems that its `uraw.dll` can check:

```bat
reg add "HKLM\Software\VolFormat\FileSystems\ext4" /v Library /d "%SystemRoot%\System32\uext4.dll" /f
reg add "HKLM\Software\VolFormat\FileSystems\ext4" /v BlockSizes /d "1024 2048 4096" /f
reg add "HKLM\Software\VolFormat\FileSystems\ext4" /v LabelMax /t REG_DWORD /d 16 /f
reg add "HKLM\Software\VolFormat\FileSystems\ext3" /v Library /d "%SystemRoot%\System32\uext3.dll" /f
reg add "HKLM\Software\VolFormat\FileSystems\ext3" /v BlockSizes /d "1024 2048 4096" /f
reg add "HKLM\Software\VolFormat\FileSystems\ext3" /v LabelMax /t REG_DWORD /d 16 /f
reg add "HKLM\Software\VolFormat\FileSystems\ext2" /v Library /d "%SystemRoot%\System32\uext2.dll" /f
reg add "HKLM\Software\VolFormat\FileSystems\ext2" /v BlockSizes /d "1024 2048 4096" /f
reg add "HKLM\Software\VolFormat\FileSystems\ext2" /v LabelMax /t REG_DWORD /d 16 /f
reg add "HKLM\Software\VolFormat\Checkers\ext2/ext3/ext4" /v Library /d "%SystemRoot%\System32\uext4.dll" /f
reg add "HKLM\Software\VolFormat\Checkers\ext2/ext3/ext4" /v Signatures /d "1080:53EF+1100:00000000 1080:53EF+1100:01000000" /f
```

## Update

Close Ext2Mgr. These commands stop the service and delete `uraw.dll` if it comes from this driver, so that step 3 installs the new one:

```bat
net stop Ext2Srv
fc /b %SystemRoot%\System32\uraw.dll %SystemRoot%\System32\uext4.dll >nul && del %SystemRoot%\System32\uraw.dll
```

If you did step 6, the Explorer may keep `extkey.dll` open. Rename the old one, and delete it after Windows was restarted:

```bat
ren "%ProgramFiles%\Ext2Fsd\extkey.dll" extkey.old
```

Then copy the new files over the old ones, repeat steps 1 to 4 and step 6 if you did it, and restart Windows. The old driver stays loaded until then.

## Removal

Close Ext2Mgr. `reg delete` and `regsvr32` show an error for the optional steps that you left out, this is normal.

```bat
"%ProgramFiles%\Ext2Fsd\Ext2Defrag.exe" /uninstall
net stop Ext2Srv
"%ProgramFiles%\Ext2Fsd\Ext2Srv.exe" /removeservice
start /wait rundll32 setupapi.dll,InstallHinfSection DefaultUninstall 132 %ProgramFiles%\Ext2Fsd\Ext2Fsd.inf
reg delete "HKLM\Software\Classes\Drive\shell\Ext2Fsd.Check" /f
reg delete "HKLM\Software\Classes\Drive\shell\Ext2Fsd.Resize" /f
regsvr32 /u "%ProgramFiles%\Ext2Fsd\extkey.dll"
reg delete "HKLM\Software\VolFormat\FileSystems\ext4" /f
reg delete "HKLM\Software\VolFormat\FileSystems\ext3" /f
reg delete "HKLM\Software\VolFormat\FileSystems\ext2" /f
reg delete "HKLM\Software\VolFormat\Checkers\ext2/ext3/ext4" /f
fc /b %SystemRoot%\System32\uraw.dll %SystemRoot%\System32\uext4.dll >nul && del %SystemRoot%\System32\uraw.dll
del %SystemRoot%\System32\uext2.dll %SystemRoot%\System32\uext3.dll %SystemRoot%\System32\uext4.dll %SystemRoot%\System32\e2fsck.exe %SystemRoot%\System32\resize2fs.exe
```

Then restart Windows and delete the directory `C:\Program Files\Ext2Fsd`. Windows only removes a loaded driver when it restarts, so do not install it again before that. VolFormat has its own entry in the list of installed apps.

If you turned on test signing mode only for this driver, turn it off with `bcdedit /set testsigning off`.
