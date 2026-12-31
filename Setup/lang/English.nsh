; English texts of ext2fsd.nsi, saved as UTF-8.
; To add a language, translate a copy of this file (replace LANG_ENGLISH too) and
; add a LANGUAGE line to ext2fsd.nsi. The name of the file must be the name of one
; of the files in the directory "Contrib\Language files" of NSIS.
LangString DRIVER_NAME ${LANG_ENGLISH} "ExtFS for Windows"
LangString DIR_TEXT ${LANG_ENGLISH} "This is a release of the ${PROJECTNAME} project from Bo Brantén to test the new ext4 features metadata checksums and 64-bit block numbers. You may choose the install directory:"
LangString UNINSTALL_QUESTION ${LANG_ENGLISH} "This will uninstall $(DRIVER_NAME). Continue?"
; names of shortcuts in the start menu
LangString LINK_UNINSTALL ${LANG_ENGLISH} "Uninstall ExtFS for Windows"
LangString LINK_NOTES ${LANG_ENGLISH} "Release notes"
; names of the components, and messages about VolFormat
LangString SECTION_DRIVER ${LANG_ENGLISH} "Driver"
LangString SECTION_VOLFORMAT ${LANG_ENGLISH} "VolFormat (formatting utility)"
LangString VOLFORMAT_DESCRIPTION ${LANG_ENGLISH} "VolFormat is a formatting utility. Right-click a drive in the Explorer to format it as ext2, ext3, ext4, NTFS, exFAT, FAT32 (also above 32 GB), FAT or UDF.$\n$\nIt also lets chkdsk of Windows check and repair the volumes of other compatible drivers. It is downloaded from GitHub."
LangString VOLFORMAT_DOCUMENTATION ${LANG_ENGLISH} "VolFormat documentation (GitHub)"
LangString VOLFORMAT_URL_DOCUMENTATION ${LANG_ENGLISH} "https://github.com/Alfly-Alyx/VolFormat/blob/main/README.md"
LangString OPTIONS_TEXT ${LANG_ENGLISH} "Choose what you want to install."
LangString DRIVER_DOCUMENTATION ${LANG_ENGLISH} "Driver documentation (GitHub)"
LangString DRIVER_URL ${LANG_ENGLISH} "https://github.com/Alfly-Alyx/extfs-windows#english"
LangString VOLFORMAT_DOWNLOAD ${LANG_ENGLISH} "Downloading VolFormat..."
LangString VOLFORMAT_FAILED ${LANG_ENGLISH} "VolFormat was not installed ($0)."
; right-click menu of the drives in the Explorer
LangString MENU_CHECK ${LANG_ENGLISH} "Check and repair (ext2, ext3, ext4)..."
; shown on 32-bit and ARM64 versions of Windows
LangString ONLY_X64 ${LANG_ENGLISH} "$(DRIVER_NAME) needs a 64-bit version of Windows for Intel or AMD processors (x64). Nothing was installed."
; shown if Windows was not restarted since the driver was uninstalled
LangString RESTART_FIRST ${LANG_ENGLISH} "$(DRIVER_NAME) was uninstalled, but Windows only removes the driver when it is restarted. Restart Windows, then run this program again. Nothing was installed.$\n$\nDo you want to restart Windows now?"
