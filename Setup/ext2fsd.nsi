; ext2fsd.nsi
;
; This is a NSIS script to create an install program for the Ext2Fsd project
; developed by Bo Brantén <bosse@accum.se> in 2020 to help beta testing.
;
; To build an installation program follow these steps:
; 1. Install NSIS (Nullsoft Scriptable Install System)
; 2. Compile Ext2Mgr, Ext2Srv, uext and Ext4Fsd, and build e2fsck.exe with
;    Ext2Fsck/build.sh.
; 3. Run the command "makensis ext2fsd.nsi"
; This will create an install program called "Ext2Fsd-setup.exe".
; (for compatibility reasons the install program, install direcory and
;  file names are still called Ext2Fsd even if the driver supports the
;  ext2, ext3 and ext4 filesystems)
;
Unicode true
Name "$(DRIVER_NAME)"
!define PROJECTNAME "Ext2Fsd"
!define DRIVERNAME "Ext2Fsd"
Icon "extfs.ico"
UninstallIcon "extfs.ico"
Caption "$(DRIVER_NAME) 0.71"
DirText "$(DIR_TEXT)"
InstallDir "$PROGRAMFILES\${PROJECTNAME}"
OutFile "${PROJECTNAME}-setup.exe"

; only for 64-bit Windows (x64), the 32-bit programs are not included. To include
; them, compile them too and run "makensis /DWITH_X86 ext2fsd.nsi".
!ifndef WITH_X86
!define X64_ONLY
!endif
!include "LogicLib.nsh"
!include "nsDialogs.nsh"
!include "Sections.nsh"
!include "x64.nsh"

; the install and uninstall programs use the display language of Windows, or the
; default language if it is missing here. The texts are in the directory lang.
!macro LANGUAGE NAME
LoadLanguageFile "${NSISDIR}\Contrib\Language files\${NAME}.nlf"
!include /CHARSET=UTF8 "lang\${NAME}.nsh"
!macroend
!insertmacro LANGUAGE "English" ; the default language, must be first
!insertmacro LANGUAGE "French"

; the paths to the binaries when compiled with Visual Studio to support Windows 10.
; (the driver files are automatically signed or testsigned by Visual Studio)
!define MGRPATH_X86 "..\Ext2Mgr\Release\x86"
!define MGRPATH_X64 "..\Ext2Mgr\Release\x64"
!define SRVPATH_X86 "..\Ext2Srv\Release\x86"
!define SRVPATH_X64 "..\Ext2Srv\Release\x64"
; VolFormat is downloaded when the installation program runs, if it is missing or
; older than this version. Don't use a version before 1.1 here, its installation
; program replaces a newer one.
; Update both lines for a new version, the hash is in VolFormat-setup.exe.sha256.
!include "WordFunc.nsh"
!define VOLFORMAT_VERSION "1.1"
!define VOLFORMAT_URL "https://github.com/Alfly-Alyx/VolFormat/releases/download/v${VOLFORMAT_VERSION}/VolFormat-setup.exe"
!define VOLFORMAT_SHA256 "cd63ab86bc045abc18fac3c3b4c89a22dec5d07de55866503b1b6a923e92e166"
!define FMTPATH_X86 "..\Ext2Fmt\Release\x86"
!define FMTPATH_X64 "..\Ext2Fmt\Release\x64"
!define FCKPATH_X86 "..\Ext2Fsck\Release\x86"
!define FCKPATH_X64 "..\Ext2Fsck\Release\x64"
!define SYSPATH_X86 "..\drivers\Release\x86"
!define SYSPATH_X64 "..\drivers\Release\x64"
!define MSVPATH_X86 "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Redist\MSVC\14.42.34433\x86\Microsoft.VC143.CRT"
!define MSVPATH_X64 "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Redist\MSVC\14.42.34433\x64\Microsoft.VC143.CRT"
!define MFCPATH_X86 "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Redist\MSVC\14.42.34433\x86\Microsoft.VC143.MFC"
!define MFCPATH_X64 "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Redist\MSVC\14.42.34433\x64\Microsoft.VC143.MFC"
!define VCDLL_X86 "vcruntime140"
!define VCDLL_X64A "vcruntime140"
!define VCDLL_X64B "vcruntime140_1"
!define MFCDLL "mfc140"

; the paths to the binaries when compiled with an older WDK to support Windows XP - Windows 8.1.
; (remember to sign or testsign the driver files before packing the installation program)
;!define MGRPATH_X86 "..\..\Ext2Fsd-0.69\Setup"
;!define MGRPATH_X64 "..\..\Ext2Fsd-0.69\Setup"
;!define SRVPATH_X86 "..\..\Ext2Fsd-0.69\Setup"
;!define SRVPATH_X64 "..\..\Ext2Fsd-0.69\Setup"
;!define SYSPATH_X86 "..\Ext4Fsd\winxp\fre\i386"
;!define SYSPATH_X64 "..\Ext4Fsd\winnet\fre\amd64"
;!define MSVPATH_X86 "c:\windows\syswow64"
;!define MSVPATH_X64 "c:\windows\syswow64" ; "c:\windows\sysnative"
;!define MFCPATH_X86 "c:\windows\syswow64"
;!define MFCPATH_X64 "c:\windows\syswow64" ; "c:\windows\sysnative"
;!define VCDLL_X86 "msvcrt"
;!define VCDLL_X64 "msvcrt"
;!define MFCDLL "mfc42"
; note that when building the installation program on a 64-bit system
; the 32-bit system dll's will be in the "\windows\syswow64" directory while
; the 64-bit system dll's will be in the "\windows\system32" directory and
; since the installation script compiler itself is a 32-process the
; "\windows\system32" directory is reached through the alias "\windows\sysnative"
; (in this case the app's and dll's is always 32-bit so we get
;  the dll's from the "\windows\syswow64" directory)

RequestExecutionLevel admin

; chkdsk.exe loads uraw.dll for all volumes that Windows doesn't know, so other
; programs can install a file with this name too. It is only ours if it is
; identical to the uext4.dll that was installed together with it.
; input: $0 = the system directory, output: $1 = 1 if uraw.dll is ours, else 0
!macro IS_URAW_OURS un
Function ${un}IsUrawOurs
    StrCpy $1 0
    ClearErrors
    FileOpen $2 "$0\uraw.dll" r
    IfErrors done
    FileOpen $3 "$0\uext4.dll" r
    IfErrors close
    next:
        ; both are empty at the end of the files
        FileReadByte $2 $4
        FileReadByte $3 $5
        StrCmp $4 $5 0 differ
        StrCmp $4 "" 0 next
    StrCpy $1 1
    differ:
    FileClose $3
    close:
    FileClose $2
    done:
FunctionEnd
!macroend
!insertmacro IS_URAW_OURS ""
!insertmacro IS_URAW_OURS "un."
; let the user choose if VolFormat should be installed, and explain what it does.
; The page for components of NSIS has no place for texts and links.
Page custom ShowOptions LeaveOptions
Page instfiles
UninstPage instfiles

; VolFormat has a uraw.dll that several drivers can share. It uses this key to
; find the library for ext2, ext3 and ext4, without it the key does nothing. See
; https://github.com/Alfly-Alyx/VolFormat/blob/main/docs/adding-a-filesystem.md
; The signatures are the magic number and the revision, which is 0 or 1.
!define CHECKERS "Software\VolFormat\Checkers"

Function RegisterChkdsk
    WriteRegStr HKLM "${CHECKERS}\ext2/ext3/ext4" "Signatures" \
                "1080:53EF+1100:00000000 1080:53EF+1100:01000000"
    WriteRegStr HKLM "${CHECKERS}\ext2/ext3/ext4" "Library" \
                "$WINDIR\System32\uext4.dll"
FunctionEnd

; deletes the key $0 if it has no values and no subkeys. "DeleteRegKey /ifempty"
; only looks at the subkeys.
Function un.DeleteEmptyKey
    EnumRegKey $1 HKLM $0 0
    StrCmp $1 "" 0 done
    ClearErrors
    EnumRegValue $1 HKLM $0 0
    IfErrors 0 done
    DeleteRegKey HKLM $0
    done:
    ClearErrors
FunctionEnd

Function un.RegisterChkdsk
    DeleteRegValue HKLM "${CHECKERS}\ext2/ext3/ext4" "Library"
    ; a program that optimizes the volumes can be registered in the same key, it
    ; needs the signatures too.
    ReadRegStr $1 HKLM "${CHECKERS}\ext2/ext3/ext4" "OptimizeProgram"
    StrCmp $1 "" 0 +2
    DeleteRegValue HKLM "${CHECKERS}\ext2/ext3/ext4" "Signatures"

    ; other programs can have their own keys and values there.
    StrCpy $0 "${CHECKERS}\ext2/ext3/ext4"
    Call un.DeleteEmptyKey
    StrCpy $0 "${CHECKERS}"
    Call un.DeleteEmptyKey
    StrCpy $0 "Software\VolFormat"
    Call un.DeleteEmptyKey
FunctionEnd

; Windows can't stop the driver. If it is uninstalled while it is loaded, the
; service and the file are only marked, and deleted when Windows starts the next
; time. A new installation before that would be deleted together with them.
; output: $0 = 1 if Windows must be restarted first, else 0
Function IsRestartNeeded
    ReadRegDWORD $0 HKLM "SYSTEM\CurrentControlSet\Services\${DRIVERNAME}" "DeleteFlag"
    StrCmp $0 1 done
    ReadRegDWORD $0 HKLM "SYSTEM\CurrentControlSet\Services\Ext2Srv" "DeleteFlag"
    StrCmp $0 1 done
    StrCpy $0 0
    done:
    ClearErrors
FunctionEnd

Function .onInit
    SetShellVarContext all

    Call IsRestartNeeded
    StrCmp $0 1 0 restarted
        ; ERROR_FAIL_NOACTION_REBOOT
        SetErrorLevel 350
        MessageBox MB_YESNO|MB_ICONEXCLAMATION|MB_DEFBUTTON2 "$(RESTART_FIRST)" /SD IDNO IDNO +2
        Reboot
        Quit
    restarted:

!ifdef X64_ONLY
    ${IfNot} ${IsNativeAMD64}
        MessageBox MB_OK|MB_ICONSTOP "$(ONLY_X64)" /SD IDOK
        Abort
    ${EndIf}
!endif
    IfFileExists $WINDIR\SysWOW64\*.* 0 else
        ; 64-bit
        StrCpy $INSTDIR "$PROGRAMFILES64\${PROJECTNAME}"
        Goto endif
    else:
        ; 32-bit
        StrCpy $INSTDIR "$PROGRAMFILES\${PROJECTNAME}"
    endif:
FunctionEnd

Var OldService

Section "$(SECTION_DRIVER)"
SectionIn RO
SetShellVarContext all
ReadRegStr $0 HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\${PROJECTNAME}" \
                   "UninstallString"
StrCmp $0 "" install
    ; uninstall an old version if any.
install:

; stop Ext2Srv if this is an update, a program that is running can't be replaced.
ReadRegStr $OldService HKLM "SYSTEM\CurrentControlSet\Services\Ext2Srv" "ImagePath"
StrCmp $OldService "" stopped
    ExecWait '"net.exe" stop Ext2Srv'
    StrCpy $0 0
    wait:
        ; the program can end a little later than the service.
        IfFileExists "$INSTDIR\Ext2Srv.exe" 0 stopped
        ClearErrors
        FileOpen $1 "$INSTDIR\Ext2Srv.exe" a
        IfErrors 0 closed
        Sleep 500
        IntOp $0 $0 + 1
        IntCmp $0 20 stopped wait stopped
    closed:
    FileClose $1
stopped:
ClearErrors

SetOutPath $INSTDIR

; select the files.
IfFileExists $WINDIR\SysWOW64\*.* 0 else
    ; 64-bit.
    File "${MSVPATH_X64}\${VCDLL_X64A}.dll"
    File "${MSVPATH_X64}\${VCDLL_X64B}.dll"
    File "${MFCPATH_X64}\${MFCDLL}.dll"
    File "${MGRPATH_X64}\Ext2Mgr.exe"
    File "${SRVPATH_X64}\Ext2Srv.exe"
;    File "${SYSPATH_X64}\${DRIVERNAME}.pdb"
    File "${SYSPATH_X64}\${DRIVERNAME}.sys"
    ; the library for format.com and chkdsk.exe, "format X: /fs:ext4" and
    ; "chkdsk X:" load these. chkdsk uses uraw.dll and needs e2fsck.exe.
    ; a uraw.dll from another program is kept, this must be checked before
    ; uext4.dll is replaced.
    StrCpy $0 "$WINDIR\sysnative"
    Call IsUrawOurs
    SetOutPath "$WINDIR\sysnative"
    File /oname=uext2.dll "${FMTPATH_X64}\uext.dll"
    File /oname=uext3.dll "${FMTPATH_X64}\uext.dll"
    File /oname=uext4.dll "${FMTPATH_X64}\uext.dll"
    StrCmp $1 1 +2
    IfFileExists "$WINDIR\sysnative\uraw.dll" +2
    File /oname=uraw.dll "${FMTPATH_X64}\uext.dll"
    File "${FCKPATH_X64}\e2fsck.exe"
    SetOutPath $INSTDIR
    SetRegView 64
    Call RegisterChkdsk
    SetRegView 32
    Goto endif
else:
!ifndef X64_ONLY
    ; 32-bit.
    File "${MSVPATH_X86}\${VCDLL_X86}.dll"
    File "${MFCPATH_X86}\${MFCDLL}.dll"
    File "${MGRPATH_X86}\Ext2Mgr.exe"
    File "${SRVPATH_X86}\Ext2Srv.exe"
;    File "${SYSPATH_X86}\${DRIVERNAME}.pdb"
    File "${SYSPATH_X86}\${DRIVERNAME}.sys"
    ; the library for format.com and chkdsk.exe, "format X: /fs:ext4" and
    ; "chkdsk X:" load these. chkdsk uses uraw.dll and needs e2fsck.exe.
    ; a uraw.dll from another program is kept, this must be checked before
    ; uext4.dll is replaced.
    StrCpy $0 "$SYSDIR"
    Call IsUrawOurs
    SetOutPath "$SYSDIR"
    File /oname=uext2.dll "${FMTPATH_X86}\uext.dll"
    File /oname=uext3.dll "${FMTPATH_X86}\uext.dll"
    File /oname=uext4.dll "${FMTPATH_X86}\uext.dll"
    StrCmp $1 1 +2
    IfFileExists "$SYSDIR\uraw.dll" +2
    File /oname=uraw.dll "${FMTPATH_X86}\uext.dll"
    File "${FCKPATH_X86}\e2fsck.exe"
    SetOutPath $INSTDIR
    Call RegisterChkdsk
!endif
endif:

File "..\ext4fsd\${DRIVERNAME}.inf"

SetOutPath $INSTDIR\Documents
File "..\ext4fsd\COPYRIGHT.txt"
File "..\ext4fsd\FAQ.txt"
File "..\ext4fsd\notes.txt"
File "..\ext4fsd\readme.txt"

; the licenses of e2fsck.exe and where to get its source code. The archive made by
; Ext2Fsck\source.sh must be offered in the same place as this install program.
File /oname=e2fsck-licenses.txt "..\Ext2Fsck\licenses.txt"

; install the driver.
IfFileExists $WINDIR\SysWOW64\*.* 0 else32
    ; 64-bit
    ; the install program is a 32-bit process so the 64-bit version of rundll32 is found in the sysnative directory.
    ExecWait '"$WINDIR\sysnative\rundll32.exe" setupapi.dll,InstallHinfSection DefaultInstall 132 $INSTDIR\${DRIVERNAME}.inf'
    Goto endif32
else32:
    ; 32-bit
    ExecWait '"rundll32.exe" setupapi.dll,InstallHinfSection DefaultInstall 132 $INSTDIR\${DRIVERNAME}.inf'
endif32:

; add an entry to the right-click menu of the drives in the Explorer.
WriteRegStr HKLM "Software\Classes\Drive\shell\Ext2Fsd.Check" "" "$(MENU_CHECK)"
WriteRegStr HKLM "Software\Classes\Drive\shell\Ext2Fsd.Check" "Icon" "$INSTDIR\Ext2Mgr.exe"
WriteRegStr HKLM "Software\Classes\Drive\shell\Ext2Fsd.Check\command" "" '"$INSTDIR\Ext2Mgr.exe" /check %1'

; create the uninstaller.
WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\${PROJECTNAME}" \
            "DisplayName" "$(DRIVER_NAME)"
WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\${PROJECTNAME}" \
            "UninstallString" '"$INSTDIR\Uninstall.exe"'
WriteUninstaller "Uninstall.exe"

; create the start menu items. An old version could have used another language.
Delete "$SMPROGRAMS\${PROJECTNAME}\Documents\*.lnk"
Delete "$SMPROGRAMS\${PROJECTNAME}\*.lnk"
createDirectory "$SMPROGRAMS\${PROJECTNAME}"
createShortCut "$SMPROGRAMS\${PROJECTNAME}\Ext2 Volume Manager.lnk" "$INSTDIR\Ext2Mgr.exe" "" "$INSTDIR\Ext2Mgr.exe" "" SW_SHOWNORMAL "" "Ext2 Volume Manager"
createShortCut "$SMPROGRAMS\${PROJECTNAME}\$(LINK_UNINSTALL).lnk" "$INSTDIR\Uninstall.exe" "" "$INSTDIR\Uninstall.exe" "" SW_SHOWNORMAL "" "$(LINK_UNINSTALL)"
createDirectory "$SMPROGRAMS\${PROJECTNAME}\Documents"
createShortCut "$SMPROGRAMS\${PROJECTNAME}\Documents\COPYRIGHT.lnk" "$INSTDIR\Documents\COPYRIGHT.txt" "" "" "" SW_SHOWNORMAL "" "COPYRIGHT"
createShortCut "$SMPROGRAMS\${PROJECTNAME}\Documents\FAQ.lnk" "$INSTDIR\Documents\FAQ.txt" "" "" "" SW_SHOWNORMAL "" "FAQ"
createShortCut "$SMPROGRAMS\${PROJECTNAME}\Documents\$(LINK_NOTES).lnk" "$INSTDIR\Documents\notes.txt" "" "" "" SW_SHOWNORMAL "" "$(LINK_NOTES)"
createShortCut "$SMPROGRAMS\${PROJECTNAME}\Documents\README.lnk" "$INSTDIR\Documents\readme.txt" "" "" "" SW_SHOWNORMAL "" "README"

; install Ext2Srv, start the driver and then the service that assigns drive letters.
ExecWait '"$INSTDIR\Ext2Srv.exe" /installasservice'
ExecWait '"net.exe" start ${DRIVERNAME}'
ExecWait '"net.exe" start Ext2Srv'
SectionEnd

; a separate program that formats drives with any installed filesystem. The
; driver works without it, so a failed download is not an error.
Section "$(SECTION_VOLFORMAT)" SEC_VOLFORMAT
IfFileExists $WINDIR\SysWOW64\*.* 0 view32
    SetRegView 64
view32:
ReadRegStr $0 HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\VolFormat" \
                   "DisplayVersion"
SetRegView 32
StrCpy $1 $0 ; the installed version, empty if there is none
StrCmp $1 "" download
${VersionCompare} $1 "${VOLFORMAT_VERSION}" $0
StrCmp $0 2 0 register ; 2: older

download:
DetailPrint "$(VOLFORMAT_DOWNLOAD)"
SetOutPath $INSTDIR
File "volformat.ps1"
nsExec::ExecToLog '"$SYSDIR\WindowsPowerShell\v1.0\powershell.exe" -NoProfile \
    -NonInteractive -ExecutionPolicy Bypass -File "$INSTDIR\volformat.ps1" \
    -Url "${VOLFORMAT_URL}" -Sha256 "${VOLFORMAT_SHA256}" \
    -Path "$INSTDIR\VolFormat-setup.exe"'
Pop $0
Delete "$INSTDIR\volformat.ps1"
Delete "$INSTDIR\VolFormat-setup.exe"
StrCmp $0 "0" register
    DetailPrint "$(VOLFORMAT_FAILED)"
    ; an older version can use our filesystems too.
    StrCmp $1 "" done

register:
; add the filesystems to the list of VolFormat, see Ext2Fmt\volfmt.h.
WriteRegStr HKLM "Software\VolFormat\FileSystems\ext4" "Library" "$WINDIR\System32\uext4.dll"
WriteRegStr HKLM "Software\VolFormat\FileSystems\ext4" "BlockSizes" "1024 2048 4096"
WriteRegDWORD HKLM "Software\VolFormat\FileSystems\ext4" "LabelMax" 16
WriteRegStr HKLM "Software\VolFormat\FileSystems\ext3" "Library" "$WINDIR\System32\uext3.dll"
WriteRegStr HKLM "Software\VolFormat\FileSystems\ext3" "BlockSizes" "1024 2048 4096"
WriteRegDWORD HKLM "Software\VolFormat\FileSystems\ext3" "LabelMax" 16
WriteRegStr HKLM "Software\VolFormat\FileSystems\ext2" "Library" "$WINDIR\System32\uext2.dll"
WriteRegStr HKLM "Software\VolFormat\FileSystems\ext2" "BlockSizes" "1024 2048 4096"
WriteRegDWORD HKLM "Software\VolFormat\FileSystems\ext2" "LabelMax" 16
done:
SectionEnd

Var VolFormatBox
Var IconHandle

; the page is not shown with /S, then everything is installed.
Function ShowOptions
    nsDialogs::Create 1018
    Pop $0
    StrCmp $0 "error" 0 +2
    Abort

    ${NSD_CreateIcon} 0 0 20u 20u ""
    Pop $0
    ${NSD_SetIconFromInstaller} $0 $IconHandle
    ${NSD_CreateLabel} 25u 4u 240u 16u "$(OPTIONS_TEXT)"
    Pop $0
    CreateFont $1 "$(^Font)" "$(^FontSize)" 400 /UNDERLINE

    ; the driver is always installed.
    ${NSD_CreateCheckbox} 0 22u 100% 11u "$(SECTION_DRIVER)"
    Pop $0
    ${NSD_Check} $0
    EnableWindow $0 0
    ${NSD_CreateLink} 12u 34u 250u 10u "$(DRIVER_DOCUMENTATION)"
    Pop $0
    SendMessage $0 ${WM_SETFONT} $1 0
    SetCtlColors $0 0x0066CC transparent
    ${NSD_OnClick} $0 OpenDriverDocumentation

    ${NSD_CreateCheckbox} 0 48u 100% 11u "$(SECTION_VOLFORMAT)"
    Pop $VolFormatBox
    ${If} ${SectionIsSelected} ${SEC_VOLFORMAT}
        ${NSD_Check} $VolFormatBox
    ${EndIf}
    ${NSD_CreateLabel} 12u 60u 252u 49u "$(VOLFORMAT_DESCRIPTION)"
    Pop $0
    ${NSD_CreateLink} 12u 110u 250u 10u "$(VOLFORMAT_DOCUMENTATION)"
    Pop $0
    SendMessage $0 ${WM_SETFONT} $1 0
    SetCtlColors $0 0x0066CC transparent
    ${NSD_OnClick} $0 OpenVolFormatDocumentation

    GetDlgItem $0 $HWNDPARENT 1
    SendMessage $0 ${WM_SETTEXT} 0 "STR:$(^InstallBtn)"
    nsDialogs::Show
    ${NSD_FreeIcon} $IconHandle
FunctionEnd

Function LeaveOptions
    ${NSD_GetState} $VolFormatBox $0
    ${If} $0 == ${BST_CHECKED}
        !insertmacro SelectSection ${SEC_VOLFORMAT}
    ${Else}
        !insertmacro UnselectSection ${SEC_VOLFORMAT}
    ${EndIf}
FunctionEnd

Function OpenDriverDocumentation
    Pop $0
    ExecShell "open" "$(DRIVER_URL)"
FunctionEnd

Function OpenVolFormatDocumentation
    Pop $0
    ExecShell "open" "$(VOLFORMAT_URL_DOCUMENTATION)"
FunctionEnd

Function un.onInit
    SetShellVarContext all

    MessageBox MB_YESNO "$(UNINSTALL_QUESTION)" IDYES continue
        Abort
    continue:

    ; $INSTDIR is the directory of the uninstaller, also if the user chose another one.
FunctionEnd

Section "Uninstall"
SetShellVarContext all

; stop and uninstall Ext2Srv.
ExecWait '"net.exe" stop ext2srv'
ExecWait '"$INSTDIR\Ext2Srv.exe" /removeservice'

Delete "$INSTDIR\Documents\e2fsck-licenses.txt"

; uninstall the driver.
IfFileExists $WINDIR\SysWOW64\*.* 0 else
    ; 64-bit
    ExecWait '"$WINDIR\sysnative\rundll32.exe" setupapi.dll,InstallHinfSection DefaultUninstall 132 $INSTDIR\${DRIVERNAME}.inf'
    Delete "$INSTDIR\${VCDLL_X64A}.dll"
    Delete "$INSTDIR\${VCDLL_X64B}.dll"
    StrCpy $0 "$WINDIR\sysnative"
    Call un.IsUrawOurs
    StrCmp $1 1 0 +2
    Delete "$WINDIR\sysnative\uraw.dll"
    Delete "$WINDIR\sysnative\uext2.dll"
    Delete "$WINDIR\sysnative\uext3.dll"
    Delete "$WINDIR\sysnative\uext4.dll"
    Delete "$WINDIR\sysnative\e2fsck.exe"
    SetRegView 64
    Call un.RegisterChkdsk
    SetRegView 32
    Goto endif
else:
    ; 32-bit
    ExecWait '"rundll32.exe" setupapi.dll,InstallHinfSection DefaultUninstall 132 $INSTDIR\${DRIVERNAME}.inf'
    Delete "$INSTDIR\${VCDLL_X86}.dll"
    StrCpy $0 "$SYSDIR"
    Call un.IsUrawOurs
    StrCmp $1 1 0 +2
    Delete "$SYSDIR\uraw.dll"
    Delete "$SYSDIR\uext2.dll"
    Delete "$SYSDIR\uext3.dll"
    Delete "$SYSDIR\uext4.dll"
    Delete "$SYSDIR\e2fsck.exe"
    Call un.RegisterChkdsk
endif:

; delete the start menu items, their names depend on the language of the installation.
Delete "$SMPROGRAMS\${PROJECTNAME}\Documents\*.lnk"
Delete "$SMPROGRAMS\${PROJECTNAME}\*.lnk"
RMDir "$SMPROGRAMS\${PROJECTNAME}\Documents"
RMDir "$SMPROGRAMS\${PROJECTNAME}"

; delete the installed files.
Delete "$INSTDIR\Documents\COPYRIGHT.txt"
Delete "$INSTDIR\Documents\FAQ.txt"
Delete "$INSTDIR\Documents\notes.txt"
Delete "$INSTDIR\Documents\readme.txt"

Delete "$INSTDIR\${DRIVERNAME}.inf"
;Delete $INSTDIR\${DRIVERNAME}.pdb
Delete "$INSTDIR\${DRIVERNAME}.sys"
Delete "$INSTDIR\${MFCDLL}.dll"
Delete "$INSTDIR\Ext2Mgr.exe"
Delete "$INSTDIR\Ext2Srv.exe"
Delete "$INSTDIR\Uninstall.exe"

; the directories are kept if they contain anything else.
RMDir "$INSTDIR\Documents"
RMDir "$INSTDIR"

; delete the entry in the right-click menu.
DeleteRegKey HKLM "Software\Classes\Drive\shell\Ext2Fsd.Check"
; delete our filesystems from VolFormat, others could have added theirs.
DeleteRegKey HKLM "Software\VolFormat\FileSystems\ext2"
DeleteRegKey HKLM "Software\VolFormat\FileSystems\ext3"
DeleteRegKey HKLM "Software\VolFormat\FileSystems\ext4"
DeleteRegKey /ifempty HKLM "Software\VolFormat\FileSystems"
DeleteRegKey /ifempty HKLM "Software\VolFormat"

; delete the reg key for the uninstaller.
DeleteRegKey HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\${PROJECTNAME}"
SectionEnd
