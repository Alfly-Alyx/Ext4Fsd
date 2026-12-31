# extfs-windows

**[English](#english)** | **[Français](#français)**

## English

extfs-windows is a file system driver that lets Windows read and write ext2, ext3 and ext4 disks, the usual formats of Linux.

It is a fork of [Ext4Fsd](https://github.com/bobranten/Ext4Fsd) by Bo Brantén, which continues the Ext2Fsd project by Matt Wu. The fixes made here are proposed to the original project as pull requests.

### Current state

> **This fork has no release yet.** The work below is in development and spread over several branches. The `master` branch is kept identical to the one of the original project, and the `extfs-windows` branch adds this page and the `LICENSE` file, and leaves out the installation program.

- The tests so far were mostly done in virtual machines with Windows Server 2022. Tests on Windows 10 and 11 are in progress.
- The version in preparation is only for 64-bit Windows on Intel or AMD processors (x64), not for 32-bit Windows or ARM64.
- There is no installation program. The version in preparation is [installed by hand](../../blob/test/all-prs/INSTALL.md).
- Nothing has been tested on physical disks.
- Keep a backup of your data before you try a driver built from this repository.

### Download

The last signed driver is version 0.71, published by Bo Brantén for Windows 10 and 11: [Ext2Fsd-0.71-setup.exe](https://www.accum.se/~bosse/ext2fsd/0.71/Ext2Fsd-0.71-setup.exe). **It does not contain the changes listed below.**

Other files of version 0.71: [signed files for manual installation, including ARM and ARM64](https://www.accum.se/~bosse/ext2fsd/0.71/signed/), and an [unsigned version for Windows XP, Vista, 7 and 8](https://www.accum.se/~bosse/ext2fsd/0.71/Ext2Fsd-0.71-setup-xp.exe).

### What this fork changes

State on 27 December 2026. "Proposed" means that a pull request is open in the original project and not merged.

| Change | State |
|---|---|
| Blue screen `CACHE_MANAGER` (0x34) when mounting a damaged volume | Proposed: [#114](https://github.com/bobranten/Ext4Fsd/pull/114) |
| Drive letters assigned automatically, as for NTFS disks | Proposed: [#115](https://github.com/bobranten/Ext4Fsd/pull/115) |
| Formatting in ext2, ext3 and ext4 with `format X: /fs:ext4 /q` | Proposed: [#116](https://github.com/bobranten/Ext4Fsd/pull/116) |
| Formatting window, with [VolFormat](https://github.com/Alfly-Alyx/VolFormat) | Proposed: [#117](https://github.com/bobranten/Ext4Fsd/pull/117) |
| Fixes for ext2, ext3 and ext4: indexed directories, letter case, sparse files, very large files and volumes | Proposed: [#118](https://github.com/bobranten/Ext4Fsd/pull/118) |
| Less data loss when a disk is unplugged without being ejected | Proposed: [#119](https://github.com/bobranten/Ext4Fsd/pull/119) |
| Check and repair with `chkdsk` and e2fsck | Proposed: [#120](https://github.com/bobranten/Ext4Fsd/pull/120) |
| Symbolic links | In a branch: [fix/symbolic-links](../../tree/fix/symbolic-links) |
| Junctions and hard links | In a branch: [fix/hard-links](../../tree/fix/hard-links) |
| Copying to NTFS, emojis in names, empty directories | In a branch: [fix/copy-emoji-empty-dirs](../../tree/fix/copy-emoji-empty-dirs) |
| Ext2Mgr: letter of the DVD drive, names of the disks | In a branch: [feature/ext2mgr-disk-names](../../tree/feature/ext2mgr-disk-names) |
| Other blue screens (0x22 and memory corruption) | In a branch: [fix/bluescreens-97-107](../../tree/fix/bluescreens-97-107) |
| Journaling of the metadata on ext3 and ext4 | Being tested: [feature/journaling](../../tree/feature/journaling) |
| TRIM for SSDs | Being tested: [feature/trim](../../tree/feature/trim) |
| Defragmentation and automatic optimization | Being tested: [feature/defrag](../../tree/feature/defrag) |

### Supported ext4 features

This list describes the code of the `master` branch.

- **Read and write:** `extent`, `64bit`, `metadata_csum`, `metadata_csum_seed`, `dir_index`, `filetype`, `large_file`, `huge_file`, `sparse_super`, `uninit_bg`, `flex_bg`, `meta_bg`, `dir_nlink`, `extra_isize`, `casefold`, inodes larger than 128 bytes, symbolic and hard links. Some of these have known bugs, see the table above.
- **Journal:** an internal journal is replayed when the volume is mounted. The driver does not write to it.
- **Mounted read-only:** `bigalloc`, `quota`, `project`, `verity`, `orphan_present`.
- **Not mounted:** `ea_inode`, `mmp`, `inline_data`, `encrypt`, `large_dir`.

### Building

The solution `Ext4Fsd.sln` opens in Visual Studio 2022 and needs the Windows Driver Kit (WDK). It contains the driver (`Ext4Fsd`), the manager (`Ext2Mgr`) and the service (`Ext2Srv`).

A driver that you build yourself is not signed by Microsoft. 64-bit Windows only loads it in test signing mode, which is best kept to a virtual machine.

### Contributing

This project is open source and based on the one by Bo Brantén. You may reuse, modify and share it. If possible, propose your changes [in the original repository](https://github.com/bobranten/Ext4Fsd), or here if they only concern this version.

### Authors and license

The original author is **Matt Wu**, with the [Ext2Fsd](http://www.ext2fsd.com) project ([GitHub](https://github.com/matt-wu)): most of the files of the driver itself have this name at the top. **Bo Brantén** made the Ext4Fsd version from it, with metadata checksums and 64-bit jbd2 ([GitHub](https://github.com/bobranten)). extfs-windows starts from Ext4Fsd. Bo dedicated this work to their mother, Berit Ingegerd Branten.

Other people contributed to it:

- **Kaho Ng:** ext4 code, including writing to extents, extended attributes and symbolic links, [GitHub](https://github.com/ngkaho1234)
- **Vincent Franchomme:** fixes and cleanup of the driver
- **Olof Lagerkvist (LTRData):** compatibility with recent build tools, signing scripts and important help to Ext4Fsd, [GitHub](https://github.com/LTRData)
- **HorusGod:** fixes for hangs when a removable disk is unplugged
- **Dmitry Bolshakov:** a fix in the file structures of the driver
- **Grzegorz Kostka:** extended attributes code, with Kaho Ng
- **Stefan Kanthak:** the `Ext2Fsd.inf` installation file

Part of the code also comes from Linux, with copyrights of Red Hat and Cluster File Systems, among others. The files keep the names and copyrights of their authors.

Some branches also contain commits from pull requests [#101](https://github.com/bobranten/Ext4Fsd/pull/101) and [#110](https://github.com/bobranten/Ext4Fsd/pull/110) of the original project, with their authors kept.

Changes made in this version: Copyright (c) 2026 ExtFS for Windows contributors. The original authors keep the copyright on their work.

This is free software under the [GNU General Public License, version 2](LICENSE).

---

## Français

extfs-windows est un pilote de systèmes de fichiers qui permet à Windows de lire et d'écrire sur des disques ext2, ext3 et ext4, les formats habituels de Linux.

C'est un fork d'[Ext4Fsd](https://github.com/bobranten/Ext4Fsd), de Bo Brantén, qui prolonge le projet Ext2Fsd de Matt Wu. Les correctifs faits ici sont proposés au projet d'origine sous forme de pull requests.

### État actuel

> **Ce fork n'a pas encore de version publiée.** Le travail décrit plus bas est en développement et réparti sur plusieurs branches. La branche `master` reste identique à celle du projet d'origine, et la branche `extfs-windows` y ajoute cette page et le fichier `LICENSE`, sans le programme d'installation.

- Les essais ont surtout été faits dans des machines virtuelles sous Windows Server 2022. Ceux sous Windows 10 et 11 sont en cours.
- La version en préparation est réservée à Windows 64 bits sur processeur Intel ou AMD (x64), pas à Windows 32 bits ni à ARM64.
- Il n'y a pas de programme d'installation. La version en préparation s'[installe à la main](../../blob/test/all-prs/INSTALL.fr.md).
- Rien n'a été essayé sur des disques physiques.
- Gardez une sauvegarde de vos données avant d'essayer un pilote compilé depuis ce dépôt.

### Téléchargement

Le dernier pilote signé est la version 0.71, publiée par Bo Brantén pour Windows 10 et 11 : [Ext2Fsd-0.71-setup.exe](https://www.accum.se/~bosse/ext2fsd/0.71/Ext2Fsd-0.71-setup.exe). **Il ne contient pas les changements présentés plus bas.**

Autres fichiers de la version 0.71 : [fichiers signés pour une installation manuelle, ARM et ARM64 compris](https://www.accum.se/~bosse/ext2fsd/0.71/signed/), et une [version non signée pour Windows XP, Vista, 7 et 8](https://www.accum.se/~bosse/ext2fsd/0.71/Ext2Fsd-0.71-setup-xp.exe).

### Ce que ce fork change

État au 27 décembre 2026. « Proposé » signifie qu'une pull request est ouverte dans le projet d'origine, sans être fusionnée.

| Changement | État |
|---|---|
| Écran bleu `CACHE_MANAGER` (0x34) au montage d'un volume endommagé | Proposé : [#114](https://github.com/bobranten/Ext4Fsd/pull/114) |
| Lettres de lecteur attribuées automatiquement, comme pour les disques NTFS | Proposé : [#115](https://github.com/bobranten/Ext4Fsd/pull/115) |
| Formatage en ext2, ext3 et ext4 avec `format X: /fs:ext4 /q` | Proposé : [#116](https://github.com/bobranten/Ext4Fsd/pull/116) |
| Fenêtre de formatage, avec [VolFormat](https://github.com/Alfly-Alyx/VolFormat) | Proposé : [#117](https://github.com/bobranten/Ext4Fsd/pull/117) |
| Correctifs pour ext2, ext3 et ext4 : dossiers indexés, casse des noms, fichiers à trous, très gros fichiers et volumes | Proposé : [#118](https://github.com/bobranten/Ext4Fsd/pull/118) |
| Moins de pertes de données quand un disque est débranché sans être éjecté | Proposé : [#119](https://github.com/bobranten/Ext4Fsd/pull/119) |
| Vérification et réparation avec `chkdsk` et e2fsck | Proposé : [#120](https://github.com/bobranten/Ext4Fsd/pull/120) |
| Liens symboliques | Dans une branche : [fix/symbolic-links](../../tree/fix/symbolic-links) |
| Jonctions et liens physiques | Dans une branche : [fix/hard-links](../../tree/fix/hard-links) |
| Copie vers NTFS, emojis dans les noms, dossiers vides | Dans une branche : [fix/copy-emoji-empty-dirs](../../tree/fix/copy-emoji-empty-dirs) |
| Ext2Mgr : lettre du lecteur DVD, noms des disques | Dans une branche : [feature/ext2mgr-disk-names](../../tree/feature/ext2mgr-disk-names) |
| Autres écrans bleus (0x22 et corruption de mémoire) | Dans une branche : [fix/bluescreens-97-107](../../tree/fix/bluescreens-97-107) |
| Journalisation des métadonnées en ext3 et ext4 | En cours d'essai : [feature/journaling](../../tree/feature/journaling) |
| TRIM pour les SSD | En cours d'essai : [feature/trim](../../tree/feature/trim) |
| Défragmentation et optimisation automatique | En cours d'essai : [feature/defrag](../../tree/feature/defrag) |

### Fonctions ext4 prises en charge

Cette liste décrit le code de la branche `master`.

- **Lecture et écriture :** `extent`, `64bit`, `metadata_csum`, `metadata_csum_seed`, `dir_index`, `filetype`, `large_file`, `huge_file`, `sparse_super`, `uninit_bg`, `flex_bg`, `meta_bg`, `dir_nlink`, `extra_isize`, `casefold`, inodes de plus de 128 octets, liens symboliques et physiques. Certaines ont des bugs connus, voir le tableau ci-dessus.
- **Journal :** un journal interne est rejoué au montage du volume. Le pilote n'y écrit pas.
- **Monté en lecture seule :** `bigalloc`, `quota`, `project`, `verity`, `orphan_present`.
- **Non monté :** `ea_inode`, `mmp`, `inline_data`, `encrypt`, `large_dir`.

### Compilation

La solution `Ext4Fsd.sln` s'ouvre dans Visual Studio 2022 et demande le Windows Driver Kit (WDK). Elle contient le pilote (`Ext4Fsd`), le gestionnaire (`Ext2Mgr`) et le service (`Ext2Srv`).

Un pilote que vous compilez vous-même n'est pas signé par Microsoft. Windows 64 bits ne le charge qu'en mode de signature de test, à réserver de préférence à une machine virtuelle.

### Contribuer

Ce projet est open source et basé sur celui de Bo Brantén. Vous pouvez le reprendre, le modifier et le partager. Si possible, proposez vos changements [sur son dépôt](https://github.com/bobranten/Ext4Fsd), ou ici s'ils concernent seulement cette version.

### Auteurs et licence

L'auteur d'origine est **Matt Wu**, avec le projet [Ext2Fsd](http://www.ext2fsd.com) ([GitHub](https://github.com/matt-wu)) : son nom figure en tête de la plupart des fichiers du pilote lui-même. **Bo Brantén** en a fait la version Ext4Fsd, avec les sommes de contrôle des métadonnées et jbd2 en 64 bits ([GitHub](https://github.com/bobranten)). extfs-windows part d'Ext4Fsd. Bo a dédié ce travail à sa mère, Berit Ingegerd Branten.

D'autres personnes y ont contribué :

- **Kaho Ng :** code ext4, dont l'écriture dans les extents, les attributs étendus et les liens symboliques, [GitHub](https://github.com/ngkaho1234)
- **Vincent Franchomme :** corrections et nettoyage du pilote
- **Olof Lagerkvist (LTRData) :** compatibilité avec les outils de compilation récents, scripts de signature et aide importante à Ext4Fsd, [GitHub](https://github.com/LTRData)
- **HorusGod :** correction de blocages au débranchement d'un disque amovible
- **Dmitry Bolshakov :** une correction dans les structures de fichiers du pilote
- **Grzegorz Kostka :** code des attributs étendus, avec Kaho Ng
- **Stefan Kanthak :** le fichier d'installation `Ext2Fsd.inf`

Une partie du code vient aussi de Linux, avec notamment des copyrights Red Hat et Cluster File Systems. Les fichiers gardent les noms et les copyrights de leurs auteurs.

Certaines branches contiennent aussi des commits des pull requests [#101](https://github.com/bobranten/Ext4Fsd/pull/101) et [#110](https://github.com/bobranten/Ext4Fsd/pull/110) du projet d'origine, dont les auteurs sont conservés.

Changements faits dans cette version : Copyright (c) 2026 ExtFS for Windows contributors. Les auteurs d'origine gardent le copyright sur leur travail.

C'est un logiciel libre sous [licence publique générale GNU, version 2](LICENSE).
