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
; names of the components, and messages about VolFormat
LangString SECTION_DRIVER ${LANG_ENGLISH} "Driver"
LangString SECTION_VOLFORMAT ${LANG_ENGLISH} "VolFormat (format drives)"
LangString VOLFORMAT_DOWNLOAD ${LANG_ENGLISH} "Downloading VolFormat..."
LangString VOLFORMAT_FAILED ${LANG_ENGLISH} "VolFormat was not installed ($0)."
; right-click menu of the drives in the Explorer
LangString MENU_CHECK ${LANG_ENGLISH} "Check and repair (ext2, ext3, ext4)..."
