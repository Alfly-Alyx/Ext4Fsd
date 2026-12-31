; French texts of ext2fsd.nsi, saved as UTF-8.
LangString DRIVER_NAME ${LANG_FRENCH} "ExtFS for Windows"
LangString DIR_TEXT ${LANG_FRENCH} "Ceci est une version du projet ${PROJECTNAME} de Bo Brantén, destinée à tester les nouvelles fonctions d’ext4 : sommes de contrôle des métadonnées et numéros de blocs sur 64 bits. Vous pouvez choisir le dossier d’installation :"
LangString UNINSTALL_QUESTION ${LANG_FRENCH} "$(DRIVER_NAME) va être désinstallé. Continuer ?"
; names of shortcuts in the start menu
LangString LINK_UNINSTALL ${LANG_FRENCH} "Désinstaller ExtFS for Windows"
LangString LINK_NOTES ${LANG_FRENCH} "Notes de version"
; names of the components, and messages about VolFormat
LangString SECTION_DRIVER ${LANG_FRENCH} "Pilote"
LangString SECTION_VOLFORMAT ${LANG_FRENCH} "VolFormat (utilitaire de formatage)"
LangString VOLFORMAT_DESCRIPTION ${LANG_FRENCH} "VolFormat est un utilitaire de formatage. Un clic droit sur un lecteur dans l’Explorateur permet de le formater en ext2, ext3, ext4, NTFS, exFAT, FAT32 (même au-delà de 32 Go), FAT ou UDF.$\n$\nIl permet aussi au chkdsk de Windows de vérifier et réparer les volumes d’autres pilotes compatibles. Il est téléchargé depuis GitHub."
LangString VOLFORMAT_DOCUMENTATION ${LANG_FRENCH} "Documentation de VolFormat (GitHub)"
LangString VOLFORMAT_URL_DOCUMENTATION ${LANG_FRENCH} "https://github.com/Alfly-Alyx/VolFormat/blob/main/README.fr.md"
LangString OPTIONS_TEXT ${LANG_FRENCH} "Choisissez ce que vous voulez installer."
LangString DRIVER_DOCUMENTATION ${LANG_FRENCH} "Documentation du pilote (GitHub)"
LangString DRIVER_URL ${LANG_FRENCH} "https://github.com/Alfly-Alyx/extfs-windows#fran%C3%A7ais"
LangString VOLFORMAT_DOWNLOAD ${LANG_FRENCH} "Téléchargement de VolFormat..."
LangString VOLFORMAT_FAILED ${LANG_FRENCH} "VolFormat n’a pas été installé ($0)."
; right-click menu of the drives in the Explorer
LangString MENU_CHECK ${LANG_FRENCH} "Vérifier et réparer (ext2, ext3, ext4)..."
; shown on 32-bit and ARM64 versions of Windows
LangString ONLY_X64 ${LANG_FRENCH} "$(DRIVER_NAME) nécessite une version 64 bits de Windows pour processeur Intel ou AMD (x64). Rien n’a été installé."
; shown if Windows was not restarted since the driver was uninstalled
LangString RESTART_FIRST ${LANG_FRENCH} "$(DRIVER_NAME) a été désinstallé, mais Windows ne retire le pilote qu’au redémarrage. Redémarrez Windows, puis relancez ce programme. Rien n’a été installé.$\n$\nVoulez-vous redémarrer Windows maintenant ?"
