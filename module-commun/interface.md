# Module chkdsk commun, intégré à VolFormat : dossier de reprise

But : que `chkdsk X:` de Windows vérifie et répare aussi les disques XFS, APFS, FATX, ReiserFS, ext2/3/4, etc. VolFormat installe **un seul** `uraw.dll`, qui reconnaît le système de fichiers et appelle la DLL du bon driver. Aucun fichier de Windows n'est remplacé.

Complété le 2026-12-27 avec un essai du vrai `chkdsk` (version 10.0.20348.5499).

L'interface est écrite dans VolFormat, branche `chkdsk`, et **fait foi** : [partie 3 de adding-a-filesystem.md](https://github.com/Alfly-Alyx/VolFormat/blob/chkdsk/docs/adding-a-filesystem.md) et [volchk.h](https://github.com/Alfly-Alyx/VolFormat/blob/chkdsk/sdk/volchk.h). Elle sera définitive à la publication. Ce dossier donne les constats (partie 1) et les raisons des choix.

## 1. Ce que fait chkdsk

L'interface n'est pas documentée par Microsoft. Constats faits sous Windows Server 2022 x64 ; Windows 10, 11, ARM64 et 32 bits n'ont pas été essayés.

Source, sauf mention contraire : [essai](https://github.com/Alfly-Alyx/Ext4Fsd/actions/runs/52123959565), sortie complète dans `essai/resultat.txt`.

**Quelle DLL est appelée**

- Tout système de fichiers qui n'est pas de Microsoft est vu comme `RAW`, même quand un driver monte le volume et annonce `EXT4`. `chkdsk` charge alors `uraw.dll` et appelle `ChkdskEx`.
- Windows n'a pas de `uraw.dll` d'origine. Sans elle : « CHKDSK is not available for RAW drives. », code 3.
- `uxfs.dll` seule n'est **pas** appelée pour un disque XFS.
- Si `System32` n'a pas de `uraw.dll`, `chkdsk` prend celle du **dossier courant** ou de `PATH`. Voir Sécurité, partie 4.
- `chkdsk` 32 bits ne charge pas la DLL 64 bits : même message « not available », code 3.
- NTFS, FAT32 et exFAT, avec `uraw.dll` présente : c'est la vérification habituelle de Windows qui tourne, sans trace d'appel (sortie limitée à ses 14 premières lignes).
- Le principe du module commun marche : une `uraw.dll` d'essai a transmis l'appel à `uext.dll`. Volume ext sain : 0. Volume abîmé : 3, puis 1 avec `/f`, puis 0. Volume XFS : refusé par `uext.dll`, code 3.

**Options**

| Commande | `Fix` | `Flags` |
|---|---|---|
| aucune option | 0 | 0 |
| `/f` | 1 | 0 |
| `/r` | 1 | 0x6 |
| `/x` | 1 | 0x100 |
| `/v` | 0 | 0x1 (s'ajoute à `/f`) |
| `/spotfix` | **1** | 0x4000 |
| `/f /offlinescanandfix` | 1 | 0 |
| `/f /sdcleanup` | 1 | 0x10000 |
| `/b`, `/i`, `/c`, `/l`, `/f /freeorphanedchains` | refusées par `chkdsk`, code 3 | |
| `/scan` | n'arrive pas à la DLL ici : erreur d'instantané, code 11 | |

**Volume et résultat**

- Le volume est donné sous la forme `\??\X:`, aussi pour `\\?\Volume{...}` ou un dossier de montage quand il a une lettre. Sans `/f`, Windows essaie d'abord une copie instantanée. Elle a échoué dans nos essais (volume trop petit, ou refusée avec le driver), avec un message sans conséquence. Si elle réussit, le nom peut être celui de la copie (`HarddiskVolumeShadowCopyN`).
- `chkdsk` ne vérifie pas si le volume est utilisé : il appelle la DLL quand même, avec ou sans `/f`.
- **`chkdsk` ignore la valeur de retour** : `FALSE` avec le code 0 donne une sortie 0, comme si le disque était sain. Seul `*ExitStatus` compte.
- `*ExitStatus` n'est pas initialisé à l'entrée. 0, 2 et 3 sont rendus tels quels ; 1 devient 3 sans `/f`, et reste 1 avec `/f`.
- Avec le driver Ext2Fsd 0.71 publié, `/f` échoue sur un volume monté (« Read-only file system », code 3). C'est un défaut du driver, corrigé par la PR 116 ; `chkdsk` et la DLL ne sont pas en cause.

### Signature de ChkdskEx

```c
typedef struct { PVOID Table, Reserved; PWSTR String; } DSTRING;      /* objet C++ de ulib.dll : ne lire que String */
typedef struct { UCHAR Major, Minor; ULONG Flags; } CHKDSK_OPTIONS;   /* début de la structure, la suite est inconnue */

BOOL WINAPI ChkdskEx(DSTRING *Volume, PVOID Message, BOOLEAN Fix,
                     CHKDSK_OPTIONS *Options, PULONG ExitStatus);
```

| Argument | |
|---|---|
| `Volume->String` | chemin NT, à ouvrir avec `NtCreateFile`. Pour `CreateFile`, remplacer `\??\` par `\\.\`, et mettre `\\.\GLOBALROOT` devant `\Device\...`. Ce n'est pas toujours une lettre. |
| `Message` | objet C++ interne. Ne pas s'en servir ; écrire le texte sur `STD_OUTPUT_HANDLE`. |
| `Fix` | 1 si une réparation est demandée. Seul l'octet de poids faible est valable : le déclarer `BOOLEAN`, pas `BOOL`. |
| `Options->Flags` | voir le tableau des options ci-dessus |
| `*ExitStatus` et retour | voir « Codes de retour », partie 2 |

## 2. Inscription d'un driver

    HKEY_LOCAL_MACHINE\SOFTWARE\VolFormat\Checkers\<nom>

Une clé séparée de `FileSystems` est nécessaire : `ReadFileSystems` (src/VolFormat.c, versions 1.0 et 1.0.1) met **toute** sous-clé de `FileSystems` dans la liste de formatage, même sans `Library`. Un driver qui sait vérifier mais pas formater y apparaîtrait à tort.

| Valeur | Type | |
|---|---|---|
| `Library` | `REG_SZ` ou `REG_EXPAND_SZ` | chemin complet de la DLL qui exporte `ChkdskEx`, avec la lettre du disque |
| `Signatures` | `REG_SZ` | comment reconnaître le disque, voir partie 3 |
| `Optimize...` | | noms réservés pour defrag, voir partie 6 |

- `<nom>` : 31 caractères au plus, affiché à l'utilisateur. Une clé par DLL suffit (`ext2/ext3/ext4`, par exemple).
- Ignorer les valeurs inconnues. Lire les vues 64 et 32 bits du registre, comme pour `FileSystems`. Chemin tel que le voit un programme 64 bits : `C:\Windows\System32`, pas `sysnative`.
- La DLL peut être la même que `U<nom>.dll`, utilisée par `format X: /fs:<nom>`.

### Codes de retour, communs à tous les drivers

| Situation | `*ExitStatus` | Retour | `SetLastError` |
|---|---|---|---|
| sain | 0 | `TRUE` | 0 |
| erreurs trouvées et toutes corrigées | 1 | `TRUE` | 0 |
| seulement des défauts sans gravité, laissés en place | 2 | `TRUE` | 0 |
| vérification terminée, erreurs restantes (sans `/f`, ou non réparables) | 3 | `TRUE` | 0 |
| vérification impossible ou interrompue (volume occupé, lecture impossible, outil absent) | 3 | `FALSE` | code Win32 |
| **pas mon système de fichiers**, rien d'écrit | 3 | `FALSE` | `ERROR_UNRECOGNIZED_VOLUME` (1005) |

Ce sont les codes de sortie documentés de `chkdsk` (0 à 3). État actuel : `uext.dll` suit ce tableau et n'utilise pas 2. Une DLL qui rend `FALSE` dès que le code vaut 3 est à corriger pour le cas « erreurs restantes ». `chkdsk` n'utilise que `*ExitStatus` ; la valeur de retour et `SetLastError` servent à `uraw.dll`. Toujours écrire `*ExitStatus`, sur tous les chemins.

### Ce que la DLL du driver doit respecter

1. Refaire sa propre vérification du superbloc. Si ce n'est pas son système de fichiers : **ne rien écrire**, `*ExitStatus = 3`, `SetLastError(ERROR_UNRECOGNIZED_VOLUME)`, retour `FALSE`.
2. Sans `Fix`, ouvrir le volume en lecture seule et ne rien écrire, pas même rejouer le journal.
3. Le verrouillage revient à la DLL du driver (ou à l'outil qu'elle lance), jamais à `uraw.dll`. Avec `Fix`, verrouiller le volume (`FSCTL_LOCK_VOLUME`) avant d'écrire. S'il est occupé : ne rien écrire et rendre 3, sauf si `/x` est demandé (`Flags & 0x100`), qui autorise `FSCTL_DISMOUNT_VOLUME`. Démonter puis rouvrir après la réparation, pour que Windows ne garde pas l'ancien contenu en mémoire.
4. Ne jamais chercher seule une copie de secours du superbloc : un disque reformaté dans un autre système peut en contenir une vieille. C'est à réserver à l'outil en ligne de commande du driver.
5. Lire et écrire par multiples de 4096 octets, alignés, pour les disques à secteurs de 4 Kio.
6. Options, même règle pour tous les drivers :

   | Option | Règle proposée |
   |---|---|
   | aucune | lecture seule |
   | `/f` | réparer, seulement si le volume peut être verrouillé |
   | `/x` | comme `/f`, avec démontage forcé si le volume est occupé. Un driver peut le refuser : il n'écrit rien, le dit, et rend 3 et `FALSE`. |
   | `/r` | comme `/f` ; dire que la recherche de secteurs défectueux n'est pas faite, si c'est le cas |
   | `/spotfix` | comme `/f` |
   | autres | ignorer les bits inconnus de `Flags`, ne jamais les prendre pour une demande de réparation : seul `Fix` autorise à écrire |

7. Même architecture que Windows (x64, ARM64 ou x86). Pas de fenêtre. Une option non prise en charge (`/r`, par exemple) est signalée par un texte.

## 3. Reconnaissance du disque

`Signatures` contient une ou plusieurs possibilités séparées par des espaces. Une possibilité est faite d'une ou plusieurs conditions reliées par `+`, toutes nécessaires : `position:octets` (le volume a ces octets) ou `position!octets` (il ne les a pas). Position en décimal depuis le début du volume, octets en hexadécimal.

| Système | `Signatures` |
|---|---|
| ext2/3/4 | `1080:53EF+1100:00000000 1080:53EF+1100:01000000` |
| XFS | `0:58465342` |
| APFS | `32:4E585342` |
| HFS+, HFSX, HFS+ dans une enveloppe HFS | `1024:482B0004 1024:48580005 1024:4244+1148:482B` |
| HFS | `1024:4244+1148!482B+1148!4858` |
| FATX, XTAF (Xbox 360) | `0:46415458 0:58544146` |
| ReiserFS | `65588:5265497345724673 65588:526549734572324673 65588:526549734572334673` |

Positions d'ext, XFS, APFS, HFS, HFS+ et ReiserFS relevées dans libblkid (util-linux 2.40). Lignes APFS, HFS, HFS+, FATX et ReiserFS confirmées par leurs projets.

N'inscrire que ce que la DLL accepte vraiment. Deux cas connus de libblkid sont donc laissés de côté, car les drivers ne les lisent pas : `HX` (4858) dans une enveloppe HFS, et l'ancien emplacement de ReiserFS à 8 Kio. Ces volumes ne sont reconnus par personne, et rien n'y est écrit. Une signature ne sert qu'au tri ; la DLL garde le dernier mot, et peut donc faire un contrôle plus complexe.

Règles de sûreté :

- au moins 4 octets comparés par possibilité, conditions `!` comprises, et au moins une condition `:` ; position + longueur limitée à 1 Mio ; une valeur mal écrite fait ignorer l'inscription, jamais « tout accepter » ;
- **deux DLL différentes correspondent : refuser**, n'en appeler aucune, nommer les deux et conseiller l'outil du driver. Un vieux superbloc resté sur le disque ferait sinon « réparer » avec le mauvais outil ;
- **refuser avant tout**, avant même de lire les inscriptions (une vieille marque ReiserFS à 64 Kio peut survivre à un formatage rapide en NTFS) : `LUKS` + `BA BE` à 0 ; `-FVE-FS-` (BitLocker), `NTFS    ` ou `EXFAT   ` à 3 ; `FAT32   ` à 82 ;
- aucune correspondance : ne rien écrire, afficher qu'aucun driver installé ne sait vérifier ce volume, rendre 3 ;
- si la DLL inscrite répond qu'elle ne reconnaît pas le disque, s'arrêter là, sans essayer la suivante.

### Travail de uraw.dll

1. Mettre `*ExitStatus` à 3. Ouvrir le volume en `GENERIC_READ`, partage lecture et écriture. Lire par blocs de 4096 octets alignés.
2. **Fermer ce handle avant d'appeler le driver**, sinon son verrouillage échoue.
3. Charger la DLL, appeler son `ChkdskEx` avec les **mêmes** arguments, sans les modifier (chaîne, `Message`, `Options`).
4. Type de retour : `BOOL` pour tous. `uraw.dll` ne teste que l'octet bas (une DLL écrite avec `BOOLEAN` laisse les autres octets indéfinis) et rend lui-même un `BOOL` propre, 0 ou 1.
5. Rendre `*ExitStatus` et `GetLastError()` (à sauver avant `FreeLibrary`). Si le driver rend `FALSE` avec un code inférieur à 3, mettre 3 : sinon `chkdsk` annoncerait un disque sain.

N'exporter que `ChkdskEx`, pas `FormatEx`.

## 4. Installation et désinstallation

VolFormat est le **seul propriétaire** de `System32\uraw.dll`. Les drivers n'installent, ne remplacent et ne suppriment jamais ce fichier. Il n'y a donc pas de compteur à tenir, et l'ordre d'installation des drivers ne compte pas.

| Qui | Installation | Désinstallation |
|---|---|---|
| Driver | copie sa DLL, écrit sa clé `Checkers\<nom>`, installe VolFormat s'il est absent ou plus ancien que la première version avec `Checkers` | retire ses propres valeurs et sa DLL, puis la clé, `Checkers` et `VolFormat` seulement s'ils n'ont plus ni valeur ni sous-clé (`DeleteRegKey /ifempty` de NSIS ne regarde que les sous-clés) ; laisse VolFormat |
| VolFormat | installe `uraw.dll`, de l'architecture de Windows | supprime `uraw.dll` s'il est à lui ; laisse les clés des drivers |

- Désinstaller VolFormat arrête `chkdsk` pour ces disques. Les outils propres aux drivers continuent de marcher.
- **Version** : l'installateur de VolFormat ne remplace pas une version plus récente, et rend alors 0.
- **Drivers existants** : ils n'installent VolFormat que s'il est absent. Il faut qu'ils comparent `DisplayVersion`, sinon un VolFormat 1.0 ou 1.0.1 déjà présent n'aura jamais `uraw.dll`.
- **Propriété** : reconnaître notre fichier par sa ressource de version (`ProductName` = `VolFormat`, `InternalName` = `uraw`). Un `uraw.dll` d'un autre programme est laissé en place, avec un message ; l'installation réussit quand même. Exception pour Ext4Fsd, partie 5.
- **Écriture** : copier sous un nom temporaire dans `System32`, puis renommer. Si le fichier est utilisé par un `chkdsk` en cours, renommer l'ancien et le supprimer au redémarrage (`Delete /REBOOTOK`).
- Un installateur NSIS est en 32 bits : désactiver la redirection (`DisableX64FSRedirection`) ou passer par `$WINDIR\sysnative`.

### Sécurité

`chkdsk` tourne en administrateur, donc toute DLL chargée aussi.

- `Library` : chemin complet `X:\...` seulement. Refuser les chemins relatifs, réseau (`\\...`) et `\\?\`. Charger avec `LoadLibraryExW(chemin, NULL, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32)` : ni le dossier courant ni `PATH` ne servent.
- `chkdsk` 32 bits (`SysWOW64\chkdsk.exe`) : rien à installer, Windows affiche déjà un message clair et rend 3.
- Tant que `System32\uraw.dll` existe, elle doit passer avant celle du dossier courant (ordre de recherche habituel de Windows, pas essayé avec les deux). Ne jamais laisser un `uraw.dll` ailleurs dans `PATH`.
- La DLL doit être dans un dossier où seuls les administrateurs écrivent (`System32` ou `Program Files`).
- Lire seulement `HKEY_LOCAL_MACHINE`, jamais `HKEY_CURRENT_USER`. Ne pas élargir les droits des clés : par défaut, les utilisateurs ne peuvent que lire (vérifié sur `Checkers`).

## 5. Transition d'Ext4Fsd

**VolFormat peut être publié avec `uraw.dll` sans attendre la fusion de la [PR 120](https://github.com/bobranten/Ext4Fsd/pull/120).** Vérifié le 2026-12-27 :

- La version publiée 0.71 (la dernière) n'installe ni ne supprime de `uraw.dll` : contenu de `Ext2Fsd-0.71-setup.exe` listé, et aucune mention de `uraw` ni de `uext` dans la branche `master` de Bo.
- Seule la PR 120 ajoute un `uraw.dll` (une copie de `uext.dll`). Sa tête actuelle, `b6243db`, contient déjà la protection : Ext4Fsd n'écrase et ne supprime `uraw.dll` que s'il est identique, octet pour octet, au `uext4.dll` installé avec lui. Si elle est fusionnée telle quelle, elle ne casse donc pas le module commun.
- Les premiers états de la PR 120, sans cette protection, n'ont jamais été publiés dans une version.

Sans la PR 120, `uext.dll` et `e2fsck.exe` ne sont pas installés : le module sert alors aux autres drivers, et `chkdsk` reste sans effet sur ext.

**Conformité d'Ext4Fsd**, comparée le 2026-12-27 à l'interface de VolFormat (`8eb69cb`) :

- `ChkdskEx` de `uext4.dll` (PR 120) la respecte : superbloc relu, écriture seulement avec `Fix`, verrouillage par `e2fsck`, démontage seulement avec `/x`, `*ExitStatus` toujours écrit, `ERROR_UNRECOGNIZED_VOLUME`. Un seul écart, sans effet sur le code de sortie de `chkdsk` : si `e2fsck` plante, la DLL peut rendre `TRUE` au lieu de `FALSE`.
- L'installateur de la PR 120 n'écrit **pas** la clé `Checkers`. VolFormat l'écrit à sa place, mais seulement s'il est installé après Ext4Fsd.
- La branche `fix/register-chkdsk` du fork corrige ces deux points, au-dessus de la PR 120 et hors de celle-ci. Elle écrit toujours la clé, dans la vue 64 bits du registre. À la désinstallation, elle ne retire que `Library` et `Signatures`, puis la clé si elle est vide. `Signatures` reste tant qu'un outil de défragmentation est inscrit dans la même clé (`OptimizeProgram`). Essai réussi, aucun échec ([run 52157493068](https://github.com/Alfly-Alyx/Ext4Fsd/actions/runs/52157493068)) : vrai `chkdsk`, installateur de VolFormat, disque ext4 abîmé, deux ordres d'installation, volume occupé, désinstallations, clé partagée avec l'outil de défragmentation dans les deux ordres.

| Cas | PR 120 seule | Avec `fix/register-chkdsk` |
|---|---|---|
| Ext4Fsd, puis VolFormat | VolFormat écrit la clé, puis remplace le `uraw.dll` d'Ext4Fsd | la clé existe déjà |
| VolFormat, puis Ext4Fsd | pas de clé : `chkdsk` ne traite pas ext tant que VolFormat n'est pas réinstallé | `chkdsk` traite ext |
| VolFormat désinstallé | VolFormat remet le `uraw.dll` d'Ext4Fsd | pareil |
| Ext4Fsd désinstallé | la clé écrite par VolFormat reste, sans danger : `uraw.dll` annonce que la DLL manque et rend 3 | nos valeurs retirées, clé supprimée si elle est vide |

Écart accepté : Ext4Fsd installe encore son propre `uraw.dll` quand il n'y en a pas, pour que `chkdsk` marche sans VolFormat.

## 6. Place pour defrag

À l'étude dans Ext4Fsd, rien n'est décidé. On ne sait pas encore ce que `defrag.exe` fait d'un volume non Microsoft ; `uraw.dll` n'est probablement pas appelé. Seule réserve à prévoir : les valeurs de `Checkers\<nom>` dont le nom commence par `Optimize`, et la même reconnaissance par `Signatures`, à écrire dans un fichier source séparé pour la réutiliser. Le choix entre défragmentation et TRIM revient à l'outil du driver. Ne rien intercepter en attendant.

## 7. Essais sur GitHub Actions

Machine `windows-2022` standard, gratuite pour un dépôt public ; l'essai y est administrateur et peut créer des disques virtuels avec `diskpart`. Ne pas lancer sur un vrai PC.

- `essai/probe.c` : un `uraw.dll` qui affiche les arguments reçus, puis peut appeler la DLL d'un driver (`PROBE_CHAIN`).
- `essai/probe.ps1`, `essai/probe.yml` : l'essai complet. `essai/resultat.txt` : sa sortie.
- Les disques virtuels, `uext.dll` (source) et `e2fsck.exe` sont dans la branche publique `ci/common-chkdsk` de https://github.com/Alfly-Alyx/Ext4Fsd.

Points à couvrir pour le module lui-même (ses essais sont dans `tests/` de VolFormat) :

1. ext sain et abîmé, avec et sans `/f` ; un second système de fichiers factice ; les deux inscrits ensemble.
2. Contenu de la partition identique (SHA-256) après chaque refus : aucune signature, deux signatures, LUKS, DLL absente, chemin relatif ou réseau, signature mal écrite.
3. NTFS, FAT32 et exFAT : inscrire exprès une signature qui leur correspond, et constater que le module n'est jamais appelé.
4. Installation et désinstallation de deux drivers dans les deux ordres ; retour à une version plus ancienne ; `uraw.dll` d'un autre programme ; fichier en cours d'utilisation.
