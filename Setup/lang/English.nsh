; English texts of ext2fsd.nsi, saved as UTF-8.
; To add a language, translate a copy of this file (replace LANG_ENGLISH too) and
; add a LANGUAGE line to ext2fsd.nsi. The name of the file must be the name of one
; of the files in the directory "Contrib\Language files" of NSIS.
LangString DRIVER_NAME ${LANG_ENGLISH} "Ext2,Ext3,Ext4 filesystem driver"
LangString DIR_TEXT ${LANG_ENGLISH} "This is a release of the ${PROJECTNAME} project from Bo Brantén to test the new ext4 features metadata checksums and 64-bit block numbers. You may choose the install directory:"
LangString UNINSTALL_QUESTION ${LANG_ENGLISH} "This will uninstall ${PROJECTNAME}. Continue?"
; names of shortcuts in the start menu
LangString LINK_UNINSTALL ${LANG_ENGLISH} "Uninstall Ext2Fsd"
LangString LINK_NOTES ${LANG_ENGLISH} "Release notes"
; shown if Windows was not restarted since the driver was uninstalled
LangString RESTART_FIRST ${LANG_ENGLISH} "${PROJECTNAME} was uninstalled, but Windows only removes the driver when it is restarted. Restart Windows, then run this program again. Nothing was installed.$\n$\nDo you want to restart Windows now?"
